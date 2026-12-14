// Lightweight SDL3 subset on PS Vita native APIs (sceCtrl, sceAudioOut, sceKernel),
// modeled after runtime/src/psp/sdl_psp.cpp.
// Uses SDL3 headers only; no full SDL3 library build is needed.
#ifdef __vita__
#include <SDL3/SDL.h>
#define SDL_MAIN_NOIMPL   // declarations only (SDL_main_func, SDL_RunApp)
#include <SDL3/SDL_main.h>

#include <malloc.h>
#include <psp2/audioout.h>
#include <psp2/ctrl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <vector>

#include "runtime.h"
#include "user32.h"

namespace {

char g_error[256] = "";
uint64_t t0 = 0;

uint64_t now_us() {
    const uint64_t t = sceKernelGetProcessTimeWide();
    if (!t0) t0 = t;
    return t - t0;
}

// ---------- events & gamepad ----------
std::mutex ev_mutex;
std::deque<SDL_Event> events;
bool pad_announced = false;
SceCtrlData pad_now{}, pad_prev{};
bool ctrl_ready = false;
std::atomic<bool> power_suspend_ev{false};
std::atomic<bool> power_resume_ev{false};
bool power_cb_started = false;
uint64_t last_resume_ms = 0;

int power_cb(int /*notifyId*/, int /*notifyCount*/, int powerInfo, void * /*common*/) {
    if (powerInfo & (SCE_POWER_CB_SYSTEM_SUSPEND | SCE_POWER_CB_APP_SUSPEND))
        power_suspend_ev.store(true, std::memory_order_release);
    if (powerInfo & (SCE_POWER_CB_SYSTEM_RESUME | SCE_POWER_CB_APP_RESUME | SCE_POWER_CB_AFTER_SYSTEM_RESUME))
        power_resume_ev.store(true, std::memory_order_release);
    return 0;
}

int power_cb_thread(SceSize, void *) {
    const SceUID cbid = sceKernelCreateCallback("power_cb", 0, power_cb, nullptr);
    if (cbid >= 0) {
        scePowerRegisterCallback(cbid);
        for (;;) sceKernelDelayThreadCB(1000000);
    }
    return 0;
}

void power_cb_init() {
    if (power_cb_started) return;
    power_cb_started = true;
    const SceUID th = sceKernelCreateThread("power_cb", power_cb_thread, 0x10000100, 0x4000, 0, 0, nullptr);
    if (th >= 0) sceKernelStartThread(th, 0, nullptr);
}

struct PadButton { unsigned mask; SDL_GamepadButton button; };
constexpr PadButton kButtons[] = {
    {SCE_CTRL_CROSS, SDL_GAMEPAD_BUTTON_SOUTH},
    {SCE_CTRL_CIRCLE, SDL_GAMEPAD_BUTTON_EAST},
    {SCE_CTRL_SQUARE, SDL_GAMEPAD_BUTTON_WEST},
    {SCE_CTRL_TRIANGLE, SDL_GAMEPAD_BUTTON_NORTH},
    {SCE_CTRL_LTRIGGER, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER},
    {SCE_CTRL_RTRIGGER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
    {SCE_CTRL_SELECT, SDL_GAMEPAD_BUTTON_BACK},
    {SCE_CTRL_START, SDL_GAMEPAD_BUTTON_START},
    {SCE_CTRL_UP, SDL_GAMEPAD_BUTTON_DPAD_UP},
    {SCE_CTRL_DOWN, SDL_GAMEPAD_BUTTON_DPAD_DOWN},
    {SCE_CTRL_LEFT, SDL_GAMEPAD_BUTTON_DPAD_LEFT},
    {SCE_CTRL_RIGHT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT},
};
constexpr SDL_JoystickID kPadId = 1;

void ctrl_init() {
    if (ctrl_ready) return;
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    ctrl_ready = true;
}

int16_t stick(unsigned char v) {   // 0..255 (128 centre) -> SDL's -32768..32767
    const int s = (static_cast<int>(v) - 128) * 256;
    return static_cast<int16_t>(std::clamp(s, -32768, 32767));
}

void push(const SDL_Event &e) {
    std::lock_guard<std::mutex> lock(ev_mutex);
    events.push_back(e);
}

void poll_pad() {
    ctrl_init();
    power_cb_init();
    if (power_suspend_ev.exchange(false, std::memory_order_acq_rel)) {
        w32::cd_audio_on_suspend();
    }
    if (power_resume_ev.exchange(false, std::memory_order_acq_rel)) {
        const uint64_t now_ms = now_us() / 1000;
        if (!last_resume_ms || now_ms - last_resume_ms >= 1000) {
            last_resume_ms = now_ms;
            rt::reopen_log_file();
            w32::cd_audio_on_resume();
            w32::request_race_pause();
            rt::log("vita: resumed from sleep\n");
        }
    }
    const uint64_t ns = now_us() * 1000;
    if (!pad_announced) {
        pad_announced = true;
        SDL_Event e{};
        e.gdevice.type = SDL_EVENT_GAMEPAD_ADDED;
        e.gdevice.timestamp = ns;
        e.gdevice.which = kPadId;
        push(e);
    }
    pad_prev = pad_now;
    sceCtrlPeekBufferPositive(0, &pad_now, 1);
    for (const PadButton &b : kButtons) {
        const bool was = (pad_prev.buttons & b.mask) != 0;
        const bool is = (pad_now.buttons & b.mask) != 0;
        if (was == is) continue;
        SDL_Event e{};
        e.gbutton.type = is ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
        e.gbutton.timestamp = ns;
        e.gbutton.which = kPadId;
        e.gbutton.button = static_cast<Uint8>(b.button);
        e.gbutton.down = is;
        push(e);
    }
    struct Axis { unsigned char now, prev; SDL_GamepadAxis sdl; };
    const Axis axes[4] = {
        {pad_now.lx, pad_prev.lx, SDL_GAMEPAD_AXIS_LEFTX},
        {pad_now.ly, pad_prev.ly, SDL_GAMEPAD_AXIS_LEFTY},
        {pad_now.rx, pad_prev.rx, SDL_GAMEPAD_AXIS_RIGHTX},
        {pad_now.ry, pad_prev.ry, SDL_GAMEPAD_AXIS_RIGHTY},
    };
    for (const Axis &a : axes) {
        if (a.now == a.prev) continue;
        SDL_Event e{};
        e.gaxis.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
        e.gaxis.timestamp = ns;
        e.gaxis.which = kPadId;
        e.gaxis.axis = static_cast<Uint8>(a.sdl);
        e.gaxis.value = stick(a.now);
        push(e);
    }
}

// ---------- audio ----------
constexpr int kSamples = 1024;   // ~21 ms at 48 kHz / ~23 ms at 44.1 kHz (multiple of 64 for sceAudioOut)
SDL_AudioSpec device_spec{SDL_AUDIO_S16LE, 2, 48000};
SDL_AudioPostmixCallback postmix = nullptr;
void *postmix_user = nullptr;
float device_gain = 1.f;

}  // namespace

struct SDL_AudioStream {
    SDL_AudioSpec src{};
    int out_freq = 48000;
    SDL_AudioStreamCallback get = nullptr;
    void *user = nullptr;
    std::vector<uint8_t> data;
    int port = -1;
    SceUID thread = -1;
    volatile bool running = false;
};

namespace {

int bytes_per_frame(const SDL_AudioSpec &s) { return SDL_AUDIO_BYTESIZE(s.format) * s.channels; }

int audio_thread(SceSize, void *argp) {
    SDL_AudioStream *s = *static_cast<SDL_AudioStream **>(argp);
    int16_t *bufs = static_cast<int16_t *>(memalign(64, sizeof(int16_t) * kSamples * 2 * 2));
    if (!bufs) return 0;
    int cur = 0;
    const bool half = s->src.freq * 2 == s->out_freq;
    const int src_frames = half ? kSamples / 2 : kSamples;
    std::vector<int16_t> half_buf(half ? static_cast<size_t>(src_frames) * 2 : 0);
    int16_t prev_l = 0, prev_r = 0;
    const int need = src_frames * bytes_per_frame(s->src);
    const uint32_t budget_us = static_cast<uint32_t>(kSamples * 1000000ull / static_cast<uint64_t>(s->out_freq));
    uint32_t t_ready = sceKernelGetProcessTimeLow();
    float last_gain = -1.f;
    while (s->running) {
        int16_t *out = bufs + cur * kSamples * 2;
        int16_t *dst = half ? half_buf.data() : out;
        cur ^= 1;
        prof::audio_cpu(+1);
        const int have = static_cast<int>(s->data.size());
        if (have < need && s->get) s->get(s->user, s, need - have, need);
        const int n = std::min(need, static_cast<int>(s->data.size()));
        if (s->src.format == SDL_AUDIO_F32) {
            const float *f = reinterpret_cast<const float *>(s->data.data());
            const int vals = n / 4;
            for (int i = 0; i < src_frames * 2; i++)
                dst[i] = i < vals ? static_cast<int16_t>(std::clamp(f[i] * 32767.f, -32768.f, 32767.f)) : 0;
        } else {
            std::memcpy(dst, s->data.data(), static_cast<size_t>(n));
            std::memset(reinterpret_cast<uint8_t *>(dst) + n, 0, static_cast<size_t>(src_frames * 4 - n));
        }
        if (half) {
            for (int i = 0; i < src_frames; i++) {
                const int16_t l = dst[2 * i], r = dst[2 * i + 1];
                out[4 * i] = static_cast<int16_t>((prev_l + l) >> 1);
                out[4 * i + 1] = static_cast<int16_t>((prev_r + r) >> 1);
                out[4 * i + 2] = l;
                out[4 * i + 3] = r;
                prev_l = l;
                prev_r = r;
            }
        }
        s->data.erase(s->data.begin(), s->data.begin() + n);
        if (postmix) postmix(postmix_user, &device_spec, nullptr, 0);
        if (device_gain != last_gain) {
            last_gain = device_gain;
            const int v = static_cast<int>(SCE_AUDIO_VOLUME_0DB * std::clamp(device_gain, 0.f, 1.f));
            int vols[2] = {v, v};
            sceAudioOutSetVolume(s->port,
                                 static_cast<SceAudioOutChannelFlag>(SCE_AUDIO_VOLUME_FLAG_L_CH | SCE_AUDIO_VOLUME_FLAG_R_CH),
                                 vols);
        }
        prof::audio_cpu(-1);
        const uint32_t t_made = sceKernelGetProcessTimeLow();
        const int out_r = sceAudioOutOutput(s->port, out);
        if (out_r < 0) {
            if (out_r == static_cast<int>(SCE_AUDIO_OUT_ERROR_INVALID_PORT)) {
                const SceAudioOutPortType ptype =
                    s->out_freq == 48000 ? SCE_AUDIO_OUT_PORT_TYPE_MAIN : SCE_AUDIO_OUT_PORT_TYPE_BGM;
                sceAudioOutReleasePort(s->port);
                s->port = sceAudioOutOpenPort(ptype, kSamples, s->out_freq, SCE_AUDIO_OUT_MODE_STEREO);
                last_gain = -1.f;
                rt::log_queued("audio: reopened Vita port %d after error 0x%x\n", s->port, out_r);
            }
            sceKernelDelayThread(10000);
        }
        const uint32_t t_out = sceKernelGetProcessTimeLow();
        prof::audio_block(t_made - t_ready, t_out - t_made, budget_us);
        t_ready = t_out;
    }
    free(bufs);
    return 0;
}

// ---------- surfaces (dev snapshots) ----------
uint32_t read_pixel(const SDL_Surface *s, int x, int y) {   // -> 0xRRGGBB
    const uint8_t *row = static_cast<const uint8_t *>(s->pixels) + static_cast<size_t>(y) * s->pitch;
    auto x5 = [](unsigned v) { return (v << 3) | (v >> 2); };
    auto x6 = [](unsigned v) { return (v << 2) | (v >> 4); };
    auto x4 = [](unsigned v) { return v * 17; };
    if (SDL_BYTESPERPIXEL(s->format) == 4) {
        const uint8_t *p = row + x * 4;
        if (s->format == SDL_PIXELFORMAT_ABGR8888) return p[0] << 16 | p[1] << 8 | p[2];
        return p[2] << 16 | p[1] << 8 | p[0];
    }
    const unsigned v = reinterpret_cast<const uint16_t *>(row)[x];
    switch (s->format) {
    case SDL_PIXELFORMAT_RGB565: return x5(v >> 11) << 16 | x6((v >> 5) & 63) << 8 | x5(v & 31);
    case SDL_PIXELFORMAT_BGR565: return x5(v & 31) << 16 | x6((v >> 5) & 63) << 8 | x5(v >> 11);
    case SDL_PIXELFORMAT_ARGB1555: return x5((v >> 10) & 31) << 16 | x5((v >> 5) & 31) << 8 | x5(v & 31);
    case SDL_PIXELFORMAT_ABGR1555: return x5(v & 31) << 16 | x5((v >> 5) & 31) << 8 | x5((v >> 10) & 31);
    case SDL_PIXELFORMAT_ARGB4444: return x4((v >> 8) & 15) << 16 | x4((v >> 4) & 15) << 8 | x4(v & 15);
    case SDL_PIXELFORMAT_ABGR4444: return x4(v & 15) << 16 | x4((v >> 4) & 15) << 8 | x4((v >> 8) & 15);
    default: return 0;
    }
}

void put16(FILE *f, uint16_t v) { fwrite(&v, 2, 1, f); }
void put32(FILE *f, uint32_t v) { fwrite(&v, 4, 1, f); }

}  // namespace

extern "C" {

// ---------- entry, init, errors ----------
int SDL_RunApp(int argc, char *argv[], SDL_main_func mainFunction, void *) {
    static char name[] = "motoracer";
    static char *default_argv[] = {name, nullptr};
    if (argc <= 0 || !argv) { argc = 1; argv = default_argv; }
    const int r = mainFunction(argc, argv);
    sceKernelExitProcess(r);
    return r;
}

bool SDL_Init(SDL_InitFlags flags) { return SDL_InitSubSystem(flags); }
bool SDL_InitSubSystem(SDL_InitFlags flags) {
    if (flags & (SDL_INIT_GAMEPAD | SDL_INIT_JOYSTICK)) ctrl_init();
    return true;
}
const char *SDL_GetError(void) { return g_error; }
bool SDL_SetError(SDL_PRINTF_FORMAT_STRING const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_error, sizeof g_error, fmt, ap);
    va_end(ap);
    return false;
}
bool SDL_ShowSimpleMessageBox(SDL_MessageBoxFlags, const char *title, const char *message, SDL_Window *) {
    rt::log("%s: %s\n", title ? title : "", message ? message : "");
    return true;
}
void SDL_free(void *p) { free(p); }
const char *SDL_GetBasePath(void) { return "app0:/"; }

// ---------- time ----------
Uint64 SDL_GetTicks(void) { return now_us() / 1000; }
Uint64 SDL_GetTicksNS(void) { return now_us() * 1000; }
Uint64 SDL_GetPerformanceCounter(void) { return now_us(); }
Uint64 SDL_GetPerformanceFrequency(void) { return 1000000ull; }
void SDL_Delay(Uint32 ms) { sceKernelDelayThread(ms * 1000); }
void SDL_DelayPrecise(Uint64 ns) { sceKernelDelayThread(static_cast<SceUInt>(ns / 1000)); }
SDL_TimerID SDL_AddTimer(Uint32, SDL_TimerCallback, void *) { return 0; }
const char *SDL_GetScancodeName(SDL_Scancode) { return ""; }

// ---------- window / display ----------
static SDL_DisplayMode g_mode = [] {
    SDL_DisplayMode m{};
    m.displayID = 1;
    m.format = SDL_PIXELFORMAT_ABGR8888;
    m.w = 960;
    m.h = 544;
    m.pixel_density = 1.f;
    m.refresh_rate = 60.f;
    return m;
}();
static int g_window_tag;
SDL_DisplayID SDL_GetPrimaryDisplay(void) { return 1; }
SDL_DisplayID SDL_GetDisplayForWindow(SDL_Window *) { return 1; }
const SDL_DisplayMode *SDL_GetCurrentDisplayMode(SDL_DisplayID) { return &g_mode; }
SDL_Window *SDL_CreateWindow(const char *, int, int, SDL_WindowFlags) { return reinterpret_cast<SDL_Window *>(&g_window_tag); }
void SDL_DestroyWindow(SDL_Window *) {}
bool SDL_SetWindowFullscreen(SDL_Window *, bool) { return true; }
SDL_WindowFlags SDL_GetWindowFlags(SDL_Window *) { return SDL_WINDOW_FULLSCREEN; }
SDL_WindowID SDL_GetWindowID(SDL_Window *) { return 1; }
bool SDL_GetWindowSize(SDL_Window *, int *w, int *h) {
    if (w) *w = 960;
    if (h) *h = 544;
    return true;
}

// ---------- events ----------
void SDL_PumpEvents(void) { poll_pad(); }
bool SDL_PollEvent(SDL_Event *event) {
    poll_pad();
    std::lock_guard<std::mutex> lock(ev_mutex);
    if (events.empty()) return false;
    if (event) *event = events.front();
    events.pop_front();
    return true;
}
bool SDL_PushEvent(SDL_Event *event) {
    if (!event) return false;
    push(*event);
    return true;
}

// ---------- gamepad (the built-in pad) ----------
static int g_pad_tag;
bool SDL_HasGamepad(void) { return true; }
SDL_JoystickID *SDL_GetGamepads(int *count) {
    auto *ids = static_cast<SDL_JoystickID *>(malloc(2 * sizeof(SDL_JoystickID)));
    ids[0] = kPadId;
    ids[1] = 0;
    if (count) *count = 1;
    return ids;
}
SDL_Gamepad *SDL_OpenGamepad(SDL_JoystickID id) {
    ctrl_init();
    return id == kPadId ? reinterpret_cast<SDL_Gamepad *>(&g_pad_tag) : nullptr;
}
void SDL_CloseGamepad(SDL_Gamepad *) {}
bool SDL_GamepadConnected(SDL_Gamepad *g) { return g != nullptr; }
SDL_JoystickID SDL_GetGamepadID(SDL_Gamepad *g) { return g ? kPadId : 0; }
const char *SDL_GetGamepadName(SDL_Gamepad *) { return "PS Vita builtin controller"; }
bool SDL_GetGamepadButton(SDL_Gamepad *, SDL_GamepadButton button) {
    for (const PadButton &b : kButtons)
        if (b.button == button) return (pad_now.buttons & b.mask) != 0;
    return false;
}
Sint16 SDL_GetGamepadAxis(SDL_Gamepad *, SDL_GamepadAxis axis) {
    switch (axis) {
    case SDL_GAMEPAD_AXIS_LEFTX: return stick(pad_now.lx);
    case SDL_GAMEPAD_AXIS_LEFTY: return stick(pad_now.ly);
    case SDL_GAMEPAD_AXIS_RIGHTX: return stick(pad_now.rx);
    case SDL_GAMEPAD_AXIS_RIGHTY: return stick(pad_now.ry);
    default: return 0;
    }
}
Uint16 SDL_GetGamepadVendor(SDL_Gamepad *) { return 0x054C; }
Uint16 SDL_GetGamepadProduct(SDL_Gamepad *) { return 0x069A; }
SDL_GamepadType SDL_GetGamepadType(SDL_Gamepad *) { return SDL_GAMEPAD_TYPE_PS4; }
SDL_GamepadButtonLabel SDL_GetGamepadButtonLabel(SDL_Gamepad *, SDL_GamepadButton button) {
    switch (button) {
    case SDL_GAMEPAD_BUTTON_SOUTH: return SDL_GAMEPAD_BUTTON_LABEL_CROSS;
    case SDL_GAMEPAD_BUTTON_EAST: return SDL_GAMEPAD_BUTTON_LABEL_CIRCLE;
    case SDL_GAMEPAD_BUTTON_WEST: return SDL_GAMEPAD_BUTTON_LABEL_SQUARE;
    case SDL_GAMEPAD_BUTTON_NORTH: return SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE;
    default: return SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN;
    }
}

// ---------- joystick fallbacks (the built-in controller is exposed as a gamepad above) ----------
bool SDL_IsGamepad(SDL_JoystickID id) { return id == kPadId; }
SDL_JoystickID *SDL_GetJoysticks(int *count) { return SDL_GetGamepads(count); }
const char *SDL_GetJoystickNameForID(SDL_JoystickID id) { return id == kPadId ? "PS Vita builtin controller" : nullptr; }
Uint16 SDL_GetJoystickVendorForID(SDL_JoystickID id) { return id == kPadId ? 0x054C : 0; }
Uint16 SDL_GetJoystickProductForID(SDL_JoystickID id) { return id == kPadId ? 0x069A : 0; }
SDL_Joystick *SDL_OpenJoystick(SDL_JoystickID) { return nullptr; }
void SDL_CloseJoystick(SDL_Joystick *) {}
bool SDL_JoystickConnected(SDL_Joystick *) { return false; }
const char *SDL_GetJoystickName(SDL_Joystick *) { return ""; }
int SDL_GetNumJoystickAxes(SDL_Joystick *) { return 0; }
int SDL_GetNumJoystickButtons(SDL_Joystick *) { return 0; }
int SDL_GetNumJoystickHats(SDL_Joystick *) { return 0; }
Sint16 SDL_GetJoystickAxis(SDL_Joystick *, int) { return 0; }
bool SDL_GetJoystickButton(SDL_Joystick *, int) { return false; }
Uint8 SDL_GetJoystickHat(SDL_Joystick *, int) { return 0; }
SDL_JoystickID SDL_AttachVirtualJoystick(const SDL_VirtualJoystickDesc *) { return 0; }
bool SDL_DetachVirtualJoystick(SDL_JoystickID) { return false; }

// ---------- audio ----------
SDL_AudioDeviceID SDL_OpenAudioDevice(SDL_AudioDeviceID, const SDL_AudioSpec *) { return 2; }
const char *SDL_GetAudioDeviceName(SDL_AudioDeviceID) { return "PS Vita audio"; }
bool SDL_GetAudioDeviceFormat(SDL_AudioDeviceID, SDL_AudioSpec *spec, int *sample_frames) {
    if (spec) *spec = device_spec;
    if (sample_frames) *sample_frames = kSamples;
    return true;
}
bool SDL_SetAudioPostmixCallback(SDL_AudioDeviceID, SDL_AudioPostmixCallback cb, void *user) {
    postmix = cb;
    postmix_user = user;
    return true;
}
bool SDL_SetAudioDeviceGain(SDL_AudioDeviceID, float gain) {
    device_gain = gain;
    return true;
}
SDL_AudioStream *SDL_CreateAudioStream(const SDL_AudioSpec *src, const SDL_AudioSpec *dst) {
    const bool valid_freq = src && (src->freq == 48000 || src->freq == 44100 || src->freq == 24000 || src->freq == 22050);
    if (!src || src->channels != 2 || !valid_freq ||
        (src->format != SDL_AUDIO_S16LE && src->format != SDL_AUDIO_F32)) {
        rt::log("Vita audio: unsupported stream format %x/%d/%d\n", src ? src->format : 0,
                src ? src->channels : 0, src ? src->freq : 0);
        SDL_SetError("Vita audio: unsupported stream format %x/%d/%d", src ? src->format : 0,
                     src ? src->channels : 0, src ? src->freq : 0);
        return nullptr;
    }
    (void)dst;
    auto *s = new SDL_AudioStream;
    s->src = *src;
    s->out_freq = (src->freq == 44100 || src->freq == 22050) ? 44100 : 48000;
    return s;
}
bool SDL_SetAudioStreamGetCallback(SDL_AudioStream *s, SDL_AudioStreamCallback cb, void *user) {
    s->get = cb;
    s->user = user;
    return true;
}
bool SDL_PutAudioStreamData(SDL_AudioStream *s, const void *buf, int len) {
    const auto *p = static_cast<const uint8_t *>(buf);
    s->data.insert(s->data.end(), p, p + len);
    return true;
}
bool SDL_BindAudioStream(SDL_AudioDeviceID, SDL_AudioStream *s) {
    // SCE_AUDIO_OUT_PORT_TYPE_MAIN requires 48000 Hz; SCE_AUDIO_OUT_PORT_TYPE_BGM supports 44100 Hz (CD music).
    const SceAudioOutPortType ptype = s->out_freq == 48000 ? SCE_AUDIO_OUT_PORT_TYPE_MAIN : SCE_AUDIO_OUT_PORT_TYPE_BGM;
    s->port = sceAudioOutOpenPort(ptype, kSamples, s->out_freq, SCE_AUDIO_OUT_MODE_STEREO);
    if (s->port < 0) {
        rt::log("audio: sceAudioOutOpenPort(type=%d, freq=%d) failed: 0x%x\n", static_cast<int>(ptype), s->out_freq, s->port);
        return SDL_SetError("sceAudioOutOpenPort failed: 0x%x", s->port);
    }
    s->running = true;
    s->thread = sceKernelCreateThread("audio", audio_thread, 0x10000100, 0x10000, 0, 0, nullptr);
    if (s->thread < 0) {
        sceAudioOutReleasePort(s->port);
        s->port = -1;
        s->running = false;
        rt::log("audio: sceKernelCreateThread failed: 0x%x\n", s->thread);
        return SDL_SetError("audio thread failed: 0x%x", s->thread);
    }
    SDL_AudioStream *arg = s;
    sceKernelStartThread(s->thread, sizeof arg, &arg);
    rt::log("audio: Vita port %d (%s, %d Hz -> %d Hz)\n", s->port, s->src.format == SDL_AUDIO_F32 ? "f32" : "s16",
            s->src.freq, s->out_freq);
    return true;
}
void SDL_UnbindAudioStream(SDL_AudioStream *s) {
    if (!s || s->thread < 0) return;
    s->running = false;
    sceKernelWaitThreadEnd(s->thread, nullptr, nullptr);
    sceKernelDeleteThread(s->thread);
    s->thread = -1;
    sceAudioOutReleasePort(s->port);
    s->port = -1;
}
void SDL_DestroyAudioStream(SDL_AudioStream *s) {
    if (!s) return;
    SDL_UnbindAudioStream(s);
    delete s;
}

// ---------- surfaces (dev snapshots) ----------
SDL_Surface *SDL_CreateSurfaceFrom(int width, int height, SDL_PixelFormat format, void *pixels, int pitch) {
    auto *s = static_cast<SDL_Surface *>(calloc(1, sizeof(SDL_Surface)));
    s->format = format;
    s->w = width;
    s->h = height;
    s->pitch = pitch;
    s->pixels = pixels;
    s->refcount = 1;
    return s;
}
void SDL_DestroySurface(SDL_Surface *s) { free(s); }
bool SDL_SaveBMP(SDL_Surface *s, const char *file) {
    FILE *f = fopen(file, "wb");
    if (!f) return SDL_SetError("cannot write %s", file);
    const uint32_t row = static_cast<uint32_t>((s->w * 3 + 3) & ~3), size = row * static_cast<uint32_t>(s->h);
    fwrite("BM", 1, 2, f);
    put32(f, 54 + size); put32(f, 0); put32(f, 54);
    put32(f, 40); put32(f, static_cast<uint32_t>(s->w)); put32(f, static_cast<uint32_t>(s->h));
    put16(f, 1); put16(f, 24); put32(f, 0); put32(f, size); put32(f, 2835); put32(f, 2835); put32(f, 0); put32(f, 0);
    std::vector<uint8_t> line(row, 0);
    for (int y = s->h - 1; y >= 0; y--) {
        for (int x = 0; x < s->w; x++) {
            const uint32_t c = read_pixel(s, x, y);
            line[x * 3] = c & 255;
            line[x * 3 + 1] = (c >> 8) & 255;
            line[x * 3 + 2] = (c >> 16) & 255;
        }
        fwrite(line.data(), 1, row, f);
    }
    fclose(f);
    return true;
}

}  // extern "C"
#endif
