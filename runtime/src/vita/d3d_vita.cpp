// dx::gpu on the PS Vita (Step 2: vitaGL): Direct3D 5 execute-buffer hardware 3D backend
// running on the Vita's PowerVR SGX543MP4+ GPU via vitaGL + native Cg shaders.
#include "dx/d3d_gpu.h"
#include "vita_gl.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>

#include "dx/ddraw_internal.h"
#include "game/settings.h"
#include "host/host_gpu.h"
#include "host/host_video.h"
#include "runtime.h"

using namespace rt;

namespace dx::gpu {

namespace {

enum : uint32_t {
    RS_TEXTUREADDRESS = 3, RS_ZENABLE = 7, RS_ZWRITEENABLE = 14, RS_ALPHATESTENABLE = 15,
    RS_TEXTUREMAG = 17, RS_TEXTUREMIN = 18, RS_SRCBLEND = 19, RS_DESTBLEND = 20, RS_TEXTUREMAPBLEND = 21,
    RS_CULLMODE = 22, RS_ZFUNC = 23, RS_ALPHAREF = 24, RS_ALPHABLENDENABLE = 27, RS_FOGENABLE = 28,
    RS_SPECULARENABLE = 29, RS_FOGCOLOR = 34, RS_COLORKEYENABLE = 41,
};

struct GpuVertex {
    float x, y, z, w;
    uint32_t color, specular;
    float u, v;
};

struct PipeState {
    bool ztest = false, zwrite = false, blend = false;
    uint32_t zfunc = 4, src = 2, dst = 1, cull = 1;
    bool operator==(const PipeState &o) const {
        return ztest == o.ztest && zwrite == o.zwrite && blend == o.blend && zfunc == o.zfunc &&
               src == o.src && dst == o.dst && cull == o.cull;
    }
};

struct FragUniforms {
    float fog_color[4];
    float mode[4];    // x: textured, y: TEXTUREMAPBLEND, z: fog, w: specular
    float alpha[4];   // x: alpha test, y: ref, z: colorkey, w: modulate alpha mode
};

enum class Shader : uint8_t { OpaqueTex = 0, OpaqueFlat = 1, Full = 2 };

struct Cmd {
    enum Kind { Draw, Clear } kind;
    Shader shader = Shader::Full;
    PipeState pipe{};
    Surface *texture = nullptr;
    uint32_t sampler_key = 0;
    FragUniforms uniforms{};
    uint32_t first_index = 0, index_count = 0;
    uint32_t clear_flags = 0, clear_argb = 0;
    float clear_depth = 1.f;
};

struct CachedTexture {
    GLuint tex = 0;
    uint32_t w = 0, h = 0, version = ~0u, pal_version = ~0u;
    uint32_t last_sampler = ~0u;
};

const char *kD3dVS = R"(
void main(
    float4 in_pos : POSITION,
    float4 in_color : COLOR0,
    float4 in_spec : COLOR1,
    float2 in_uv : TEXCOORD0,
    uniform float4 u_offset,
    out float4 out_pos : POSITION,
    out float4 v_color : COLOR0,
    out float4 v_spec : COLOR1,
    out float2 v_uv : TEXCOORD0
) {
    out_pos = in_pos;
    out_pos.xy += u_offset.xy * in_pos.w;
    v_color = in_color.bgra;
    v_spec = in_spec.bgra;
    v_uv = in_uv;
}
)";

const char *kD3dFS = R"(
float4 main(
    float4 v_color : COLOR0,
    float4 v_spec : COLOR1,
    float2 v_uv : TEXCOORD0,
    uniform sampler2D tex : TEXUNIT0,
    uniform float4 u_fog_color,
    uniform float4 u_mode,
    uniform float4 u_alpha
) : COLOR {
    float4 c = v_color;
    float ta = 1.0f;
    if (u_mode.x > 0.5f) {
        float4 t = tex2D(tex, v_uv);
        ta = t.a;
        if (u_alpha.z > 0.5f && t.a < 0.5f) discard;
        int blend = (int)(u_mode.y + 0.5f);
        if (blend == 1 || blend == 7)       c = t;
        else if (blend == 3)                c = float4(lerp(c.rgb, t.rgb, t.a), c.a);
        else if (blend == 4)                c = c * t;
        else if (blend == 8)                c = float4(c.rgb + t.rgb, c.a);
        else                                c = float4(c.rgb * t.rgb, u_alpha.w > 0.5f ? t.a : c.a);
    }
    if (u_alpha.w > 2.5f) c.a = u_alpha.w < 3.5f ? 0.5f * ta : 0.5f;
    if (u_mode.w > 0.5f) c.rgb = saturate(c.rgb + v_spec.rgb);
    if (u_mode.z > 0.5f) c.rgb = lerp(u_fog_color.rgb, c.rgb, v_spec.a);
    if (u_alpha.x > 0.5f && c.a <= u_alpha.y) discard;
    return c;
}
)";

// Specialized opaque shaders WITHOUT `discard`: on PowerVR SGX543MP4+ (TBDR), any fragment shader
// containing `discard` forces punch-through mode and disables hardware Hidden Surface Removal (HSR).
// Using discard-free shaders for opaque world/track/boat/building/bike geometry restores full HSR
// overdraw culling and eliminates all per-fragment branching and fragment uniform updates.
const char *kOpaqueTexVS = R"(
void main(
    float4 in_pos : POSITION,
    float4 in_color : COLOR0,
    float2 in_uv : TEXCOORD0,
    uniform float4 u_offset,
    out float4 out_pos : POSITION,
    out float4 v_color : COLOR0,
    out float2 v_uv : TEXCOORD0
) {
    out_pos = in_pos;
    out_pos.xy += u_offset.xy * in_pos.w;
    v_color = in_color.bgra;
    v_uv = in_uv;
}
)";

const char *kOpaqueTexFS = R"(
float4 main(
    float4 v_color : COLOR0,
    float2 v_uv : TEXCOORD0,
    uniform sampler2D tex : TEXUNIT0
) : COLOR {
    float4 t = tex2D(tex, v_uv);
    return float4(v_color.rgb * t.rgb, 1.0f);
}
)";

const char *kOpaqueFlatVS = R"(
void main(
    float4 in_pos : POSITION,
    float4 in_color : COLOR0,
    uniform float4 u_offset,
    out float4 out_pos : POSITION,
    out float4 v_color : COLOR0
) {
    out_pos = in_pos;
    out_pos.xy += u_offset.xy * in_pos.w;
    v_color = in_color.bgra;
}
)";

const char *kOpaqueFlatFS = R"(
float4 main(float4 v_color : COLOR0) : COLOR {
    return float4(v_color.rgb, 1.0f);
}
)";

// Triple-buffered persistent GPU rings matching vglUseTripleBuffering(GL_TRUE): uploads vertices,
// indices, and 2D menu backdrops/overlays without triggering vitaGL's in-flight reallocation/copy.
constexpr int kRing = 3;
bool ready = false;
bool failed = false;
GLuint progs[3] = {};        // [Shader::OpaqueTex, OpaqueFlat, Full]
GLint u_offset_loc[3] = {-1, -1, -1};
GLint u_fog_loc = -1, u_mode_loc = -1, u_alpha_loc = -1;
GLuint white_tex = 0;
GLuint bg_tex[kRing] = {};
uint32_t bg_w[kRing] = {}, bg_h[kRing] = {}, bg_stride[kRing] = {};
bool bg_is565[kRing] = {};
void *bg_ptr[kRing] = {};
int bg_ring = 0;
GLuint ov_tex[kRing] = {};
uint32_t ov_w[kRing] = {}, ov_h[kRing] = {}, ov_stride[kRing] = {};
uint32_t *ov_ptr[kRing] = {};
int ov_ring = 0;

GLuint vbos[kRing] = {}, ibos[kRing] = {};
size_t vbo_cap[kRing] = {}, ibo_cap[kRing] = {};
int ring_idx = 0;

Surface *target = nullptr;
uint32_t g_w = 0, g_h = 0;
bool cpu_dirty = false;
bool bg_valid = false;
bool bg_captured_565 = false;
uint64_t bg_copy_us = 0;
bool cpu_wrote_after_3d = false;
bool has_pre3d_snap = false;
bool has_draws = false;
bool has_pending_clear = false;
uint32_t pending_clear_argb = 0;
bool ignore_next_flip_sync = false;

std::map<Surface *, CachedTexture> textures;
Surface *last_tex_surf = nullptr;
CachedTexture *last_tex_ct = nullptr;
std::vector<GpuVertex> frame_vertices;
std::vector<uint16_t> frame_indices16;
std::vector<uint32_t> frame_indices32;
bool use_indices32 = false;
std::vector<Cmd> frame_cmds;
std::vector<uint32_t> rgba_scratch;
std::vector<uint16_t> pre3d_snap;

// ---------- race HUD scaling (ported from runtime/src/dx/d3d_gpu.cpp) ----------
// Zero per-frame heap allocations: flat vertex index pool + persistent reusable scratch vectors.
struct HudQuad {
    float x0, y0, x1, y1;          // bounding box, guest pixels
    uint32_t v_first, v_count;     // slice in hud_vert_pool
    bool screen;                   // all vertices have rhw = 1 (2D sprite, not a projected model)
};
struct HudTrack {
    float w, h, cx, cy;   // guest size and centre last frame
    float sx, sy;         // screen offset of the centre (frozen once it moves)
    bool moving;
};
struct HudPlace {
    float ax, ay, sx, sy;
};
std::vector<HudQuad> hud_quads;
std::vector<uint32_t> hud_vert_pool;
std::vector<HudTrack> hud_tracks;
std::vector<HudTrack> hud_next_tracks;
std::vector<size_t> hud_parent;
std::vector<uint8_t> hud_has_box;
std::vector<std::array<float, 4>> hud_boxes;
std::vector<size_t> hud_roots;
std::vector<uint8_t> hud_scaled;
std::vector<uint8_t> hud_game_sized;
std::vector<HudPlace> hud_places;
std::vector<uint8_t> hud_done;
float logged_hud_scale = 0.f;
uint32_t logged_hud_w = 0, logged_hud_h = 0;

float hud_factor() {
    if (g_w <= 640) return 1.f;
    const float k = settings::get().hud_scale > 0 ? settings::get().hud_scale : static_cast<float>(g_w) / 640.f;
    return std::max(k, 1.f);
}

float hud_map(float v, float L, float k) {
    const float a = L / (8.f * k), b = L / (4.f * k), h = L * 0.5f;
    const float xs[6] = {0, a, h - b, h + b, L - a, L};
    const float ys[6] = {0, k * a, h - k * b, h + k * b, L - k * a, L};
    if (v <= 0) return v * k;
    if (v >= L) return L + (v - L) * k;
    int i = 0;
    while (i < 4 && v > xs[i + 1]) i++;
    return ys[i] + (v - xs[i]) * (ys[i + 1] - ys[i]) / (xs[i + 1] - xs[i]);
}

bool hud_record(uint32_t base, uint32_t nverts, const uint16_t *indices, uint32_t ntri) {
    // Fast early-out on vertex 0 before touching any vectors: 90%+ of draws are 3D world geometry.
    const uint32_t count = ntri * 3u;
    const uint32_t vi0 = base + (indices[0] < nverts ? indices[0] : 0);
    const GpuVertex &v0 = frame_vertices[vi0];
    // Vita stores OpenGL ES NDC z in [-1, 1] (nz = sz * 2 - 1), so recover guest sz in [0, 1].
    const float sz0 = (v0.z / v0.w + 1.f) * 0.5f;
    if (sz0 != 0.f && std::fabs(sz0 - 1.f / 65536.f) > 1e-6f) return false;

    const float W = static_cast<float>(g_w), H = static_cast<float>(g_h);
    const uint32_t v_first = static_cast<uint32_t>(hud_vert_pool.size());
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    bool screen = true;
    for (uint32_t t = 0; t < count; t++) {
        const uint32_t vi = base + (indices[t] < nverts ? indices[t] : 0);
        const GpuVertex &v = frame_vertices[vi];
        const float sz = (v.z / v.w + 1.f) * 0.5f;
        if (sz != 0.f && std::fabs(sz - 1.f / 65536.f) > 1e-6f) {
            hud_vert_pool.resize(v_first);
            return false;
        }
        if (std::fabs(v.w - 1.f) > 1e-6f) screen = false;
        const float x = (v.x / v.w + 1.f) * 0.5f * W, y = (1.f - v.y / v.w) * 0.5f * H;
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
        if (y < y0) y0 = y;
        if (y > y1) y1 = y;
        hud_vert_pool.push_back(vi);
    }
    if (x1 - x0 > W * 0.5f || y1 - y0 > H * 0.5f) {   // fades, backdrops
        hud_vert_pool.resize(v_first);
        return false;
    }
    hud_quads.push_back({x0, y0, x1, y1, v_first, count, screen});
    return true;
}

void hud_apply() {
    const float k = hud_factor();
    if (k <= 1.f || hud_quads.empty()) {
        hud_tracks.clear();
        return;
    }
    if (k != logged_hud_scale || g_w != logged_hud_w || g_h != logged_hud_h) {
        logged_hud_scale = k;
        logged_hud_w = g_w;
        logged_hud_h = g_h;
        log("d3d vitaGL: HUD scale %.2fx (%ux%u)\n", k, g_w, g_h);
    }
    const size_t n = hud_quads.size();
    hud_parent.resize(n);
    for (size_t i = 0; i < n; i++) hud_parent[i] = i;
    auto root = [&](size_t i) {
        while (hud_parent[i] != i) i = hud_parent[i] = hud_parent[hud_parent[i]];
        return i;
    };
    for (size_t i = 0; i < n; i++) {
        const HudQuad &a = hud_quads[i];
        if (!a.screen) continue;
        for (size_t j = i + 1; j < n; j++) {
            const HudQuad &b = hud_quads[j];
            if (!b.screen) continue;
            const float e = 0.5f * std::min(a.y1 - a.y0, b.y1 - b.y0);
            if (a.x0 - e <= b.x1 && b.x0 - e <= a.x1 && a.y0 - e <= b.y1 && b.y0 - e <= a.y1)
                hud_parent[root(i)] = root(j);
        }
    }
    hud_has_box.assign(n, 0);
    hud_boxes.resize(n);
    hud_roots.clear();
    for (size_t i = 0; i < n; i++) {
        if (!hud_quads[i].screen) continue;
        const size_t r = root(i);
        if (!hud_has_box[r]) {
            hud_has_box[r] = 1;
            hud_boxes[r] = {hud_quads[i].x0, hud_quads[i].y0, hud_quads[i].x1, hud_quads[i].y1};
            hud_roots.push_back(r);
        } else {
            auto &b = hud_boxes[r];
            b[0] = std::min(b[0], hud_quads[i].x0);
            b[1] = std::min(b[1], hud_quads[i].y0);
            b[2] = std::max(b[2], hud_quads[i].x1);
            b[3] = std::max(b[3], hud_quads[i].y1);
        }
    }
    hud_scaled.assign(n, 0);
    for (size_t i = 0; i < n; i++) {
        if (hud_quads[i].screen) {
            hud_scaled[i] = 1;
            continue;
        }
        const HudQuad &q = hud_quads[i];
        for (size_t r : hud_roots) {
            const auto &b = hud_boxes[r];
            if (q.x0 >= b[0] - 1.f && q.x1 <= b[2] + 1.f && q.y0 >= b[1] - 1.f && q.y1 <= b[3] + 1.f) {
                hud_parent[i] = r;
                hud_scaled[i] = 1;
                break;
            }
        }
    }
    // Leave huge screen-sized elements (race-end place number / laurel / flags) unscaled, while
    // keeping a 120x260 guest-pixel floor so the analog speedometer/tachometer cluster always
    // scales at native Vita 960x540 (where H/6 = 90 px).
    const float W = static_cast<float>(g_w), H = static_cast<float>(g_h);
    const float max_hud_h = std::max(H / 6.f, 120.f);
    const float max_hud_w = std::max(W / 4.f, 260.f);
    hud_game_sized.assign(n, 0);
    for (size_t r : hud_roots) {
        const auto &b = hud_boxes[r];
        if (b[3] - b[1] > max_hud_h || b[2] - b[0] > max_hud_w) hud_game_sized[r] = 1;
    }
    for (size_t i = 0; i < n; i++)
        if (hud_scaled[i] && hud_game_sized[root(i)]) hud_scaled[i] = 0;

    hud_places.resize(n);
    hud_next_tracks.clear();
    for (size_t r : hud_roots) {
        const auto &b = hud_boxes[r];
        const float cx = (b[0] + b[2]) * 0.5f, cy = (b[1] + b[3]) * 0.5f;
        const float w = b[2] - b[0], h = b[3] - b[1];
        if (cx < W / 3.f || cx > W * 2.f / 3.f) {
            hud_places[r] = {cx < W / 3.f ? 0.f : W, cy < H / 3.f ? 0.f : cy > H * 2.f / 3.f ? H : H * 0.5f, 0.f, 0.f};
            continue;
        }
        float sx = hud_map(cx, W, k) - cx, sy = hud_map(cy, H, k) - cy;
        const float nx0 = cx + (b[0] - cx) * k + sx, nx1 = cx + (b[2] - cx) * k + sx;
        const float ny0 = cy + (b[1] - cy) * k + sy, ny1 = cy + (b[3] - cy) * k + sy;
        if (b[0] >= 0 && b[2] <= W) sx += nx0 < 0 ? -nx0 : nx1 > W ? W - nx1 : 0;
        if (b[1] >= 0 && b[3] <= H) sy += ny0 < 0 ? -ny0 : ny1 > H ? H - ny1 : 0;
        const HudTrack *prev = nullptr;
        float best = H * 0.15f;
        for (const HudTrack &t : hud_tracks) {
            if (std::fabs(t.w - w) > 1.5f || std::fabs(t.h - h) > 1.5f) continue;
            const float d = std::max(std::fabs(cx - t.cx), std::fabs(cy - t.cy));
            if (d <= best) {
                best = d;
                prev = &t;
            }
        }
        const bool moving = prev && (prev->moving || best > 0.25f);
        if (moving) {
            sx = prev->sx;
            sy = prev->sy;
        }
        hud_next_tracks.push_back({w, h, cx, cy, sx, sy, moving});
        hud_places[r] = {cx, cy, sx, sy};
    }
    hud_tracks.swap(hud_next_tracks);

    hud_done.assign(frame_vertices.size(), 0);
    const float inv_w = 2.f / W, inv_h = 2.f / H;
    for (size_t i = 0; i < n; i++) {
        if (!hud_scaled[i]) continue;
        const HudPlace &p = hud_places[root(i)];
        const uint32_t end = hud_quads[i].v_first + hud_quads[i].v_count;
        for (uint32_t kvi = hud_quads[i].v_first; kvi < end; kvi++) {
            const uint32_t vi = hud_vert_pool[kvi];
            if (hud_done[vi]) continue;
            hud_done[vi] = 1;
            GpuVertex &v = frame_vertices[vi];
            float x = (v.x / v.w + 1.f) * 0.5f * W, y = (1.f - v.y / v.w) * 0.5f * H;
            x = p.ax + (x - p.ax) * k + p.sx;
            y = p.ay + (y - p.ay) * k + p.sy;
            v.x = (x * inv_w - 1.f) * v.w;
            v.y = (1.f - y * inv_h) * v.w;
        }
    }
}

struct FrameStats {
    uint64_t last_ms = 0;
    uint32_t gpu_frames = 0;
    uint32_t cpu_frames = 0;
    uint32_t draws = 0;
    uint32_t opaq_draws = 0;
    uint32_t tris = 0;
    uint32_t verts = 0;
    uint64_t sub_us = 0;
    uint64_t swap_us = 0;
    uint32_t bg_uploads = 0;
    uint32_t bg_blits = 0;
    uint32_t ov_uploads = 0;
    uint32_t pre_syncs = 0;
    uint32_t post_writes = 0;
} st{};

void stats_tick() {
    const uint64_t now = SDL_GetTicks();
    if (!st.last_ms) {
        st.last_ms = now;
        return;
    }
    const uint64_t dt = now - st.last_ms;
    if (dt < 5000) return;
    const float secs = static_cast<float>(dt) / 1000.f;
    const uint32_t gf = st.gpu_frames ? st.gpu_frames : 1u;
    log("d3d vitaGL (%.1fs): %u gpu (%.1f fps), %u cpu | draws %u (opaq %u) tris %u verts %u | "
        "sub %.1fms swap %.1fms | bg_up %u bg_blit %u ov_up %u | %ux%u\n",
        secs, st.gpu_frames, static_cast<float>(st.gpu_frames) / secs, st.cpu_frames,
        st.draws / gf, st.opaq_draws / gf, st.tris / gf, st.verts / gf,
        static_cast<float>(st.sub_us) / (1000.f * static_cast<float>(gf)),
        static_cast<float>(st.swap_us) / (1000.f * static_cast<float>(gf)),
        st.bg_uploads, st.bg_blits, st.ov_uploads, g_w, g_h);
    st = {};
    st.last_ms = now;
}

GLenum compare_op(uint32_t f) {
    switch (f) {
    case 1: return GL_NEVER;
    case 2: return GL_LESS;
    case 3: return GL_EQUAL;
    case 5: return GL_GREATER;
    case 6: return GL_NOTEQUAL;
    case 7: return GL_GEQUAL;
    case 8: return GL_ALWAYS;
    default: return GL_LEQUAL;
    }
}

GLenum blend_factor(uint32_t b) {
    switch (b) {
    case 1: return GL_ZERO;
    case 2: return GL_ONE;
    case 3: return GL_SRC_COLOR;
    case 4: return GL_ONE_MINUS_SRC_COLOR;
    case 5: case 12: return GL_SRC_ALPHA;
    case 6: case 13: return GL_ONE_MINUS_SRC_ALPHA;
    case 7: return GL_DST_ALPHA;
    case 8: return GL_ONE_MINUS_DST_ALPHA;
    case 9: return GL_DST_COLOR;
    case 10: return GL_ONE_MINUS_DST_COLOR;
    case 11: return GL_SRC_ALPHA_SATURATE;
    default: return GL_ONE;
    }
}

uint32_t expand16(uint16_t p, const Surface &s, bool keyed) {
    uint32_t r, g, b, a = 255;
    if (s.gmask == 0x03E0) {          // 1555
        r = (p >> 10) & 31; g = (p >> 5) & 31; b = p & 31;
        r = r << 3 | r >> 2; g = g << 3 | g >> 2; b = b << 3 | b >> 2;
        if (s.amask) a = (p & 0x8000) ? 255 : 0;
    } else if (s.gmask == 0x00F0) {   // 4444
        r = ((p >> 8) & 15) * 17; g = ((p >> 4) & 15) * 17; b = (p & 15) * 17; a = ((p >> 12) & 15) * 17;
    } else {                          // 565
        r = (p >> 11) & 31; g = (p >> 5) & 63; b = p & 31;
        r = r << 3 | r >> 2; g = g << 2 | g >> 4; b = b << 3 | b >> 2;
    }
    if (keyed && p >= s.ckey_lo && p <= s.ckey_hi) a = 0;
    return r | (g << 8) | (b << 16) | (a << 24);
}

void surface_to_rgba(const Surface &s, std::vector<uint32_t> &out) {
    out.resize(static_cast<size_t>(s.w) * s.h);
    if (s.bpp == 8) {
        uint32_t pal[256];
        for (int i = 0; i < 256; i++) {
            uint32_t e = s.palette ? s.palette->entries[i] : static_cast<uint32_t>(i * 0x010101);
            pal[i] = (e & 0xFFFFFFu) | 0xFF000000u;
        }
        if (s.ckey_src)
            for (uint32_t i = s.ckey_lo; i <= s.ckey_hi && i < 256; i++) pal[i] &= 0x00FFFFFFu;
        for (uint32_t y = 0; y < s.h; y++)
            for (uint32_t x = 0; x < s.w; x++) out[y * s.w + x] = pal[RD8(s.mem + y * s.pitch + x)];
    } else {
        for (uint32_t y = 0; y < s.h; y++)
            for (uint32_t x = 0; x < s.w; x++)
                out[y * s.w + x] = expand16(RD16(s.mem + y * s.pitch + 2 * x), s, s.ckey_src);
    }
}

CachedTexture &ensure_texture(Surface *s) {
    CachedTexture *ctp = (s == last_tex_surf && last_tex_ct) ? last_tex_ct : &textures[s];
    last_tex_surf = s;
    last_tex_ct = ctp;
    CachedTexture &ct = *ctp;
    const uint32_t pv = s->palette ? s->palette->version : 0;
    if (ct.tex && ct.w == s->w && ct.h == s->h && ct.version == s->version && ct.pal_version == pv)
        return ct;
    if (!ct.tex) glGenTextures(1, &ct.tex);
    surface_to_rgba(*s, rgba_scratch);
    glBindTexture(GL_TEXTURE_2D, ct.tex);
    if (ct.w != s->w || ct.h != s->h) {
        ct.w = s->w;
        ct.h = s->h;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, static_cast<GLsizei>(s->w), static_cast<GLsizei>(s->h), 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, rgba_scratch.data());
        ct.last_sampler = ~0u;
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, static_cast<GLsizei>(s->w), static_cast<GLsizei>(s->h), GL_RGBA,
                        GL_UNSIGNED_BYTE, rgba_scratch.data());
    }
    ct.version = s->version;
    ct.pal_version = pv;
    return ct;
}

void apply_sampler(CachedTexture &ct, uint32_t key) {
    if (ct.last_sampler == key) return;
    ct.last_sampler = key;
    const GLint mag = (key & 1) ? GL_LINEAR : GL_NEAREST;
    const GLint min = (key & 2) ? GL_LINEAR : GL_NEAREST;
    const GLint wrap = (key & 4) ? GL_CLAMP_TO_EDGE : GL_REPEAT;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mag);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, min);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
}

void apply_color_clear_to_guest(Surface *s, uint32_t argb) {
    if (!s || !s->mem || s->bpp != 16) return;
    const uint32_t r = (argb >> 16) & 255, g = (argb >> 8) & 255, b = argb & 255;
    uint16_t v;
    if (s->gmask == 0x03E0) v = static_cast<uint16_t>(((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3));
    else v = static_cast<uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
    for (uint32_t y = 0; y < s->h; y++)
        for (uint32_t x = 0; x < s->w; x++) WR16(s->mem + y * s->pitch + 2 * x, v);
}

void clear_frame_queues() {
    frame_vertices.clear();
    frame_indices16.clear();
    frame_indices32.clear();
    use_indices32 = false;
    hud_quads.clear();
    hud_vert_pool.clear();
    frame_cmds.clear();
    has_draws = false;
    has_pending_clear = false;
    has_pre3d_snap = false;
    bg_captured_565 = false;
    bg_copy_us = 0;
    cpu_wrote_after_3d = false;
}

bool frame_clears_color_first() {
    for (const Cmd &c : frame_cmds) {
        if (c.kind == Cmd::Draw) return false;
        if (c.kind == Cmd::Clear && (c.clear_flags & 1)) return true;
    }
    return false;
}

void snapshot_guest16(const Surface &s, std::vector<uint16_t> &out) {
    out.resize(static_cast<size_t>(s.w) * s.h);
    for (uint32_t y = 0; y < s.h; y++)
        memcpy(&out[static_cast<size_t>(y) * s.w], M + s.mem + static_cast<size_t>(y) * s.pitch, s.w * 2u);
}

// Copies a native RGB565 guest render target straight into the next triple-buffered PowerVR
// U5U6U5_RGB texture slot via vglGetTexDataPointer (zero RGB565->RGBA8888 conversion, zero
// glTexSubImage2D reallocation, and the cached buffer doubles as the pre-3D snapshot for UI diffs).
bool capture_bg565(const Surface &s) {
    if (!s.mem || s.bpp != 16 || s.gmask != 0x07E0) return false;
    const uint64_t t0 = SDL_GetPerformanceCounter();
    bg_ring = (bg_ring + 1) % kRing;
    glBindTexture(GL_TEXTURE_2D, bg_tex[bg_ring]);
    if (bg_w[bg_ring] != s.w || bg_h[bg_ring] != s.h || !bg_is565[bg_ring] || !bg_ptr[bg_ring]) {
        bg_w[bg_ring] = s.w;
        bg_h[bg_ring] = s.h;
        bg_stride[bg_ring] = (s.w + 7u) & ~7u;   // PowerVR linear texture stride alignment (8 px)
        bg_is565[bg_ring] = true;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, static_cast<GLsizei>(s.w), static_cast<GLsizei>(s.h), 0, GL_RGB,
                     GL_UNSIGNED_SHORT_5_6_5, nullptr);
        bg_ptr[bg_ring] = vglGetTexDataPointer(GL_TEXTURE_2D);
    }
    if (!bg_ptr[bg_ring]) return false;
    auto *dst = static_cast<uint16_t *>(bg_ptr[bg_ring]);
    const uint32_t stride = bg_stride[bg_ring];
    if (s.pitch == stride * 2u) {
        memcpy(dst, M + s.mem, static_cast<size_t>(s.h) * s.pitch);
    } else {
        for (uint32_t y = 0; y < s.h; y++)
            memcpy(dst + static_cast<size_t>(y) * stride, M + s.mem + static_cast<size_t>(y) * s.pitch, s.w * 2u);
    }
    bg_copy_us += (SDL_GetPerformanceCounter() - t0);
    return true;
}

void upload_bg_rgba(uint32_t w, uint32_t h, const uint32_t *px) {
    bg_ring = (bg_ring + 1) % kRing;
    glBindTexture(GL_TEXTURE_2D, bg_tex[bg_ring]);
    if (bg_w[bg_ring] != w || bg_h[bg_ring] != h || bg_is565[bg_ring] || !bg_ptr[bg_ring]) {
        bg_w[bg_ring] = w;
        bg_h[bg_ring] = h;
        bg_stride[bg_ring] = (w + 7u) & ~7u;
        bg_is565[bg_ring] = false;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, static_cast<GLsizei>(w), static_cast<GLsizei>(h), 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, nullptr);
        bg_ptr[bg_ring] = vglGetTexDataPointer(GL_TEXTURE_2D);
    }
    if (bg_ptr[bg_ring]) {
        auto *dst = static_cast<uint32_t *>(bg_ptr[bg_ring]);
        const uint32_t stride = bg_stride[bg_ring];
        if (stride == w) {
            memcpy(dst, px, static_cast<size_t>(w) * h * 4u);
        } else {
            for (uint32_t y = 0; y < h; y++)
                memcpy(dst + static_cast<size_t>(y) * stride, px + static_cast<size_t>(y) * w, w * 4u);
        }
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, static_cast<GLsizei>(w), static_cast<GLsizei>(h), GL_RGBA,
                        GL_UNSIGNED_BYTE, px);
    }
}

uint32_t *ensure_ov_slot(uint32_t w, uint32_t h) {
    ov_ring = (ov_ring + 1) % kRing;
    glBindTexture(GL_TEXTURE_2D, ov_tex[ov_ring]);
    if (ov_w[ov_ring] != w || ov_h[ov_ring] != h || !ov_ptr[ov_ring]) {
        ov_w[ov_ring] = w;
        ov_h[ov_ring] = h;
        ov_stride[ov_ring] = (w + 7u) & ~7u;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, static_cast<GLsizei>(w), static_cast<GLsizei>(h), 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, nullptr);
        ov_ptr[ov_ring] = static_cast<uint32_t *>(vglGetTexDataPointer(GL_TEXTURE_2D));
    }
    return ov_ptr[ov_ring];
}

void render_and_present(uint32_t view_w, uint32_t view_h, bool allow_cached_bg) {
    const uint64_t t_start_us = SDL_GetPerformanceCounter();

    // Clear whole 960x544 screen (letterbox/pillarbox borders) and depth buffer.
    glViewport(0, 0, vita_gl::kScreenW, vita_gl::kScreenH);
    glDisable(GL_SCISSOR_TEST);
    glDepthMask(GL_TRUE);
    glClearColor(0.f, 0.f, 0.f, 1.f);
    glClearDepthf(1.f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    int vx = 0, vy = 0, vw = vita_gl::kScreenW, vh = vita_gl::kScreenH;
    vita_gl::fit_viewport(view_w, view_h, &vx, &vy, &vw, &vh);

    const bool color_clear_first = frame_clears_color_first();

    // Upload/blit a 2D CPU backdrop only when the CPU actually touched this render target
    // (menus like Name Entry and Bike Selection). During races, the CPU never locks or blits
    // the render target, so cpu_dirty stays false; 16:9 races (allow_cached_bg == false) also
    // skip stale frame-0 backdrops so this does zero work per race frame.
    if (!color_clear_first && target && target->mem) {
        if (cpu_dirty) {
            if (!bg_captured_565) {
                if (target->bpp == 16 && target->gmask == 0x07E0 && capture_bg565(*target)) {
                    bg_captured_565 = true;
                } else {
                    if (has_pre3d_snap && target->bpp == 16 &&
                        pre3d_snap.size() == static_cast<size_t>(target->w) * target->h) {
                        const size_t n = pre3d_snap.size();
                        rgba_scratch.resize(n);
                        for (size_t i = 0; i < n; i++) rgba_scratch[i] = expand16(pre3d_snap[i], *target, false);
                    } else {
                        surface_to_rgba(*target, rgba_scratch);
                    }
                    upload_bg_rgba(target->w, target->h, rgba_scratch.data());
                }
            }
            bg_valid = allow_cached_bg;
            cpu_dirty = false;
            st.bg_uploads++;
            vita_gl::blit_quad(bg_tex[bg_ring], 0.f, 0.f, 1.f, 1.f, vx, vy, vw, vh, false);
            st.bg_blits++;
        } else if (allow_cached_bg && bg_valid) {
            vita_gl::blit_quad(bg_tex[bg_ring], 0.f, 0.f, 1.f, 1.f, vx, vy, vw, vh, false);
            st.bg_blits++;
        }
    } else {
        cpu_dirty = false;
    }

    glViewport(vx, vy, vw, vh);
    glEnable(GL_SCISSOR_TEST);
    glScissor(vx, vy, vw, vh);
    glFrontFace(GL_CW);

    glActiveTexture(GL_TEXTURE0);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    glEnableVertexAttribArray(3);

    const GLsizei stride = static_cast<GLsizei>(sizeof(GpuVertex));
    hud_apply();
    if (!frame_vertices.empty()) {
        const int r = ring_idx;
        ring_idx = (ring_idx + 1) % kRing;
        const size_t vbytes = frame_vertices.size() * sizeof(GpuVertex);
        const size_t ibytes = use_indices32 ? frame_indices32.size() * sizeof(uint32_t)
                                            : frame_indices16.size() * sizeof(uint16_t);

        glBindBuffer(GL_ARRAY_BUFFER, vbos[r]);
        if (vbytes > vbo_cap[r]) {
            const size_t cap = std::max(vbytes, vbo_cap[r] ? vbo_cap[r] * 2 : size_t{256 * 1024});
            glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizei>(cap), nullptr, GL_DYNAMIC_DRAW);
            vbo_cap[r] = cap;
        }
        glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizei>(vbytes), frame_vertices.data());

        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibos[r]);
        if (ibytes > ibo_cap[r]) {
            const size_t cap = std::max(ibytes, ibo_cap[r] ? ibo_cap[r] * 2 : size_t{64 * 1024});
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizei>(cap), nullptr, GL_DYNAMIC_DRAW);
            ibo_cap[r] = cap;
        }
        if (ibytes) {
            glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, static_cast<GLsizei>(ibytes),
                            use_indices32 ? static_cast<const void *>(frame_indices32.data())
                                          : static_cast<const void *>(frame_indices16.data()));
        }

        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(uintptr_t{0}));
        glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, reinterpret_cast<const void *>(uintptr_t{16}));
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(uintptr_t{24}));
        glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, reinterpret_cast<const void *>(uintptr_t{20}));
    }

    const float voff[4] = {1.f / static_cast<float>(g_w ? g_w : 640),
                           -1.f / static_cast<float>(g_h ? g_h : 480), 0.f, 0.f};
    bool voff_set[3] = {false, false, false};

    bool have_state = false;
    bool have_full_u = false;
    int cur_prog_idx = -1;
    PipeState cur_pipe{};
    GLuint cur_tex = 0;
    FragUniforms cur_u{};

    st.verts += static_cast<uint32_t>(frame_vertices.size());

    for (const Cmd &c : frame_cmds) {
        if (c.kind == Cmd::Clear) {
            GLbitfield mask = 0;
            if (c.clear_flags & 1) {
                const uint32_t a = c.clear_argb;
                glClearColor(((a >> 16) & 255) / 255.f, ((a >> 8) & 255) / 255.f, (a & 255) / 255.f, 1.f);
                mask |= GL_COLOR_BUFFER_BIT;
            }
            if (c.clear_flags & 2) {
                glDepthMask(GL_TRUE);
                glClearDepthf(c.clear_depth);
                mask |= GL_DEPTH_BUFFER_BIT;
                have_state = false;
            }
            if (mask) glClear(mask);
            continue;
        }

        const int pidx = static_cast<int>(c.shader);
        if (cur_prog_idx != pidx) {
            glUseProgram(progs[pidx]);
            cur_prog_idx = pidx;
            if (!voff_set[pidx]) {
                glUniform4fv(u_offset_loc[pidx], 1, voff);
                voff_set[pidx] = true;
            }
        }

        if (!have_state || !(cur_pipe == c.pipe)) {
            if (!have_state || cur_pipe.ztest != c.pipe.ztest || cur_pipe.zfunc != c.pipe.zfunc ||
                cur_pipe.zwrite != c.pipe.zwrite) {
                if (c.pipe.ztest) {
                    glEnable(GL_DEPTH_TEST);
                    glDepthFunc(compare_op(c.pipe.zfunc));
                    glDepthMask(c.pipe.zwrite ? GL_TRUE : GL_FALSE);
                } else {
                    glDisable(GL_DEPTH_TEST);
                    glDepthMask(GL_FALSE);
                }
            }
            if (!have_state || cur_pipe.blend != c.pipe.blend || cur_pipe.src != c.pipe.src || cur_pipe.dst != c.pipe.dst) {
                if (c.pipe.blend) {
                    glEnable(GL_BLEND);
                    glBlendFunc(blend_factor(c.pipe.src), blend_factor(c.pipe.dst));
                } else {
                    glDisable(GL_BLEND);
                }
            }
            if (!have_state || cur_pipe.cull != c.pipe.cull) {
                if (c.pipe.cull == 2) {
                    glEnable(GL_CULL_FACE);
                    glCullFace(GL_FRONT);
                } else if (c.pipe.cull == 3) {
                    glEnable(GL_CULL_FACE);
                    glCullFace(GL_BACK);
                } else {
                    glDisable(GL_CULL_FACE);
                }
            }
            cur_pipe = c.pipe;
        }

        if (c.shader != Shader::OpaqueFlat) {
            GLuint want_tex = white_tex;
            if (c.texture && c.texture->mem) {
                CachedTexture &ct = ensure_texture(c.texture);
                want_tex = ct.tex;
                if (cur_tex != want_tex) {
                    glBindTexture(GL_TEXTURE_2D, want_tex);
                    cur_tex = want_tex;
                }
                apply_sampler(ct, c.sampler_key);
            } else if (cur_tex != want_tex) {
                glBindTexture(GL_TEXTURE_2D, want_tex);
                cur_tex = want_tex;
            }
        }

        if (c.shader == Shader::Full) {
            if (!have_full_u || memcmp(&cur_u, &c.uniforms, sizeof cur_u) != 0) {
                glUniform4fv(u_fog_loc, 1, c.uniforms.fog_color);
                glUniform4fv(u_mode_loc, 1, c.uniforms.mode);
                glUniform4fv(u_alpha_loc, 1, c.uniforms.alpha);
                cur_u = c.uniforms;
                have_full_u = true;
            }
        } else {
            st.opaq_draws++;
        }
        have_state = true;
        st.draws++;
        st.tris += c.index_count / 3u;

        if (use_indices32) {
            glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(c.index_count), GL_UNSIGNED_INT,
                           reinterpret_cast<const void *>(static_cast<uintptr_t>(c.first_index) * sizeof(uint32_t)));
        } else {
            glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(c.index_count), GL_UNSIGNED_SHORT,
                           reinterpret_cast<const void *>(static_cast<uintptr_t>(c.first_index) * sizeof(uint16_t)));
        }
    }

    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glDisable(GL_SCISSOR_TEST);

    // If the CPU drew 2D UI elements onto the guest back buffer AFTER 3D draws (e.g. bike comparison
    // graphs, menu buttons, Manual/Automatic selector), composite the changed pixels on top of 3D.
    if (cpu_wrote_after_3d && has_pre3d_snap && target && target->mem && target->bpp == 16) {
        const uint16_t *pre_base =
            bg_captured_565 ? static_cast<const uint16_t *>(bg_ptr[bg_ring]) : pre3d_snap.data();
        const uint32_t pre_stride = bg_captured_565 ? bg_stride[bg_ring] : target->w;
        const bool snap_ok =
            pre_base && (bg_captured_565 || pre3d_snap.size() == static_cast<size_t>(target->w) * target->h);
        if (snap_ok) {
            uint32_t *ov_dst = nullptr;
            uint32_t ov_str = 0;
            bool any = false;
            for (uint32_t y = 0; y < target->h; y++) {
                const uint16_t *cur =
                    reinterpret_cast<const uint16_t *>(M + target->mem + static_cast<size_t>(y) * target->pitch);
                const uint16_t *pre = pre_base + static_cast<size_t>(y) * pre_stride;
                if (memcmp(cur, pre, target->w * 2u) == 0) continue;
                if (!ov_dst) {
                    ov_dst = ensure_ov_slot(target->w, target->h);
                    if (!ov_dst) break;
                    ov_str = ov_stride[ov_ring];
                    memset(ov_dst, 0, static_cast<size_t>(ov_str) * target->h * 4u);
                }
                uint32_t *out = ov_dst + static_cast<size_t>(y) * ov_str;
                for (uint32_t x = 0; x < target->w; x++) {
                    if (cur[x] != pre[x]) {
                        out[x] = expand16(cur[x], *target, false);
                        any = true;
                    }
                }
            }
            if (any) {
                vita_gl::blit_quad(ov_tex[ov_ring], 0.f, 0.f, 1.f, 1.f, vx, vy, vw, vh, true);
                st.ov_uploads++;
            }
        }
    }

    const uint64_t t_swap_us = SDL_GetPerformanceCounter();
    vglSwapBuffers(GL_FALSE);
    const uint64_t t_end_us = SDL_GetPerformanceCounter();
    st.sub_us += (t_swap_us - t_start_us) + bg_copy_us;
    bg_copy_us = 0;
    st.swap_us += (t_end_us - t_swap_us);
    st.gpu_frames++;
    stats_tick();
    host::count_frame();
    clear_frame_queues();
}

}  // namespace

bool init() {
    if (ready) return true;
    if (failed) return false;
    if (!vita_gl::ensure_init()) {
        failed = true;
        return false;
    }
    const char *full_attrs[4] = {"in_pos", "in_color", "in_uv", "in_spec"};
    const char *otex_attrs[3] = {"in_pos", "in_color", "in_uv"};
    const char *oflt_attrs[2] = {"in_pos", "in_color"};
    progs[static_cast<int>(Shader::OpaqueTex)] = vita_gl::compile_program(kOpaqueTexVS, kOpaqueTexFS, otex_attrs, 3);
    progs[static_cast<int>(Shader::OpaqueFlat)] = vita_gl::compile_program(kOpaqueFlatVS, kOpaqueFlatFS, oflt_attrs, 2);
    progs[static_cast<int>(Shader::Full)] = vita_gl::compile_program(kD3dVS, kD3dFS, full_attrs, 4);
    if (!progs[0] || !progs[1] || !progs[2]) {
        failed = true;
        return false;
    }
    for (int i = 0; i < 3; i++) u_offset_loc[i] = glGetUniformLocation(progs[i], "u_offset");
    u_fog_loc = glGetUniformLocation(progs[2], "u_fog_color");
    u_mode_loc = glGetUniformLocation(progs[2], "u_mode");
    u_alpha_loc = glGetUniformLocation(progs[2], "u_alpha");

    glGenBuffers(kRing, vbos);
    glGenBuffers(kRing, ibos);

    glGenTextures(1, &white_tex);
    glBindTexture(GL_TEXTURE_2D, white_tex);
    const uint32_t px = 0xFFFFFFFFu;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &px);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    glGenTextures(kRing, bg_tex);
    glGenTextures(kRing, ov_tex);
    ready = true;
    log("d3d vitaGL: hardware 3D backend ready (VBO ring + opaque HSR shaders)\n");
    return true;
}

void set_target(Surface *s) {
    if (!init() || !s) return;
    if (target == s && g_w == s->w && g_h == s->h) return;
    clear_frame_queues();
    hud_tracks.clear();
    target = s;
    g_w = s->w;
    g_h = s->h;
    bg_valid = false;
    ignore_next_flip_sync = false;
    // If the CPU already drew onto this surface before D3D attached, upload it once on the first
    // 3D frame. Fresh race back buffers start at version == 0 and are never touched by the CPU.
    cpu_dirty = (s->version != 0);
}

void execute_buffer_locked(uint32_t, uint32_t) {}
bool direct_span(uint32_t, uint32_t, DirectSpan *) { return false; }
bool direct_process(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t *) { return false; }
void execute_done(uint32_t) {}

uint32_t add_vertices(const TLVertex *verts, uint32_t n) {
    const uint32_t base = static_cast<uint32_t>(frame_vertices.size());
    if (!ready || !target || !g_w || !g_h) return base;
    const float sx = 2.f / static_cast<float>(g_w);
    const float sy = 2.f / static_cast<float>(g_h);
    frame_vertices.reserve(base + n);
    for (uint32_t i = 0; i < n; i++) {
        const TLVertex &v = verts[i];
        const float w = v.rhw > 1e-8f ? 1.f / v.rhw : 1.f;
        const float nx = v.sx * sx - 1.f;
        const float ny = 1.f - v.sy * sy;
        const float nz = v.sz * 2.f - 1.f;
        frame_vertices.push_back({nx * w, ny * w, nz * w, w, v.color, v.specular, v.tu, v.tv});
    }
    return base;
}

void draw(const uint32_t *rs, Surface *texture, uint32_t base, uint32_t nverts, const uint16_t *indices,
          uint32_t ntri) {
    if (!ready || !target || !ntri) return;
    if (hud_factor() > 1.f) hud_record(base, nverts, indices, ntri);
    if (!has_draws && cpu_dirty && !frame_clears_color_first() && target->mem && target->bpp == 16) {
        if (capture_bg565(*target)) {
            has_pre3d_snap = true;
            bg_captured_565 = true;
        } else {
            snapshot_guest16(*target, pre3d_snap);
            has_pre3d_snap = true;
            bg_captured_565 = false;
        }
    }
    has_draws = true;

    Cmd c{};
    c.kind = Cmd::Draw;
    c.pipe.ztest = rs[RS_ZENABLE] != 0;
    c.pipe.zwrite = rs[RS_ZWRITEENABLE] != 0;
    c.pipe.zfunc = rs[RS_ZFUNC];
    c.pipe.blend = rs[RS_ALPHABLENDENABLE] != 0;
    c.pipe.src = rs[RS_SRCBLEND];
    c.pipe.dst = rs[RS_DESTBLEND];
    c.pipe.cull = rs[RS_CULLMODE];
    c.texture = texture;
    c.sampler_key = (rs[RS_TEXTUREMAG] >= 2 ? 1u : 0u) | (rs[RS_TEXTUREMIN] >= 2 ? 2u : 0u) |
                    (rs[RS_TEXTUREADDRESS] == 3 ? 4u : 0u);

    const bool fog_on = rs[RS_FOGENABLE] != 0;
    const bool spec_on = rs[RS_SPECULARENABLE] != 0;
    const bool atest_on = rs[RS_ALPHATESTENABLE] != 0;
    const bool ckey_on = rs[RS_COLORKEYENABLE] && texture && texture->ckey_src;
    const uint32_t tmb = rs[RS_TEXTUREMAPBLEND];

    if (!c.pipe.blend && !fog_on && !spec_on && !atest_on && !ckey_on) {
        if (!texture) {
            c.shader = Shader::OpaqueFlat;
            c.sampler_key = 0;
        } else if (tmb == 2) {
            c.shader = Shader::OpaqueTex;
        } else {
            c.shader = Shader::Full;
        }
    } else {
        c.shader = Shader::Full;
    }

    if (c.shader == Shader::Full) {
        const uint32_t fog = rs[RS_FOGCOLOR];
        c.uniforms.fog_color[0] = ((fog >> 16) & 255) / 255.f;
        c.uniforms.fog_color[1] = ((fog >> 8) & 255) / 255.f;
        c.uniforms.fog_color[2] = (fog & 255) / 255.f;
        c.uniforms.fog_color[3] = 1.f;
        c.uniforms.mode[0] = texture ? 1.f : 0.f;
        c.uniforms.mode[1] = static_cast<float>(tmb);
        c.uniforms.mode[2] = fog_on ? 1.f : 0.f;
        c.uniforms.mode[3] = spec_on ? 1.f : 0.f;
        c.uniforms.alpha[0] = atest_on ? 1.f : 0.f;
        c.uniforms.alpha[1] = (rs[RS_ALPHAREF] & 255) / 255.f;
        c.uniforms.alpha[2] = ckey_on ? 1.f : 0.f;
        c.uniforms.alpha[3] = (texture && (texture->amask || texture->gmask == 0x00F0 || texture->ckey_src)) ? 1.f : 0.f;

        if (rs[RS_ALPHABLENDENABLE] && rs[RS_SRCBLEND] == 6 && rs[RS_DESTBLEND] == 6) {
            c.pipe.src = 5;
            c.uniforms.alpha[3] = c.uniforms.alpha[3] > 0.5f ? 3.f : 4.f;
        }
    }

    c.first_index = static_cast<uint32_t>(use_indices32 ? frame_indices32.size() : frame_indices16.size());
    c.index_count = ntri * 3;
    if (!use_indices32 && base + nverts > 0x10000u) {
        use_indices32 = true;
        frame_indices32.assign(frame_indices16.begin(), frame_indices16.end());
        frame_indices16.clear();
    }
    if (use_indices32) {
        frame_indices32.reserve(c.first_index + c.index_count);
        for (uint32_t t = 0; t < c.index_count; t++) {
            const uint32_t idx = indices[t];
            frame_indices32.push_back(base + (idx < nverts ? idx : 0));
        }
    } else {
        frame_indices16.reserve(c.first_index + c.index_count);
        for (uint32_t t = 0; t < c.index_count; t++) {
            const uint32_t idx = indices[t];
            frame_indices16.push_back(static_cast<uint16_t>(base + (idx < nverts ? idx : 0)));
        }
    }

    if (!frame_cmds.empty()) {
        Cmd &p = frame_cmds.back();
        if (p.kind == Cmd::Draw && p.shader == c.shader && p.pipe == c.pipe && p.texture == c.texture &&
            p.sampler_key == c.sampler_key && p.first_index + p.index_count == c.first_index &&
            (c.shader != Shader::Full || !memcmp(&p.uniforms, &c.uniforms, sizeof c.uniforms))) {
            p.index_count += c.index_count;
            return;
        }
    }
    frame_cmds.push_back(c);
}

void clear(uint32_t flags, uint32_t argb, float depth_value) {
    if (!ready || !target) return;
    if (!has_draws && (flags & 1)) {
        has_pending_clear = true;
        pending_clear_argb = argb;
        cpu_dirty = false;
        bg_valid = false;
    }
    Cmd c{};
    c.kind = Cmd::Clear;
    c.clear_flags = flags;
    c.clear_argb = argb;
    c.clear_depth = depth_value;
    frame_cmds.push_back(c);
}

void sync_to_cpu(Surface *s) {
    if (!s || s != target) return;
    if (ignore_next_flip_sync) {
        ignore_next_flip_sync = false;
        return;
    }
    if (!has_draws) {
        if (has_pending_clear) {
            apply_color_clear_to_guest(s, pending_clear_argb);
            clear_frame_queues();
        }
        // CPU is locking/blitting the render target before 3D draws (including -DoRealLock where
        // S_Lock runs before 2D drawing and S_Unlock runs after 3D draws).
        cpu_dirty = true;
        st.pre_syncs++;
    } else if (!has_pre3d_snap && s->mem && s->bpp == 16) {
        // Snapshot the guest back buffer right before post-3D CPU writes (Lock/Blt) so we can
        // diff and composite only the newly drawn 2D UI elements on top of the 3D scene.
        snapshot_guest16(*s, pre3d_snap);
        has_pre3d_snap = true;
    }
}

void cpu_wrote(Surface *s) {
    if (s && s == target) {
        if (!has_draws && has_pending_clear) {
            apply_color_clear_to_guest(s, pending_clear_argb);
            clear_frame_queues();
        }
        if (has_draws) {
            cpu_wrote_after_3d = true;
            st.post_writes++;
        } else {
            cpu_dirty = true;
        }
    }
}

void surface_destroyed(Surface *s) {
    for (Cmd &c : frame_cmds)
        if (c.texture == s) c.texture = nullptr;
    if (s == target) {
        target = nullptr;
        bg_valid = false;
        cpu_dirty = false;
        ignore_next_flip_sync = false;
    }
    if (s == last_tex_surf) {
        last_tex_surf = nullptr;
        last_tex_ct = nullptr;
    }
    auto it = textures.find(s);
    if (it != textures.end()) {
        if (it->second.tex) glDeleteTextures(1, &it->second.tex);
        textures.erase(it);
    }
}

bool present_flip(Surface *back) {
    if (!ready || back != target || !has_draws) {
        if (back == target && !has_draws) {
            if (has_pending_clear) {
                apply_color_clear_to_guest(back, pending_clear_argb);
                clear_frame_queues();
            }
            // Pure-2D frame presented by ddraw.cpp; ignore the immediately following S_Flip
            // sync_to_cpu() and discard any previous 3D menu backdrop so screens don't bleed.
            bg_valid = false;
            cpu_dirty = false;
            ignore_next_flip_sync = true;
            st.cpu_frames++;
            stats_tick();
        }
        return false;
    }
    ignore_next_flip_sync = false;
    host::gpu::set_game_size(g_w, g_h);
    render_and_present(g_w, g_h, true);
    return true;
}

bool present_blt(Surface *src, Surface *dst, int32_t x, int32_t y, uint32_t w, uint32_t h) {
    if (!ready || src != target || !has_draws || w != g_w || h != g_h) return false;
    if (x < 0 || y < 0 || x + w > dst->w || y + h > dst->h) return false;
    ignore_next_flip_sync = false;
    host::gpu::set_game_size(w, h);
    render_and_present(w, h, false);
    return true;
}

}  // namespace dx::gpu
