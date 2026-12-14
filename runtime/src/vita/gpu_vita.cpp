// host::gpu on the PS Vita (Step 2: vitaGL): GPU-accelerated 960x544 presenter and shared vitaGL
// initialization for both software/menu frames and the Direct3D hardware backend (d3d_vita.cpp).
#include "vita_gl.h"

#include <SDL3/SDL.h>
#include <psp2/kernel/threadmgr.h>

#include <algorithm>
#include <cstdint>
#include <cstring>

#include "game/game_hooks.h"
#include "game/settings.h"
#include "host/host_gpu.h"
#include "runtime.h"

namespace vita_gl {

namespace {

constexpr int kSwRing = 3;   // matches vglUseTripleBuffering(GL_TRUE)
bool inited = false;
bool ok = false;
GLuint quad_prog = 0;
GLuint sw_tex[kSwRing] = {};
uint32_t sw_w[kSwRing] = {}, sw_h[kSwRing] = {};
uint32_t *sw_ptr[kSwRing] = {};
int sw_ring = 0;

GLuint sw565_tex[kSwRing] = {};
uint32_t sw565_w[kSwRing] = {}, sw565_h[kSwRing] = {};
uint16_t *sw565_ptr[kSwRing] = {};
int sw565_ring = 0;

struct SwStats {
    uint64_t last_ms = 0;
    uint32_t frames = 0;
    uint64_t sub_us = 0;
    uint64_t swap_us = 0;
    uint32_t w = 0, h = 0;
} sw_st{};

void sw_stats_tick() {
    const uint64_t now = SDL_GetTicks();
    if (!sw_st.last_ms) {
        sw_st.last_ms = now;
        return;
    }
    const uint64_t dt = now - sw_st.last_ms;
    if (dt < 5000 || !sw_st.frames) return;
    const float secs = static_cast<float>(dt) / 1000.f;
    const float f = static_cast<float>(sw_st.frames);
    rt::log("gpu vitaGL 2D (%.1fs): %u frames (%.1f fps) | up+draw %.1fms swap %.1fms | %ux%u\n", secs, sw_st.frames,
            f / secs, static_cast<float>(sw_st.sub_us) / (1000.f * f),
            static_cast<float>(sw_st.swap_us) / (1000.f * f), sw_st.w, sw_st.h);
    sw_st = {};
    sw_st.last_ms = now;
}

const char *kQuadVS = R"(
void main(
    float2 in_pos : POSITION,
    float2 in_uv : TEXCOORD0,
    out float4 out_pos : POSITION,
    out float2 v_uv : TEXCOORD0
) {
    out_pos = float4(in_pos, 0.0f, 1.0f);
    v_uv = in_uv;
}
)";

const char *kQuadFS = R"(
float4 main(
    float2 v_uv : TEXCOORD0,
    uniform sampler2D tex : TEXUNIT0
) : COLOR {
    return tex2D(tex, v_uv);
}
)";

GLuint compile_shader(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    const GLint len = static_cast<GLint>(strlen(src));
    glShaderSource(s, 1, &src, &len);
    glCompileShader(s);
    GLint status = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &status);
    if (!status) {
        char buf[1024] = {};
        glGetShaderInfoLog(s, sizeof buf - 1, nullptr, buf);
        rt::log("vitaGL: shader compile failed (type 0x%x): %s\n", static_cast<unsigned>(type), buf);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

}  // namespace

GLuint compile_program(const char *vs_src, const char *fs_src, const char *const *attribs, int nattrs) {
    GLuint vs = compile_shader(GL_CG_VERTEX_SHADER_EXT, vs_src);
    GLuint fs = compile_shader(GL_CG_FRAGMENT_SHADER_EXT, fs_src);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return 0;
    }
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    for (int i = 0; i < nattrs; i++)
        if (attribs[i]) glBindAttribLocation(p, static_cast<GLuint>(i), attribs[i]);
    glLinkProgram(p);
    GLint status = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &status);
    if (!status) {
        char buf[1024] = {};
        glGetProgramInfoLog(p, sizeof buf - 1, nullptr, buf);
        rt::log("vitaGL: program link failed: %s\n", buf);
        glDeleteProgram(p);
        p = 0;
    }
    glDeleteShader(vs);
    glDeleteShader(fs);
    return p;
}

bool ensure_init() {
    if (inited) return ok;
    inited = true;
    // Keep 16 MB of RAM threshold free for newlib / guest heap; legacy immediate mode pool = 0.
    // Note: vglInitExtended returns GL_TRUE only if the requested resolution had to be downscaled;
    // GL_FALSE (0) is the normal success value for native 960x544.
    vglUseCachedMem(GL_TRUE);
    vglUseTripleBuffering(GL_TRUE);
    const GLboolean downscaled = vglInitExtended(0, kScreenW, kScreenH, 16 * 1024 * 1024, SCE_GXM_MULTISAMPLE_NONE);
    vglWaitVblankStart(settings::get().vsync ? GL_TRUE : GL_FALSE);
    const char *attrs[2] = {"in_pos", "in_uv"};
    quad_prog = compile_program(kQuadVS, kQuadFS, attrs, 2);
    if (!quad_prog) {
        rt::log("vitaGL: quad shader failed (is libshacccg.suprx installed?)\n");
        return false;
    }
    glGenTextures(kSwRing, sw_tex);
    glGenTextures(kSwRing, sw565_tex);
    const char *renderer = reinterpret_cast<const char *>(glGetString(GL_RENDERER));
    rt::log("vitaGL: initialized %dx%d (downscaled=%d, renderer: %s)\n", kScreenW, kScreenH,
            static_cast<int>(downscaled), renderer ? renderer : "unknown");
    // Keep the VitaGL splash logo spinning for 5 seconds before transitioning into the game.
    sceKernelDelayThread(5 * 1000 * 1000);
    ok = true;
    return true;
}

void fit_viewport(uint32_t cw, uint32_t ch, int *vx, int *vy, int *vw, int *vh) {
    float scale = static_cast<float>(kScreenH) / static_cast<float>(ch ? ch : 1);
    if (static_cast<float>(cw) * scale > static_cast<float>(kScreenW))
        scale = static_cast<float>(kScreenW) / static_cast<float>(cw ? cw : 1);
    const int dw = std::min(kScreenW, std::max(1, static_cast<int>(cw * scale + 0.5f)));
    const int dh = std::min(kScreenH, std::max(1, static_cast<int>(ch * scale + 0.5f)));
    *vx = (kScreenW - dw) / 2;
    *vy = (kScreenH - dh) / 2;
    *vw = dw;
    *vh = dh;
}

void blit_quad(GLuint tex, float u0, float v0, float u1, float v1, int vx, int vy, int vw, int vh, bool alpha_blend) {
    glViewport(vx, vy, vw, vh);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    if (alpha_blend) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    } else {
        glDisable(GL_BLEND);
    }
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);

    glUseProgram(quad_prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    const GLint filt = settings::get().nearest ? GL_NEAREST : GL_LINEAR;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filt);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filt);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    const float pos[8] = {-1.f, 1.f, 1.f, 1.f, -1.f, -1.f, 1.f, -1.f};
    const float uv[8] = {u0, v0, u1, v0, u0, v1, u1, v1};
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glDisableVertexAttribArray(2);
    glDisableVertexAttribArray(3);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, pos);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, uv);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

}  // namespace vita_gl

namespace host::gpu {

namespace {

int last_vx = 0, last_vy = 0, last_vw = 960, last_vh = 544;
uint32_t last_game_w = 640, last_game_h = 480;

}  // namespace

SDL_GPUDevice *device() { return nullptr; }

void apply_vsync() {
    if (vita_gl::ensure_init())
        vglWaitVblankStart(settings::get().vsync ? GL_TRUE : GL_FALSE);
}

void present(SDL_GPUCommandBuffer *, SDL_GPUTexture *, uint32_t, uint32_t, const Crop &) {}
void present_placed(SDL_GPUCommandBuffer *, SDL_GPUTexture *, uint32_t, uint32_t, const Crop &, const Crop &) {}

void present_rgba(const uint32_t *px, uint32_t w, uint32_t h, const Crop &crop) {
    if (!px || !w || !h || !vita_gl::ensure_init()) return;
    const uint64_t t_start_us = SDL_GetPerformanceCounter();

    const uint32_t cx = std::min(crop.x, w - 1);
    const uint32_t cy = std::min(crop.y, h - 1);
    const uint32_t cw = std::max(1u, std::min(crop.w, w - cx));
    const uint32_t ch = std::max(1u, std::min(crop.h, h - cy));

    const int slot = vita_gl::sw_ring;
    vita_gl::sw_ring = (vita_gl::sw_ring + 1) % vita_gl::kSwRing;
    glBindTexture(GL_TEXTURE_2D, vita_gl::sw_tex[slot]);
    if (vita_gl::sw_w[slot] != w || vita_gl::sw_h[slot] != h || !vita_gl::sw_ptr[slot]) {
        vita_gl::sw_w[slot] = w;
        vita_gl::sw_h[slot] = h;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, static_cast<GLsizei>(w), static_cast<GLsizei>(h), 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, nullptr);
        vita_gl::sw_ptr[slot] = static_cast<uint32_t *>(vglGetTexDataPointer(GL_TEXTURE_2D));
    }
    if (vita_gl::sw_ptr[slot]) {
        const uint32_t tex_stride = (w + 7u) & ~7u;
        if (tex_stride == w) {
            std::memcpy(vita_gl::sw_ptr[slot], px, static_cast<size_t>(w) * h * 4u);
        } else {
            for (uint32_t y = 0; y < h; y++)
                std::memcpy(vita_gl::sw_ptr[slot] + static_cast<size_t>(y) * tex_stride,
                            px + static_cast<size_t>(y) * w, w * 4u);
        }
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, static_cast<GLsizei>(w), static_cast<GLsizei>(h), GL_RGBA,
                        GL_UNSIGNED_BYTE, px);
    }

    glViewport(0, 0, vita_gl::kScreenW, vita_gl::kScreenH);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0.f, 0.f, 0.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT);

    vita_gl::fit_viewport(cw, ch, &last_vx, &last_vy, &last_vw, &last_vh);
    last_game_w = cw;
    last_game_h = ch;

    const float u0 = static_cast<float>(cx) / static_cast<float>(w);
    const float v0 = static_cast<float>(cy) / static_cast<float>(h);
    const float u1 = static_cast<float>(cx + cw) / static_cast<float>(w);
    const float v1 = static_cast<float>(cy + ch) / static_cast<float>(h);
    vita_gl::blit_quad(vita_gl::sw_tex[slot], u0, v0, u1, v1, last_vx, last_vy, last_vw, last_vh);
    const uint64_t t_swap_us = SDL_GetPerformanceCounter();
    vglSwapBuffers(GL_FALSE);
    const uint64_t t_end_us = SDL_GetPerformanceCounter();
    vita_gl::sw_st.sub_us += (t_swap_us - t_start_us);
    vita_gl::sw_st.swap_us += (t_end_us - t_swap_us);
    vita_gl::sw_st.frames++;
    vita_gl::sw_st.w = w;
    vita_gl::sw_st.h = h;
    vita_gl::sw_stats_tick();
}

void present_rgb16(const uint8_t *px, uint32_t w, uint32_t h, uint32_t pitch, bool /*rgb555*/) {
    if (!px || !w || !h || !vita_gl::ensure_init()) return;
    const uint64_t t_start_us = SDL_GetPerformanceCounter();

    bool bars_black = false;
    if (game::mode_169_live() && w == 640 && h == 480) {
        bars_black = true;
        for (uint32_t y = 0; y < 60 && bars_black; y += 4) {
            const uint16_t *top = reinterpret_cast<const uint16_t *>(px + static_cast<size_t>(y) * pitch);
            const uint16_t *bot = reinterpret_cast<const uint16_t *>(px + static_cast<size_t>(420 + y) * pitch);
            for (uint32_t x = 0; x < 640; x += 8) {
                if (top[x] || bot[x]) { bars_black = false; break; }
            }
        }
    }
    const Crop crop = widescreen_vote(bars_black, w, h);
    const uint32_t cx = std::min(crop.x, w - 1);
    const uint32_t cy = std::min(crop.y, h - 1);
    const uint32_t cw = std::max(1u, std::min(crop.w, w - cx));
    const uint32_t ch = std::max(1u, std::min(crop.h, h - cy));

    const int slot = vita_gl::sw565_ring;
    vita_gl::sw565_ring = (vita_gl::sw565_ring + 1) % vita_gl::kSwRing;
    glBindTexture(GL_TEXTURE_2D, vita_gl::sw565_tex[slot]);
    if (vita_gl::sw565_w[slot] != w || vita_gl::sw565_h[slot] != h || !vita_gl::sw565_ptr[slot]) {
        vita_gl::sw565_w[slot] = w;
        vita_gl::sw565_h[slot] = h;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, static_cast<GLsizei>(w), static_cast<GLsizei>(h), 0, GL_RGB,
                     GL_UNSIGNED_SHORT_5_6_5, nullptr);
        vita_gl::sw565_ptr[slot] = static_cast<uint16_t *>(vglGetTexDataPointer(GL_TEXTURE_2D));
    }
    if (vita_gl::sw565_ptr[slot]) {
        const uint32_t tex_stride = (w + 7u) & ~7u;   // PowerVR linear texture stride alignment (8 px)
        if (pitch == tex_stride * 2u) {
            std::memcpy(vita_gl::sw565_ptr[slot], px, static_cast<size_t>(h) * pitch);
        } else {
            for (uint32_t y = 0; y < h; y++)
                std::memcpy(vita_gl::sw565_ptr[slot] + static_cast<size_t>(y) * tex_stride,
                            px + static_cast<size_t>(y) * pitch, w * 2u);
        }
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, static_cast<GLsizei>(w), static_cast<GLsizei>(h), GL_RGB,
                        GL_UNSIGNED_SHORT_5_6_5, px);
    }

    glViewport(0, 0, vita_gl::kScreenW, vita_gl::kScreenH);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0.f, 0.f, 0.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT);

    vita_gl::fit_viewport(cw, ch, &last_vx, &last_vy, &last_vw, &last_vh);
    last_game_w = cw;
    last_game_h = ch;

    const float u0 = static_cast<float>(cx) / static_cast<float>(w);
    const float v0 = static_cast<float>(cy) / static_cast<float>(h);
    const float u1 = static_cast<float>(cx + cw) / static_cast<float>(w);
    const float v1 = static_cast<float>(cy + ch) / static_cast<float>(h);
    vita_gl::blit_quad(vita_gl::sw565_tex[slot], u0, v0, u1, v1, last_vx, last_vy, last_vw, last_vh);
    const uint64_t t_swap_us = SDL_GetPerformanceCounter();
    vglSwapBuffers(GL_FALSE);
    const uint64_t t_end_us = SDL_GetPerformanceCounter();
    vita_gl::sw_st.sub_us += (t_swap_us - t_start_us);
    vita_gl::sw_st.swap_us += (t_end_us - t_swap_us);
    vita_gl::sw_st.frames++;
    vita_gl::sw_st.w = w;
    vita_gl::sw_st.h = h;
    vita_gl::sw_stats_tick();
}

Crop widescreen_vote(bool bars_black, uint32_t game_w, uint32_t game_h) {
    if (bars_black && settings::get().widescreen && game_w == 640 && game_h == 480)
        return Crop{0, 60, 640, 360};
    return Crop{0, 0, game_w, game_h};
}

void set_game_size(uint32_t w, uint32_t h) {
    if (w) last_game_w = w;
    if (h) last_game_h = h;
}

bool window_to_game(float wx, float wy, int *gx, int *gy) {
    if (!last_vw || !last_vh) return false;
    const float top_y = static_cast<float>(vita_gl::kScreenH - (last_vy + last_vh));
    const float u = (wx - static_cast<float>(last_vx)) / static_cast<float>(last_vw);
    const float v = (wy - top_y) / static_cast<float>(last_vh);
    if (u < 0.f || u >= 1.f || v < 0.f || v >= 1.f) return false;
    if (gx) *gx = static_cast<int>(u * static_cast<float>(last_game_w));
    if (gy) *gy = static_cast<int>(v * static_cast<float>(last_game_h));
    return true;
}

uint32_t render_scale(uint32_t, uint32_t) { return 1; }

}  // namespace host::gpu
