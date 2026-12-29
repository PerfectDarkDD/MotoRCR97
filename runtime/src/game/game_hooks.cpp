// Game-specific behaviour layered on the recompiled code: callbacks the translator inserts at
// fixed instructions (GAME_HOOKS in recompiler/recomp/translate.py) and a per-frame tick.
//
// SCREEN MODE list (Direct3D renderer, CustomModes=1). The game cycles through a table of display
// modes it built from EnumDisplayModes (0x5d8954, 36-byte entries, count at 0x4ee984), ordered by
// area. The runtime owns that table and shows one of two curated lists:
//  - 16/9 MODE off: 4:3 modes 320x240 .. 1920x1440.
//  - 16/9 MODE on: modes whose wide band is a common resolution. The game's 16/9 mode keeps a 4:3
//    display mode and renders a w x w*9/16 band into an offscreen target, so 1920x1440 renders a
//    native 1920x1080 picture. The label hook shows every entry as its band (1920*1080, and the
//    original 640x480 as 640*360).
//  - 16:10 entries in the same list (1280*800 for the Steam Deck, 1920*1200, 2560*1600): the band
//    height is computed once in the viewport setup (0x499b80); game_hook_band makes it w*10/16.
//    The game keys modes by area, so a 16:10 entry uses its 4:3 mode made 2 rows taller (1280x962):
//    distinct from the 16:9 entry, 0.2% off square pixels (focal lengths scale with H/480).
// The original 320x240 / 512x384 / 640x480 stay in both lists: the menus and the game's own
// fallbacks set those modes and require them in the table (0x474ca0).
//
// Screen mode memory: the game saves only the size class (0 = 320x240, 1 = 512x384,
// 2 = 640x480), so a larger mode came back as 640x480 after a restart. The runtime remembers the
// chosen mode per orientation in <game dir>/recomp_state.txt and restores it after the game loads
// its options.
#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "game/game_hooks.h"
#include "platform/platform.h"
#include "core/textio.h"
#include "runtime.h"
#include "game/settings.h"
#include "user32.h"

using namespace rt;

#ifdef RECOMP_COUNT_INSNS
extern "C" uint64_t recomp_icount;
uint64_t recomp_icount = 0;
#ifdef RECOMP_COUNT_INSNS
extern "C" uint64_t recomp_icf[0x100000];
uint64_t recomp_icf[0x100000];   // per guest function (entry - 0x400000), see recomp.h
extern "C" uint32_t recomp_icv[0x100000];
uint32_t recomp_icv[0x100000];   // per instruction address
#endif
#endif

namespace {

// The live mode class (0x4dc0c8, saved as "ScreenMode") and 16/9 flag (0x4dc0d4, "Mode_169")
// are forced to 2 / 0 while the 640x480 menus run (0x409f97); the menus and Options page work on
// copies that are put back when a race starts (0x40ba44). The runtime uses the copies.
constexpr uint32_t MODE_AREA = 0x4dc0cc;      // width*height of the selected mode
constexpr uint32_t MODE_INDEX = 0x4dc0d0;     // table index of the selected mode
constexpr uint32_t MODE_169 = 0x504e80;       // Options > 16/9 MODE (menu copy of 0x4dc0d4)
constexpr uint32_t D3D_OFF = 0x4dc070;        // Options > D3D: 1 = OFF (software renderer)
constexpr uint32_t OPTIONS_CLASS = 0x504bc4;  // menu copy of the mode class 0x4dc0c8
constexpr uint32_t MODE_LABEL = 0x53f3c0;     // "%d*%d" text of the Options page
constexpr uint32_t MODE_MIN = 0x4ee97c, MODE_MAX = 0x4ee980, MODE_COUNT = 0x4ee984;
constexpr uint32_t MODE_TABLE = 0x5d8954, MODE_STRIDE = 36;   // r,g,b masks, w, h, bpp, area, class
constexpr uint32_t AREA_640 = 640 * 480;
const char *kStateFile = "recomp_state.txt";
constexpr uint32_t TRACK_SECTIONS = 0x52c108 + 0x24;   // track sections drawn ahead (see below)
constexpr uint32_t ORIGINAL_SECTIONS = 10;
constexpr uint32_t DETAIL_TABLE = 0x51d1b8;

struct Mode { uint32_t w, h; };
#ifdef __vita__
const std::vector<Mode> kModes43 = {{320, 240}, {512, 384}, {640, 480}};
// 16:10 marker: 2 extra rows on the 4:3 internal mode (see the top of this file).
constexpr uint32_t ROWS_1610 = 2;
constexpr Mode wide_mode(uint32_t w, bool w1610) { return {w, w * 3 / 4 + (w1610 ? ROWS_1610 : 0)}; }
bool is_1610(Mode m) { return m.h == m.w * 3 / 4 + ROWS_1610; }
uint32_t band_height(Mode m) { return is_1610(m) ? m.w * 10 / 16 : m.w * 9 / 16; }
// PS Vita (960x544): 640x480 gives a fast 640x360 16:9 band; 960x720 gives a native 960x540 16:9 band.
const std::vector<Mode> kModes169Base = {{320, 240}, {512, 384}, {640, 480}, wide_mode(960, false)};
#else
const std::vector<Mode> kModes43 = {{320, 240},  {512, 384},   {640, 480},   {800, 600},
                                    {1024, 768}, {1280, 960},  {1600, 1200}, {1920, 1440}};
// 16:10 marker: 2 extra rows on the 4:3 internal mode (see the top of this file).
constexpr uint32_t ROWS_1610 = 2;
constexpr Mode wide_mode(uint32_t w, bool w1610) { return {w, w * 3 / 4 + (w1610 ? ROWS_1610 : 0)}; }
bool is_1610(Mode m) { return m.h == m.w * 3 / 4 + ROWS_1610; }
uint32_t band_height(Mode m) { return is_1610(m) ? m.w * 10 / 16 : m.w * 9 / 16; }
const std::vector<Mode> kModes169Base = {{320, 240},  {512, 384},   {640, 480},
                                     wide_mode(1280, false), wide_mode(1280, true),
                                     wide_mode(1920, false), wide_mode(1920, true),
                                     wide_mode(2560, false), wide_mode(2560, true),
                                     wide_mode(3840, false)};
#endif
// MOTORACER_PSP_PROFILE=1 (dev, docs/notes/21-psp-feasibility.md): a 480x360 entry whose 16:9 band is
// 480x270, the PSP screen; selected with 16/9 MODE on and never saved to recomp_state.txt.
bool psp_profile() {
#ifdef __PSP__
    return true;   // the PSP build always renders in this mode (GE target 480x360, docs/25)
#else
    static const bool on = getenv("MOTORACER_PSP_PROFILE") != nullptr;
    return on;
#endif
}
const std::vector<Mode> &modes169() {
    static const std::vector<Mode> list = [] {
        std::vector<Mode> l = kModes169Base;
        if (psp_profile()) l.insert(l.begin() + 1, Mode{480, 360});   // ordered by area
        return l;
    }();
    return list;
}
const std::vector<Mode> kModesOriginal = {{320, 240}, {512, 384}, {640, 480}};
#ifdef __vita__
const Mode kDefault169 = {960, 720};     // native 960x540 16:9 band on Vita (640x360 still selectable)
#else
const Mode kDefault169 = {1920, 1440};   // 1920x1080 band
#endif
enum List { LIST_43 = 0, LIST_169 = 1, LIST_ORIGINAL = 2 };

constexpr uint32_t WAVE_16BITS = 0x4db670;    // CONFIG.BPT "Wave16Bits" (1 = 16-bit, 0 = 8-bit)
constexpr uint32_t WAVE_STEREO = 0x503530;    // CONFIG.BPT "Stereo" (1 = Stereo, 0 = Mono)
constexpr uint32_t WAVE_RATE = 0x504568;      // CONFIG.BPT "ReplayRate" (Hz: 11025 / 22050)
constexpr uint32_t SOUND_MGR = 0x516aa0;      // audio manager ptr: [mgr+4] active, [mgr]->+0x24 rate, +0x2c stereo
constexpr uint32_t DEMO_ENABLED = 0x53e5f2;   // EA.dem attract-mode demo enabled flag
constexpr uint32_t DEMO_ACTIVE = 0x4e9830;    // non-zero while attract-mode demo is loading/playing
constexpr uint32_t PAUSE_DIALOG = 0x4e8904;   // active in-race / in-demo pause dialog object (0x436420)
constexpr uint32_t PAUSE_JOY_BTNS = 0x4dbe34; // 0x411a10's previous joyGetPosEx button mask (bit 0 = Cross -> VK_RETURN)

Mode remembered[2];       // [0] 4:3, [1] 16:9 (internal display mode)
int remembered_169 = -1;  // -1 = unset, 0 = 4:3, 1 = 16:9 (persisted so PS Home exits keep 16:9)
int remembered_vol[4] = {-1, -1, -1, -1};   // [1]=Master, [2]=SFX, [3]=CD (-1 = unset)
bool vol_dirty = false;
uint64_t vol_dirty_ms = 0;
uint32_t remembered_wave_bits = 0, remembered_wave_rate = 0;
int remembered_wave_stereo = -1;   // -1 = unset, 0 = mono, 1 = stereo
bool has_remembered_joy = false;
int32_t remembered_joy[7] = {};
int remembered_input_device = -1;   // -1 = unset, 2 = JOYSTICK, 4 = JOYPAD (persisted across PS Home exits)
uint32_t last_input_device = 0;
bool joy_restored = false;
bool mode169_restored = false;
int last_mode_169 = -1;
bool wave_synced = false;
uint32_t last_wave_bits = 0, last_wave_rate = 0, last_wave_stereo = 0;
bool state_loaded = false;
int table_list = -1;      // which List is in the game's table (-1: not built yet)
bool reselect = false;    // pick the remembered mode on the next tick (after an options load)
bool defaults_applied = false;
bool pad_seen = false;    // a controller answered at an earlier start (recomp_state.txt: Gamepad=1)
bool pad_layout = false;  // the documented layout was forced once (recomp_state.txt: PadLayout=1)
bool options_loaded = false;     // the game has read its options (CONFIG.BPT)   // first-run defaults done (recomp_state.txt: Defaults=1)
uint32_t last_area = 0;

bool active() {
    static const bool env_modes = getenv("MOTORACER_MODES") != nullptr;   // dev bisecting: hands off
    return settings::get().d3d && settings::get().custom_modes && !env_modes;
}

void load_state() {
    if (state_loaded) return;
    state_loaded = true;
    std::vector<std::string> lines;
    rt::read_lines(kStateFile, lines);
    for (std::string &line : lines) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        Mode m{};
        int iv = 0;
        uint32_t wb = 0, wr = 0;
        int ws = 0;
        int32_t jb[7] = {};
        if (sscanf(line.c_str(), "ScreenMode43=%ux%u", &m.w, &m.h) == 2) remembered[0] = m;
        if (sscanf(line.c_str(), "ScreenMode169=%ux%u", &m.w, &m.h) == 2) remembered[1] = m;
        if (sscanf(line.c_str(), "Mode169=%d", &iv) == 1) remembered_169 = iv ? 1 : 0;
        if (sscanf(line.c_str(), "MasterVolume=%d", &iv) == 1) remembered_vol[1] = std::clamp(iv, 0, 0xFFFF);
        if (sscanf(line.c_str(), "SfxVolume=%d", &iv) == 1) remembered_vol[2] = std::clamp(iv, 0, 0xFFFF);
        if (sscanf(line.c_str(), "CdVolume=%d", &iv) == 1) remembered_vol[3] = std::clamp(iv, 0, 0xFFFF);
        if (sscanf(line.c_str(), "WaveOutput=%u,%u,%d", &wb, &wr, &ws) == 3 &&
            (wb == 8 || wb == 16) && wr >= 8000 && wr <= 96000) {
            remembered_wave_bits = wb;
            remembered_wave_rate = wr;
            remembered_wave_stereo = ws ? 1 : 0;
        }
        if (sscanf(line.c_str(), "JoyBindings=%d,%d,%d,%d,%d,%d,%d",
                   &jb[0], &jb[1], &jb[2], &jb[3], &jb[4], &jb[5], &jb[6]) == 7) {
            for (int i = 0; i < 7; i++) remembered_joy[i] = jb[i];
            has_remembered_joy = true;
        }
        if (sscanf(line.c_str(), "InputDevice=%d", &iv) == 1 && (iv == 2 || iv == 4))
            remembered_input_device = iv;
        if (line == "Defaults=1") defaults_applied = true;
        if (line == "Gamepad=1") pad_seen = true;
        if (line == "PadLayout=1") pad_layout = true;
    }
}

void save_state() {
    if (psp_profile()) return;
    std::string out;
    if (remembered[0].w) out += "ScreenMode43=" + std::to_string(remembered[0].w) + "x" + std::to_string(remembered[0].h) + "\n";
    if (remembered[1].w) out += "ScreenMode169=" + std::to_string(remembered[1].w) + "x" + std::to_string(remembered[1].h) + "\n";
    if (remembered_169 >= 0) out += "Mode169=" + std::to_string(remembered_169) + "\n";
    if (remembered_vol[1] >= 0) out += "MasterVolume=" + std::to_string(remembered_vol[1]) + "\n";
    if (remembered_vol[2] >= 0) out += "SfxVolume=" + std::to_string(remembered_vol[2]) + "\n";
    if (remembered_vol[3] >= 0) out += "CdVolume=" + std::to_string(remembered_vol[3]) + "\n";
    if (remembered_wave_bits && remembered_wave_rate && remembered_wave_stereo >= 0) {
        out += "WaveOutput=" + std::to_string(remembered_wave_bits) + "," + std::to_string(remembered_wave_rate) +
               "," + std::to_string(remembered_wave_stereo) + "\n";
    }
    if (has_remembered_joy) {
        out += "JoyBindings=";
        for (int i = 0; i < 7; i++) out += (i ? "," : "") + std::to_string(remembered_joy[i]);
        out += "\n";
    }
    if (remembered_input_device == 2 || remembered_input_device == 4)
        out += "InputDevice=" + std::to_string(remembered_input_device) + "\n";
    if (defaults_applied) out += "Defaults=1\n";
    if (pad_seen) out += "Gamepad=1\n";
    if (pad_layout) out += "PadLayout=1\n";
    vol_dirty = false;
    rt::write_file(kStateFile, out);
}

// First run (no Defaults=1 in recomp_state.txt): a fresh GOG install starts at 640x480 4:3. Turn
// on the game's 16/9 MODE and pick the largest band that fits the display, in the display's
// shape (16:10 if it is nearer 1.6 than 1.78): Steam Deck 1280x800, 1080p 1920x1080, 1440p
// 2560x1440; at least 1280 wide, 4K stays a manual choice (slower machines). The game saves its
// options when it exits, so this happens once; later choices are the player's.
// Controller bindings: {keyboard VK, joystick input} per action at 0x53eae0, in the order of the
// game's control settings screen (Accelerate, Brake, Turn Left, Turn Right, Higher Gear, Lower Gear,
// Turbo/Stunts). Joystick inputs: -2/-3 X left/right, -4/-5 Y up/down, 0.. buttons (the runtime's
// order: A, B, X, Y, LB, RB, Back, Start, then RT/LT as 8/9 in joypad mode). The game's own default
// joystick layout is buttons 0/1 for throttle/brake and no stunt button; the preset is an Xbox 360
// layout: analog RT/LT on the Y axis, left stick steers, RB/LB shift up/down, A for stunts (Start
// already pauses, as Escape).
constexpr uint32_t BINDINGS = 0x53eae0;
constexpr uint32_t INPUT_DEVICE = 0x4dc11c;   // "InputDevice" (CONTROLLER): 2 = JOYSTICK
constexpr int32_t kFactoryJoy[7] = {0, 1, -2, -3, 2, 3, -1};
constexpr int32_t kXboxJoy[7] = {-4, -5, -2, -3, 5, 4, 0};
// PSP (docs/25): no analog triggers — Cross accelerates, Square brakes (the usual PSP racing layout),
// the nub / D-pad steer, R / L shift up / down, Circle for stunts / turbo; Start pauses, Select
// toggles the speedometer (Back, see speedometer_button).
constexpr int32_t kPspJoy[7] = {0, 2, -2, -3, 5, 4, 1};

// Set when the runtime itself switched a desktop's CONTROLLER from KEYBOARD to JOYSTICK
// (game_hook_input_loaded): the joystick bindings stored then were never the player's active choice
// (left from a JOYPAD session or an older preset, so not the factory layout), and the documented
// layout replaces them, once (PadLayout=1: the switch can repeat at every start, as the game's own
// startup check may store KEYBOARD again, and later changes are the player's). The PSP (pad only)
// keeps replacing just the factory / Xbox layouts.
bool preset_forced = false;

void apply_controller_preset() {
    if (has_remembered_joy && !joy_restored) {
        joy_restored = true;
        for (uint32_t i = 0; i < 7; i++) WR32(BINDINGS + 8 * i + 4, static_cast<uint32_t>(remembered_joy[i]));
        log("controller: restored saved joystick bindings from recomp_state.txt\n");
    }
    const uint32_t dev = RD32(INPUT_DEVICE);
#ifdef __vita__
    if (!settings::get().controller_preset || (dev != 2 && dev != 4)) return;
#else
    if (!settings::get().controller_preset || dev != 2) return;
#endif
    auto bound = [](const int32_t *layout) {
        for (uint32_t i = 0; i < 7; i++)
            if (static_cast<int32_t>(RD32(BINDINGS + 8 * i + 4)) != layout[i]) return false;
        return true;
    };
    const bool forced = preset_forced;
    preset_forced = false;
#if defined(__PSP__) || defined(__vita__)
    const int32_t *target = kPspJoy;   // also over the desktop's Xbox preset (a config copied from a PC)
#else
    const int32_t *target = kXboxJoy;
#endif
    if (bound(target) && !forced) return;   // applied
    if (!bound(kFactoryJoy) && !bound(kXboxJoy) && !forced) {   // the player's own bindings: kept
        static std::string logged;
        std::string layout;
        for (uint32_t i = 0; i < 7; i++) layout += " " + std::to_string(static_cast<int32_t>(RD32(BINDINGS + 8 * i + 4)));
        if (layout != logged) logged = layout, log("controller: own joystick bindings kept:%s\n", layout.c_str());
        return;
    }
    for (uint32_t i = 0; i < 7; i++) WR32(BINDINGS + 8 * i + 4, static_cast<uint32_t>(target[i]));
    if (forced) {
        pad_layout = true;
        save_state();
    }
#ifdef __PSP__
    log("controller: PSP layout applied (Cross/Square throttle/brake, nub/D-pad steer, R/L gears, Circle stunts)\n");
#elif defined(__vita__)
    log("controller: Vita/PSP layout applied (Cross/Square throttle/brake, stick/D-pad steer, R/L gears, Circle stunts)\n");
#else
    log("controller: Xbox layout preset applied (RT/LT throttle/brake, LB/RB gears, A stunts)\n");
#endif
}

// Controller settings screen (0x445380), a row's joystick column: the game prints "<action> Button
// <n>" for buttons and an arrow icon for the axes (so RT / LT, bound as Y up / down in JOYSTICK mode,
// showed as up / down arrows). With a controller connected the row reads "<action> RT", "<action> A",
// "<action> Cross", ... in the pad's own terms (w32::pad_input_label); steering keeps its arrows.
// eax = the binding {keyboard VK, joystick input}; [esp+0x18] = the action's name; the row text goes
// to [esp+0x58], which the game draws at 0x44566a.
extern "C" int game_hook_joy_label(void) {
    const char *label = w32::pad_input_label(static_cast<int32_t>(RD32(R.eax + 4)));
    if (!label) return 0;
    char name[64] = {};
    for (uint32_t i = 0; i < sizeof name - 1 && RD8(R.esp + 0x18 + i); i++) name[i] = static_cast<char>(RD8(R.esp + 0x18 + i));
    char text[64];
    snprintf(text, sizeof text, "%s %s", name, label);
    for (uint32_t i = 0; i <= strlen(text); i++) WR8(R.esp + 0x58 + i, static_cast<uint8_t>(text[i]));
    return 1;
}

// Race joystick decoder (f_00411b30, VA 0x411e63): right after the button/axis pass and before
// f_004118f6 copies [edi + 0x51bcf8] into [bike + 0x31f1] and records the replay frame.
// In JOYSTICK mode ([0x4dc11c] == 2), Moto Racer forces [0x51bcf8] = 0x8000 whenever Accelerate or
// Brake is bound to a button index >= 0. On Vita, Right Stick directions are virtual buttons 10..13
// (so they remain distinct from Left Stick in BINDINGS and work on all 7 actions); here we inject
// continuous analog deflection into [0x51bcf8] whenever Accelerate or Brake is bound to 10..13.
extern "C" void game_hook_joy_analog_y(void) {
#ifdef __vita__
    if (RD32(INPUT_DEVICE) != 2 || R.edi != 0) return;   // JOYSTICK analog mode, player 0 only
    constexpr int kDeadzone = 4000;
    auto rstick_strength = [&](int32_t bind) -> uint32_t {
        int v = 0;
        switch (bind) {
        case w32::kJoyButtonRStickUp:    v = -w32::pad_right_stick_axis(true); break;
        case w32::kJoyButtonRStickDown:  v =  w32::pad_right_stick_axis(true); break;
        case w32::kJoyButtonRStickLeft:  v = -w32::pad_right_stick_axis(false); break;
        case w32::kJoyButtonRStickRight: v =  w32::pad_right_stick_axis(false); break;
        default: return 0;
        }
        if (v <= kDeadzone) return 0;
        if (v > 32767) v = 32767;
        const uint32_t scaled = static_cast<uint32_t>((v - kDeadzone) * 32767 / (32767 - kDeadzone));
        return scaled ? scaled : 1u;
    };
    const int32_t accel_bind = static_cast<int32_t>(RD32(BINDINGS + 4));       // row 0: Accelerate
    const int32_t brake_bind = static_cast<int32_t>(RD32(BINDINGS + 8 + 4));   // row 1: Brake
    const uint32_t brake_s = rstick_strength(brake_bind);
    if (brake_s > 0 && RD32(0x5429b0) != 0) {
        // Brake overrides throttle (matching 0x411dee); [0x5429b0] gates braking on the start grid.
        WR32(0x51bcf8u, 0x8000u + std::min<uint32_t>(brake_s, 0x7FFFu));
        R.esi = (R.esi & ~1u) | 2u;
        return;
    }
    const uint32_t accel_s = rstick_strength(accel_bind);
    if (accel_s > 0 && (R.esi & 2u) == 0) {
        WR32(0x51bcf8u, 0x8000u - std::min<uint32_t>(accel_s, 0x7FFFu));
        R.esi |= 1u;
    }
#endif
}

void apply_first_run_defaults() {
    uint32_t dw = 1920, dh = 1080;
    if (SDL_DisplayID d = SDL_GetPrimaryDisplay())
        if (const SDL_DisplayMode *m = SDL_GetCurrentDisplayMode(d)) {
            float density = m->pixel_density > 0 ? m->pixel_density : 1.f;
            dw = static_cast<uint32_t>(m->w * density);
            dh = static_cast<uint32_t>(m->h * density);
        }
    bool w1610 = dw * 100 < dh * 169;
#ifdef __vita__
    (void)w1610;
    Mode pick = {960, 720};   // native 960x540 16:9 band on Vita (640x360 available in Options > SCREEN MODE)
#else
    Mode pick = wide_mode(1280, w1610);
    for (uint32_t w : {1920u, 2560u})
        if (w <= dw && band_height(wide_mode(w, w1610)) <= dh) pick = wide_mode(w, w1610);
#endif
    WR32(MODE_169, 1);
    remembered_169 = 1;
    if (!remembered[1].w) remembered[1] = pick;
    defaults_applied = true;
    save_state();
    log("first run: 16/9 MODE on, screen mode %ux%u (display %ux%u px)\n", remembered[1].w,
        band_height(remembered[1]), dw, dh);
}

uint32_t size_class(uint32_t area) { return area < 0x30000 ? 0 : area == 0x30000 ? 1 : 2; }

int find_mode(uint32_t area) {
    uint32_t n = RD32(MODE_COUNT);
    for (uint32_t i = 0; i < n && i < 50; i++)
        if (RD32(MODE_TABLE + MODE_STRIDE * i + 24) == area) return static_cast<int>(i);
    return -1;
}

Mode mode_at(int i) {
    uint32_t e = MODE_TABLE + MODE_STRIDE * static_cast<uint32_t>(i);
    return {RD32(e + 12), RD32(e + 16)};
}

void write_label(Mode m, bool wide) {
    char text[32];
    snprintf(text, sizeof text, "%u*%u", m.w, wide ? band_height(m) : m.h);
    for (size_t i = 0; i <= strlen(text); i++) WR8(MODE_LABEL + static_cast<uint32_t>(i), static_cast<uint8_t>(text[i]));
}

// Options > D3D: OFF (0x4dc070 = 1) is the game's software renderer. The original game offers
// modes above 640x480 only with Direct3D, and the software HUD cannot be scaled, so OFF shows the
// game's own modes.
List current_list() {
    if (RD32(D3D_OFF)) return LIST_ORIGINAL;
    return RD32(MODE_169) ? LIST_169 : LIST_43;
}

void write_table(List which) {
    const auto &list = which == LIST_169 ? modes169() : which == LIST_43 ? kModes43 : kModesOriginal;
    for (uint32_t i = 0; i < list.size(); i++) {
        uint32_t e = MODE_TABLE + MODE_STRIDE * i, area = list[i].w * list[i].h;
        WR32(e + 0, 0xF800);
        WR32(e + 4, 0x07E0);
        WR32(e + 8, 0x001F);
        WR32(e + 12, list[i].w);
        WR32(e + 16, list[i].h);
        WR32(e + 20, 16);
        WR32(e + 24, area);
        WR32(e + 28, size_class(area));
    }
    WR32(MODE_COUNT, static_cast<uint32_t>(list.size()));
    WR32(MODE_MIN, 0);
    WR32(MODE_MAX, static_cast<uint32_t>(list.size() - 1));
    table_list = which;
}

void select(Mode m, bool wide) {
    uint32_t area = m.w * m.h;
    int i = find_mode(area);
    if (i < 0) return;
    WR32(MODE_AREA, area);
    WR32(MODE_INDEX, static_cast<uint32_t>(i));
    WR32(OPTIONS_CLASS, size_class(area));
    write_label(m, wide);
    last_area = area;
}

// Mode to use for a list: the remembered one, else the current one if the list has it, else
// 1920x1080 for 16:9 or 640x480.
void select_for(List which) {
    bool wide = which == LIST_169;
    if (which == LIST_ORIGINAL) {
        int cur = find_mode(RD32(MODE_AREA));
        return select(cur >= 0 ? mode_at(cur) : Mode{640, 480}, false);
    }
    const Mode &r = remembered[wide ? 1 : 0];
    if (r.w && find_mode(r.w * r.h) >= 0) return select(r, wide);
    int cur = find_mode(RD32(MODE_AREA));
    if (cur >= 0 && !(wide && RD32(MODE_AREA) == AREA_640 && !r.w)) return select(mode_at(cur), wide);
    select(wide ? kDefault169 : Mode{640, 480}, wide);
}

}  // namespace

// Right after the game read "InputDevice" (0x4dc11c) and before it initialises the input device
// (0x47310b -> 0x4311c0, which falls back to the keyboard if no joystick answers, and the game saves
// that fallback in CONFIG.BPT at exit, so one slow start used to stick):
// - wait for the controller: SDL finds some only while events are pumped (Steam Input's virtual pad
//   on the Steam Deck; PlayStation / Switch pads through SDL's HIDAPI drivers on Linux, issue #5:
//   the pad worked only on the first start, after the installer screen had pumped events for
//   minutes). Up to 3 s when a pad is expected (CONTROLLER = JOYSTICK / JOYPAD, or one answered at
//   an earlier start), 5 s on a Steam Deck, else a 300 ms look;
// - a controller answered (ControllerPreset=1) and CONTROLLER is KEYBOARD (never chosen, or the game's
//   fallback): CONTROLLER = JOYSTICK, the only analog mode; a player's JOYPAD choice stays. The
//   binding preset follows in frame_tick. The keyboard keeps working in JOYSTICK mode (the game reads
//   both), so keyboard and controller can be used together.
extern "C" void game_hook_input_loaded(void) {
    load_state();
    // Apply persisted Wave Output (16/8-bit, rate Hz, stereo/mono) before DirectSoundCreate
    // (0x408720). On PS Vita, default to 16-bit / 22 kHz / Stereo when no preference is saved yet.
    if (remembered_wave_bits && remembered_wave_rate && remembered_wave_stereo >= 0) {
        WR32(WAVE_16BITS, remembered_wave_bits == 16 ? 1u : 0u);
        WR32(WAVE_RATE, remembered_wave_rate);
        WR32(WAVE_STEREO, remembered_wave_stereo ? 1u : 0u);
        log("wave output: restored %u-bit / %u Hz / %s\n", remembered_wave_bits, remembered_wave_rate,
            remembered_wave_stereo ? "Stereo" : "Mono");
    }
#ifdef __vita__
    else {
        WR32(WAVE_16BITS, 1u);
        WR32(WAVE_RATE, 22050u);
        WR32(WAVE_STEREO, 1u);
        remembered_wave_bits = 16;
        remembered_wave_rate = 22050;
        remembered_wave_stereo = 1;
        save_state();
        log("wave output: Vita default 16-bit / 22050 Hz / Stereo\n");
    }
#endif
    const bool deck = plat::host().info.is_steam_deck();
    const uint32_t device = RD32(INPUT_DEVICE);
    const bool expected = device == 2 || device == 4 || pad_seen;
    const uint64_t t0 = SDL_GetTicks();
    const bool found = w32::wait_for_gamepad(deck ? 5000 : expected ? 3000 : 300);
    log("gamepad: %s after %llu ms (CONTROLLER %u)\n", found ? "ready" : "none",
        static_cast<unsigned long long>(SDL_GetTicks() - t0), device);
    if (found && !pad_seen) {
        pad_seen = true;
        save_state();
    }
#ifdef __vita__
    if (remembered_input_device == 2 || remembered_input_device == 4) {
        if (RD32(INPUT_DEVICE) != static_cast<uint32_t>(remembered_input_device)) {
            WR32(INPUT_DEVICE, static_cast<uint32_t>(remembered_input_device));
            log("Vita: restored CONTROLLER = %s from recomp_state.txt\n",
                remembered_input_device == 4 ? "JOYPAD" : "JOYSTICK");
        }
    } else if (device != 2 && device != 4) {
        WR32(INPUT_DEVICE, 4u);
        remembered_input_device = 4;
        save_state();
        log("Vita: CONTROLLER defaulted to JOYPAD\n");
    }
    last_input_device = RD32(INPUT_DEVICE);
#else
    if (settings::get().controller_preset && (found || deck) && device != 2 && device != 4) {
        WR32(INPUT_DEVICE, 2);
        preset_forced = !pad_layout && !plat::host().info.pad_only();   // the documented layout, once (not the PSP)
        log("%s: CONTROLLER set to JOYSTICK (analog)\n", deck ? "Steam Deck" : "controller found");
    }
    // Pad-only hosts (PSP) at every start: with CONTROLLER = KEYBOARD (1, e.g. a config copied
    // from a PC or changed in Options) the game ignores the pad and the menu mapping turns Circle
    // into Escape, which pauses races. Keep both JOYSTICK (2, analog) and JOYPAD (4, digital).
    if (plat::host().info.pad_only() && RD32(INPUT_DEVICE) != 2 && RD32(INPUT_DEVICE) != 4) {
        WR32(INPUT_DEVICE, 2);
        log("pad-only host: CONTROLLER set to JOYSTICK\n");
    }
#endif
}

extern "C" void game_hook_screen_mode_loaded(void) {
    // The 16/9 option is read after this point, so the mode is (re)selected on the next frame.
    options_loaded = true;
    if (active()) reselect = true;
}

// Before sprintf(label, "%d*%d", w, h) on the Options page: in 16/9 mode show the band.
extern "C" void game_hook_mode_label(void) {
    if (!active() || !RD32(MODE_169) || RD32(D3D_OFF)) return;
    WR32(R.esp + 12, band_height({RD32(R.esp + 8), RD32(R.esp + 12)}));
}

// Viewport setup in 16/9 mode, eax = band height just rounded from (W/16*9) * 4/3 * H/W; ebp = W,
// edi = H of the display mode. A 16:10 entry gets a W*10/16 band; everything after (viewport,
// centre, bar offset 0x6d1040) derives from it.
extern "C" void game_hook_band(void) {
    if (!active()) return;
    Mode m{R.ebp, R.edi};
    if (is_1610(m)) R.eax = band_height(m);
}

// Speedometer: F7 in a race (key handler 0x431250, case at 0x432107) cycles "CounterType" 1 -> 2 ->
// hidden ("ShowCounter" = 0) -> 1. Both are options, saved to CONFIG.BPT on exit, so a hidden
// speedometer stays hidden in every later race. A gamepad has no F7: Back (View on Xbox / Steam Deck,
// Select on Vita/PSP) sends it during races unless the player bound Back to a game action (input 6).
//
// Original 1997 bug fix: crossing the finish line (f_00412960) saves ShowCounter to [0x4dbe38], sets
// [0x504ea0] = 1 (post-race victory cruise), and temporarily sets ShowCounter = 0. If the player
// leaves back to menus before the podium finishes, [0x4f0dc8] stays 0: quitting saves ShowCounter = 0
// into CONFIG.BPT (0x42dd86), and starting a new race clears [0x504ea0] = 0 in f_00410120 (0x410258)
// without restoring ShowCounter. Restore ShowCounter as soon as we enter menus or start a new race.
constexpr uint32_t SHOW_COUNTER = 0x4f0dc8, COUNTER_TYPE = 0x4f0dcc;
constexpr uint32_t FINISH_CRUISE = 0x504ea0, SAVED_SHOW_COUNTER = 0x4dbe38;
constexpr int32_t kJoyBack = 6;
uint64_t race_hud_ms = 0;
bool finish_hid_counter = false;
uint32_t finish_saved_counter = 1;

void restore_counter_after_finish(const char *where) {
    if (!finish_hid_counter) return;
    const uint32_t saved = RD32(FINISH_CRUISE) ? RD32(SAVED_SHOW_COUNTER) : finish_saved_counter;
    const uint32_t prev = RD32(SHOW_COUNTER);
    WR32(SHOW_COUNTER, saved);
    // Never clear FINISH_CRUISE (0x504ea0) here: f_00412960 checks it to avoid re-multiplying
    // player bike speed [0x5844d5] by 0.8 on every finish-cruise frame, and f_00411010 checks it
    // at Replay start to restore player physics [0x584429] and full bike speed [0x5844d5].
    finish_hid_counter = false;
    if (saved != prev) {
        log("speedometer: restored after race finish (%s, show=%u, style=%u)\n", where, saved, RD32(COUNTER_TYPE));
    }
}

extern "C" void game_hook_counter(void) {
    race_hud_ms = SDL_GetTicks();
    if (RD32(FINISH_CRUISE)) {
        if (!finish_hid_counter) {
            finish_hid_counter = true;
            finish_saved_counter = RD32(SAVED_SHOW_COUNTER);
        }
        return;
    }
    finish_hid_counter = false;
    static uint32_t logged = ~0u;
    uint32_t state = RD32(SHOW_COUNTER) ? RD32(COUNTER_TYPE) : 0;
    if (state == logged) return;
    logged = state;
    if (state) log("speedometer: style %u (F7 / gamepad Back cycles it)\n", state);
    else log("speedometer: hidden (F7 / gamepad Back shows it)\n");
}

// Player bike lean (0x469c60, path at 0x46ac1b; replays take another path): [esp+0x10] = the divisor
// of the lean (smoothed frame time 0x4dc150, at least 20 ms with keyboard steering). Made frame-rate
// independent in frame_rate.cpp (lean_divisor, with the grip fix it depends on).
namespace game { float lean_divisor(float div, bool analog); }   // frame_rate.cpp (also the native 0x469c60)

extern "C" void game_hook_lean(void) {
    uint32_t bits = RD32(R.esp + 0x10);
    float div;
    memcpy(&div, &bits, 4);
    div = game::lean_divisor(div, RD32(R.esi + 0x2e29) != 0);
    memcpy(&bits, &div, 4);
    WR32(R.esp + 0x10, bits);
}

// AI bike speed (0x467930, bikes with +8 = 0, i.e. not driven by the player's physics): the speed
// +0x118 follows the bike's measured motion through
//     accel = clamp(((measured - speed) / dt * 100 + accel) * 0.5, -50, 40)     (+0x120)
//     speed += trunc(accel * dt * 0.01)                                         (_ftol truncates)
// with dt = the frame time in hundredths of a second (0x581014). At 30 fps (dt 3.3, the game's
// default cap) a step is 1; above 40 fps (GOG passes -FrameRateMax60, dt 1.6) every step truncates
// to 0: the opponents' speed stays at its start value, their gearbox in 1st and their rpm constant,
// so their engine sound (driven by rpm, docs/notes/19-engine-sounds.md) only hums. The step is recomputed
// with the fraction carried per bike, which makes it frame-rate independent. The carry restarts when
// a bike was not updated for half a second (a new race, a replay, a pause), so a replay starts from
// the same state. (Restarting it whenever the speed was at its start value 2 kept the opponents
// stuck for seconds at 60 fps: one frame's step is at most 0.64, so it never added up there.)
constexpr uint32_t BIKES = 0x584421, BIKE_STRIDE = 0x3209, BIKE_DT = 0x581014;
// Race setup, after the opponent count (0x542874) was chosen: MOTORACER_OPPONENTS=<0..23> (dev,
// PSP profiling) overrides it. -NbComp<n> only applies to another start path (0x40b924).
void ai_lod_race_setup();
namespace game { void fixed_step_race_start(bool replay); }

namespace {
float ai_speed_carry[32] = {};
uint64_t ai_speed_seen[32] = {};
void ai_speed_reset() {
    for (uint32_t i = 0; i < 32; i++) ai_speed_carry[i] = 0.f, ai_speed_seen[i] = 0;
}
}  // namespace

extern "C" void game_hook_opponents(void) {
    ai_lod_race_setup();   // a new race: the AI level of detail starts over
    static const char *env = getenv("MOTORACER_OPPONENTS");
    if (env) WR32(0x542874, static_cast<uint32_t>(std::clamp(atoi(env), 0, 23)));
}

// GAME_HOOK at 0x411309 (right before 0x4577c0 live-race record reset / 0x4577e0 replay playback
// reset): deterministically resets all runtime simulation hook state so replays match live races.
extern "C" void game_hook_race_start(void) {
    restore_counter_after_finish("race start");
    ai_lod_race_setup();
    ai_speed_reset();
    game::fixed_step_race_start(RD32(0x4e9834) == 1);
}

extern "C" void game_hook_ai_speed(void) {
    uint32_t bike = R.esi;
    if (bike < BIKES || (bike - BIKES) % BIKE_STRIDE) return;
    uint32_t i = (bike - BIKES) / BIKE_STRIDE;
    if (i >= 32) return;
    int32_t old = static_cast<int32_t>(R.edi);
    uint64_t now = SDL_GetTicks();
    if (now - ai_speed_seen[i] > 500) ai_speed_carry[i] = 0;
    ai_speed_seen[i] = now;
    uint32_t a = RD32(bike + 0x120), d = RD32(BIKE_DT);
    float accel, dt;
    memcpy(&accel, &a, 4);
    memcpy(&dt, &d, 4);
    float step = accel * dt * 0.01f + ai_speed_carry[i];
    int32_t whole = static_cast<int32_t>(step);   // truncates, like the game
    ai_speed_carry[i] = step - static_cast<float>(whole);
    R.eax = static_cast<uint32_t>(old + whole);
}

// Show "LOADING..." and the animated progress wheel over pagdem.lez during attract-mode demo
// loads on PS Vita so the ~15 s WEST_WAY track load never looks frozen on the developer logo.
extern "C" int game_hook_demo_loading_ui(void) {
#ifdef __vita__
    return 1;
#else
    return 0;
#endif
}

namespace game {

bool first_run() {
    load_state();
    return !defaults_applied;
}

uint32_t mixer_startup_volume(uint32_t id, uint32_t cfg_val) {
    load_state();
    if (id >= 1 && id <= 3 && remembered_vol[id] >= 0) {
        const uint32_t v = static_cast<uint32_t>(remembered_vol[id]);
        if (v != cfg_val) log("mixer: restored saved control %u volume 0x%x (CONFIG.BPT had 0x%x)\n", id, v, cfg_val);
        return v;
    }
    if (id == 1 && cfg_val == 0) {
        log("mixer: untouched GOG MASTER VOLUME of 0 ignored (set to full)\n");
        return 0xFFFFu;
    }
    return cfg_val;
}

void mixer_note_volume(uint32_t id, uint32_t val) {
    if (id < 1 || id > 3) return;
    load_state();
    const int iv = static_cast<int>(val & 0xFFFFu);
    if (remembered_vol[id] == iv) return;
    remembered_vol[id] = iv;
    vol_dirty = true;
    vol_dirty_ms = SDL_GetTicks();
}

bool demo_active() {
    return menu_page() < 0 && RD32(DEMO_ACTIVE) != 0 && RD32(PAUSE_DIALOG) == 0;
}

bool pause_dialog_active() {
    return menu_page() < 0 && RD32(PAUSE_DIALOG) != 0;
}

void demo_suppress_confirm_edge() {
    // 0x411a10 polls joyGetPosEx while PAUSE_DIALOG is open (when INPUT_DEVICE is JOYPAD/JOYSTICK)
    // and posts WM_KEYDOWN(VK_RETURN) on any 0->1 edge of JOY_BUTTON1 (Cross). Seed bit 0 when
    // Cross opens the Demo Pause Dialog so holding Cross does not immediately click Button 1 (NEXT DEMO).
    WR32(PAUSE_JOY_BTNS, RD32(PAUSE_JOY_BTNS) | 1u);
}

// Record page: page 9 (TOP 5, per frame 0x44d540) takes up to 3 initials from WM_CHAR in solo races
// (0x4dbffc) for the rows marked in 0x5401c4 (race time) or 0x540cb8 (best lap); count at 0x540070.
// f_0044d540 stays in initials mode even at count == 3 (allowing Backspace) until Enter (0x0D) saves
// and clears both [0x5401c4] and [0x540cb8]. The page manager [0x4dc0c4] keeps the current page at +0x3c.
bool initials_entry_active() {
    uint32_t pages = RD32(0x4dc0c4);
    return pages && RD32(pages) && RD32(pages + 0x3c) == 9 && RD32(0x4dbffc) &&
           (RD32(0x5401c4) || RD32(0x540cb8));
}

void ensure_initials_ready() {
    if (uint32_t m = RD32(0x4dc0c4); m && RD32(m) && RD32(m + 0x3c) == 9) {
        if (RD32(m + 4) != 0) WR32(m + 4, 0);   // f_0044d540 ignores WM_CHAR while [menu + 4] != 0
    }
}

int initials_count() { return static_cast<int>(RD32(0x540070)); }

int menu_page() {
    uint32_t pages = RD32(0x4dc0c4);
    // [pages + 0x0] is 1 while menus are active and 0 during races (0x431480, 0x40b6d7).
    return (pages && RD32(pages)) ? static_cast<int>(RD32(pages + 0x3c)) : -1;
}

bool finish_celebration_active() {
    return menu_page() < 0 && (RD32(FINISH_CRUISE) != 0 || RD32(0x4f15f4) != 0);
}

// Bike Select (page 10, f_0044ed30): buttons 4 (AU, [0x4dc0a0] = 1) and 5 (MT, [0x4dc0a0] = 0) are
// registered with hotkey = -1 and nav = 0xffffffff (mouse-only). Triggering the opposite button via
// [menu + 0x18] runs f_0044ed30's native handler (swapping the AU/MT sprites, updating [0x4dc0a0],
// and keeping cursor focus on Start = item 2).
bool bike_select_toggle_gearbox() {
    if (menu_page() != 10) return false;
    uint32_t m = RD32(0x4dc0c4);
    if (!m || RD32(m + 0xd48) != 0 || RD32(0x53f554) != 0) return true;
    const bool was_auto = RD32(0x4dc0a0) != 0;
    const uint32_t btn = was_auto ? 5u : 4u;
    WR32(m + 4, 0);
    WR32(0x504e84, 0);
    WR32(0x504e7c, 0);
    WR32(m + 0x18, btn);
    log("bike select: gearbox -> %s\n", was_auto ? "MT" : "AU");
    return true;
}

// Track Select in Practice mode (page 6, f_00448110, [0x4dc094] == 0):
// - Buttons 5 (laps -, hotkey VK_SUBTRACT) and 6 (laps +, hotkey VK_ADD) adjust [0x4dc074] in 1..8.
// - Button 7 (Time Attack, hotkey = -1 / mouse-only) toggles [0x4dc148] ^= 1 whenever the current
//   lap count [0x4dc074] <= the selected track's default laps ([track + 0x12c]).
bool practice_adjust_laps(int delta) {
    if (menu_page() != 6 || RD32(0x4dc094) != 0 || delta == 0) return false;
    uint32_t m = RD32(0x4dc0c4);
    if (!m || RD32(m + 0xd48) != 0) return true;
    const uint32_t cur = RD32(0x4dc074);
    if ((delta < 0 && cur <= 1) || (delta > 0 && cur >= 8)) return true;
    WR32(m + 4, 0);
    WR32(0x504e84, 0);
    WR32(0x504e7c, 0);
    WR32(m + 0x18, delta < 0 ? 5u : 6u);
    log("practice: laps %u -> %u\n", cur, delta < 0 ? cur - 1 : cur + 1);
    return true;
}

bool practice_toggle_time_attack() {
    if (menu_page() != 6 || RD32(0x4dc094) != 0) return false;
    uint32_t m = RD32(0x4dc0c4);
    if (!m || RD32(m + 0xd48) != 0) return true;
    const uint32_t tracks = RD32(0x4dc088);
    const uint32_t idx = RD32(0x4dc08c);
    const int32_t cur_laps = static_cast<int32_t>(RD32(0x4dc074));
    const int32_t default_laps = tracks ? static_cast<int32_t>(RD32(tracks + idx * 0x130u + 0x12cu)) : 0;
    if (!tracks || default_laps < cur_laps) return true;   // Time Attack button 7 is hidden above default laps
    const bool was_on = RD32(0x4dc148) != 0;
    WR32(m + 4, 0);
    WR32(0x504e84, 0);
    WR32(0x504e7c, 0);
    WR32(m + 0x18, 7u);
    log("practice: time attack -> %s\n", was_on ? "off" : "on");
    return true;
}

// TOP 5 / Best Times (page 9, f_0044cfd0): in Single Race / Time Attack ([0x4dc094] != 2), Continue
// (button 0) has no hotkey, so Circle would do nothing. Trigger button 0 directly to return to Track Select.
bool top5_back() {
    if (menu_page() != 9 || initials_entry_active() || RD32(0x4dc094) == 2) return false;
    uint32_t m = RD32(0x4dc0c4);
    if (!m || RD32(m + 0xd48) != 0) return true;
    WR32(m + 4, 0);
    WR32(m + 0x10, 0);
    WR32(0x504e84, 0);
    WR32(0x504e7c, 0);
    WR32(m + 0x18, 0);
    return true;
}

// The live flag: 0 while the 640x480 menus run (0x409f97). The Widescreen crop looks at it so
// that black-barred 4:3 pictures (the DSI intro logo, GitHub issue #3) are not cropped.
bool mode_169_live() { return RD32(0x4dc0d4) != 0; }

int preferred_frame_width() {
    load_state();
    return static_cast<int>(std::max(remembered[0].w, remembered[1].w));
}

bool race_active() {
    return menu_page() < 0 && SDL_GetTicks() - race_hud_ms <= 300;
}

bool speedometer_button() {
    if (!race_active()) return false;
    for (uint32_t i = 0; i < 7; i++)
        if (static_cast<int32_t>(RD32(BINDINGS + 8 * i + 4)) == kJoyBack) return false;
    return true;
}

uint32_t race_select_vk() {
    if (!speedometer_button()) return 0;
    if (settings::get().select_button == settings::SelectButton::Speedometer) return 0x76;   // VK_F7
    // Camera mode (default on PS Vita): cycle all 4 external/chase views (F5) + first-person
    // cockpit (F6) in live races, or the 4 external views (F5) during replays.
    constexpr uint32_t REPLAY_FLAG = 0x4e9834;
    constexpr uint32_t COCKPIT_FLAG = 0x4dc00c;
    constexpr uint32_t ACTIVE_CAM = 0x4dc0f8;
    constexpr uint32_t CAM_MODE_BASE = 0x5163e0, CAM_STRIDE = 0x238;
    if (RD32(REPLAY_FLAG) == 1) return 0x74;   // VK_F5 (F6 is ignored in replays)
    if (RD32(COCKPIT_FLAG) != 0) {
        WR32(COCKPIT_FLAG, 0);
        return 0x74;   // exit cockpit and advance F5 (3 -> 0) in one press
    }
    const uint32_t mode = RD32(CAM_MODE_BASE + RD32(ACTIVE_CAM) * CAM_STRIDE) & 3u;
    return mode == 3 ? 0x75u : 0x74u;   // mode 3 -> VK_F6 (cockpit), else VK_F5 (next chase view)
}

uint32_t speedometer_style() {
    restore_counter_after_finish("menu");
    if (!RD32(SHOW_COUNTER)) return 0;
    const uint32_t t = RD32(COUNTER_TYPE);
    return (t == 1 || t == 2) ? t : 1;
}

void set_speedometer_style(uint32_t style) {
    finish_hid_counter = false;
    if (style == 1 || style == 2) {
        WR32(SHOW_COUNTER, 1);
        WR32(COUNTER_TYPE, style);
        if (RD32(FINISH_CRUISE)) WR32(SAVED_SHOW_COUNTER, 1);
    } else {
        WR32(SHOW_COUNTER, 0);
        WR32(COUNTER_TYPE, 0);
        if (RD32(FINISH_CRUISE)) WR32(SAVED_SHOW_COUNTER, 0);
    }
}

// Controller config screen (page 12 / 0x0c, f_00444f30): Moto Racer's 7 control rows have
// nav = 0xffffffff (mouse-only) and [0x53f790] never advances after a joystick binding, so
// gamepad-only devices get stuck on row 0 (Accelerate). Track page 12 in JOYPAD (1) / JOYSTICK (2)
// mode, wait for release between presses, auto-advance [0x53f790] + [menu + 0x10] (switching
// [menu + 4] = 0 out of mouse mode so cursor & Accept highlight cleanly), and land on Accept
// (item 0, row 7) once all 7 controls are filled.
constexpr int kConfigPage = 12;
constexpr uint32_t CONFIG_MODE = 0x4e90d0;   // 0 = keyboard, 1 = joypad, 2 = joystick
constexpr uint32_t CONFIG_ROW = 0x53f790;    // 0..6 active row; 7 = all filled (Accept)
constexpr uint32_t MENU_OBJ = 0x4dc0c4;
constexpr uint32_t MENU_MOUSE_MODE = 0x4;    // 1 = mouse mode (set by f_00409eb0), 0 = cursor mode
constexpr uint32_t MENU_CURSOR = 0x10;       // 0 = Accept, 1..7 = rows 0..6

struct ConfigBind {
    bool active = false;
    bool wait_release = false;
    int pending_row = -1;
} cfg;

bool on_joy_config_page() {
    uint32_t pages = RD32(MENU_OBJ);
    return pages && RD32(pages) && RD32(pages + 0x3c) == static_cast<uint32_t>(kConfigPage) && RD32(CONFIG_MODE) != 0;
}

void cfg_set_row(uint32_t row) {
    WR32(CONFIG_ROW, row);
    if (uint32_t m = RD32(MENU_OBJ)) {
        WR32(m + MENU_MOUSE_MODE, 0);
        WR32(m + MENU_CURSOR, row < 7 ? row + 1 : 0);
    }
}

void save_joy_bindings_if_changed() {
    int32_t cur[7];
    bool diff = !has_remembered_joy;
    for (uint32_t i = 0; i < 7; i++) {
        cur[i] = static_cast<int32_t>(RD32(BINDINGS + 8 * i + 4));
        if (cur[i] != remembered_joy[i]) diff = true;
    }
    if (!diff) return;
    for (int i = 0; i < 7; i++) remembered_joy[i] = cur[i];
    has_remembered_joy = true;
    save_state();
}

void cfg_ensure_entered() {
    if (!on_joy_config_page()) {
        if (cfg.active) save_joy_bindings_if_changed();
        cfg.active = false;
        cfg.wait_release = false;
        cfg.pending_row = -1;
        return;
    }
    if (!cfg.active) {
        cfg.active = true;
        cfg.wait_release = true;   // ignore Cross still held from opening Options > config
        cfg.pending_row = -1;
        cfg_set_row(0);
        log("controller config: started on row 0 (auto-advance enabled)\n");
    }
}

void cfg_frame_tick() {
    cfg_ensure_entered();
    if (!cfg.active) return;
    save_joy_bindings_if_changed();
    if (cfg.pending_row < 0) return;
    const uint32_t next = static_cast<uint32_t>(cfg.pending_row);
    cfg.pending_row = -1;
    cfg_set_row(next);
}

int32_t decode_joy_input(uint32_t ax, uint32_t ay, uint32_t buttons) {
    // Matches f_00418c60 + dec eax at 0x4450c2 / 0x44510c
#ifdef __vita__
    constexpr int kNumButtons = 14;   // 0..7 buttons, 8..9 unused, 10..13 Right Stick (Up/Down/Left/Right)
#else
    constexpr int kNumButtons = 10;
#endif
    for (int i = 0; i < kNumButtons; i++)
        if (buttons & (1u << i)) return i;
    if (ax < 0x2000u) return -2;
    if (ax > 0xdfffu) return -3;
    if (ay < 0x2000u) return -4;
    if (ay > 0xdfffu) return -5;
    return -1;
}

bool config_input_accepted(uint32_t mode, uint32_t row, int32_t inp) {
    if (inp == -1) return false;
    if (mode == 1) return true;   // JOYPAD mode (0x44508c): any button or axis
    switch (row) {                // JOYSTICK mode (0x445136..0x445253)
    case 0: case 1: return inp >= 0 || inp <= -4;   // Accelerate / Brake: buttons or Y axis
    case 2: case 3: return inp > -4;                // Turn Left / Right: buttons or X axis
    case 4: case 5: return inp >= 0;                // Higher / Lower Gear: buttons only
    case 6:         return true;                    // Turbo / Stunts: anything
    default:        return false;
    }
}

void joy_config_filter(uint32_t &ax, uint32_t &ay, uint32_t &buttons, uint32_t &count, uint32_t &pov) {
    if (!on_joy_config_page()) {
        if (cfg.active) cfg_ensure_entered();
        return;
    }
    cfg_ensure_entered();
    // Never bind Start (bit 7): Start always exits/saves via Accept (VK_ESCAPE).
    if (buttons & (1u << 7)) {
        buttons &= ~(1u << 7);
        if (count > 0) count--;
    }
    const int32_t inp = decode_joy_input(ax, ay, buttons);
    auto neutralize = [&] {
        ax = 0x7FFFu;
        ay = 0x7FFFu;
        buttons = 0;
        count = 0;
        pov = 0xFFFFu;
    };
    if (cfg.wait_release) {
        if (inp == -1) cfg.wait_release = false;
        neutralize();
        return;
    }
    const uint32_t row = RD32(CONFIG_ROW);
    const uint32_t mode = RD32(CONFIG_MODE);
    if (row >= 7 || cfg.pending_row >= 0) {
        neutralize();
        return;
    }
    if (config_input_accepted(mode, row, inp)) {
        cfg.wait_release = true;
        cfg.pending_row = static_cast<int>(row + 1);
#ifdef __vita__
        if (inp >= w32::kJoyButtonRStickUp && inp <= w32::kJoyButtonRStickRight) {
            const int dir = inp - w32::kJoyButtonRStickUp;
            static const char *const kRStickIniKeys[4] = {
                "RightStickUp", "RightStickDown", "RightStickLeft", "RightStickRight"};
            if (settings::get().right_stick[dir] != settings::RightStickAction::Off) {
                settings::edit().right_stick[dir] = settings::RightStickAction::Off;
                settings::save(kRStickIniKeys[dir], "off");
                log("controller config: cleared %s (mapped to driving row %u)\n", kRStickIniKeys[dir], row);
            }
        }
#endif
        log("controller config: row %u <- input %d (advancing to %s)\n", row, inp,
            row + 1 < 7 ? "next row" : "Accept");
        return;   // let f_00444f30 bind this single input natively
    }
    neutralize();
}

bool joy_config_active() { return on_joy_config_page(); }

bool rstick_dir_mapped(int dir) {
#ifdef __vita__
    if (dir < 0 || dir >= 4) return false;
    const int32_t want = w32::kJoyButtonRStickUp + dir;
    for (uint32_t i = 0; i < 7; i++) {
        if (static_cast<int32_t>(RD32(BINDINGS + 8 * i + 4)) == want) return true;
    }
#else
    (void)dir;
#endif
    return false;
}

void sync_right_stick_conflicts() {
#ifdef __vita__
    static const char *const kRStickIniKeys[4] = {
        "RightStickUp", "RightStickDown", "RightStickLeft", "RightStickRight"};
    for (int dir = 0; dir < 4; dir++) {
        if (rstick_dir_mapped(dir) && settings::get().right_stick[dir] != settings::RightStickAction::Off) {
            settings::edit().right_stick[dir] = settings::RightStickAction::Off;
            settings::save(kRStickIniKeys[dir], "off");
            log("controller: cleared %s (mapped in Controller Config)\n", kRStickIniKeys[dir]);
        }
    }
#endif
}

bool joy_config_accept_ready() {
    return cfg.active && on_joy_config_page() && !cfg.wait_release && RD32(CONFIG_ROW) >= 7;
}

void joy_config_restart() {
    if (!on_joy_config_page()) return;
    cfg.active = true;
    cfg.wait_release = true;
    cfg.pending_row = -1;
    cfg_set_row(0);
    log("controller config: restarted at row 0\n");
}

// The title screen's line above the logo, drawn by the game's font from this .data string (0x446f85):
// "RECOMPILED" instead of "FULL D3D VERSION" (17 bytes there; only when the original is in place).
void patch_image() {
    constexpr uint32_t TITLE_LINE = 0x4e94e0;
    static const char from[] = "FULL D3D VERSION", to[] = "RECOMPILED";
    static_assert(sizeof to <= sizeof from, "fits in the original string");
    if (memcmp(M + TITLE_LINE, from, sizeof from) != 0) return;
    memset(M + TITLE_LINE, 0, sizeof from);
    memcpy(M + TITLE_LINE, to, sizeof to);
}

#ifdef RECOMP_PGO_GEN
extern "C" void __gcov_dump(void);
#endif

// TOP 5 / Best Times (page 9): f_00409eb0 enters in mouse mode ([menu + 4] = 1) with no button
// focused ([menu + 0x10] = -1). f_0044d540 ignores WM_CHAR initials while [menu + 4] != 0, and
// Continue (button 0) has hotkey = -1 so Cross is ignored while cursor == -1. Auto-activate keyboard
// mode on entry (and focus Continue whenever initials aren't active) so gamepad controls work at once.
void top5_frame_tick() {
    if (menu_page() != 9) return;
    uint32_t m = RD32(MENU_OBJ);
    if (!m) return;
    if (initials_entry_active()) {
        if (RD32(m + MENU_MOUSE_MODE) != 0) WR32(m + MENU_MOUSE_MODE, 0);
    } else if (RD32(m + MENU_CURSOR) == 0xFFFFFFFFu) {
        WR32(m + MENU_MOUSE_MODE, 0);
        WR32(m + MENU_CURSOR, 0);
    }
}

void frame_tick() {
    if (menu_page() >= 0) {
        restore_counter_after_finish("menu");
        if (!settings::get().attract_demo && RD32(DEMO_ENABLED) != 0) WR32(DEMO_ENABLED, 0);
#ifdef __vita__
        if (menu_page() == 11 && RD32(CONFIG_MODE) == 0) WR32(CONFIG_MODE, 1u);   // never show KEYBOARD on Vita
#endif
    }
    cfg_frame_tick();
    top5_frame_tick();
    if (vol_dirty && SDL_GetTicks() - vol_dirty_ms >= 250) save_state();
#ifdef __vita__
    if (options_loaded) {
        const uint32_t cur_dev = RD32(INPUT_DEVICE);
        if ((cur_dev == 2 || cur_dev == 4) && cur_dev != last_input_device) {
            last_input_device = cur_dev;
            remembered_input_device = static_cast<int>(cur_dev);
            save_state();
            log("Vita: saved CONTROLLER = %s\n", cur_dev == 4 ? "JOYPAD" : "JOYSTICK");
        }
    }
#endif
    // Track live Wave Output (bits / rate / stereo) changes made on the Options page.
    if (options_loaded) {
        const uint32_t snd = RD32(SOUND_MGR);
        if (snd && RD32(snd + 4)) {
            const uint32_t ds = RD32(snd);
            if (ds) {
                const uint32_t bits = RD32(WAVE_16BITS) ? 16u : 8u;
                const uint32_t rate = RD32(ds + 0x24);
                const uint32_t stereo = RD32(ds + 0x2c) ? 1u : 0u;
                if (rate >= 8000 && rate <= 96000 &&
                    (!wave_synced || bits != last_wave_bits || rate != last_wave_rate || stereo != last_wave_stereo)) {
                    const bool changed = wave_synced;
                    wave_synced = true;
                    last_wave_bits = bits;
                    last_wave_rate = rate;
                    last_wave_stereo = stereo;
                    if (changed) {
                        remembered_wave_bits = bits;
                        remembered_wave_rate = rate;
                        remembered_wave_stereo = static_cast<int>(stereo);
                        save_state();
                        log("wave output: saved %u-bit / %u Hz / %s\n", bits, rate, stereo ? "Stereo" : "Mono");
                    }
                }
            }
        }
    }
    // The transformed-vertex pool has no limit check in the game (RECOMP_VERTEX_POOL, GitHub issue #14):
    // say so once if a frame comes near the end of the recomp's larger pool.
    {
        static uint32_t peak = 0;
        const uint32_t used = RD32(0x68b014);
        if (used > peak && used > RECOMP_VERTEX_POOL_SIZE / 4 * 3 && peak <= RECOMP_VERTEX_POOL_SIZE / 4 * 3)
            log("vertex pool: %u of %u vertices used in one frame\n", used, RECOMP_VERTEX_POOL_SIZE);
        peak = std::max(peak, used);
    }
#ifdef RECOMP_PGO_GEN
    // profile-guided build, training run (CMake MOTORACER_PGO=gen): write the execution counts once
    // MOTORACER_GCOV_DUMP_MS have passed (GCOV_PREFIX / GCOV_PREFIX_STRIP place the .gcda files)
    {
        static const uint64_t at = getenv("MOTORACER_GCOV_DUMP_MS") ? strtoull(getenv("MOTORACER_GCOV_DUMP_MS"), nullptr, 10) : 0;
        static bool dumped = false;
        if (at && !dumped && SDL_GetTicks() >= at) {
            dumped = true;
            log("pgo: writing the execution counts\n");
            __gcov_dump();
            log("pgo: done\n");
        }
    }
#endif
    static const bool mem_stats = getenv("MOTORACER_MEM_STATS") != nullptr;
    if (mem_stats) {
        static uint64_t last = 0;
        if (SDL_GetTicks() - last >= 5000) { last = SDL_GetTicks(); memory_stats_log(); }
    }
#ifdef RECOMP_COUNT_INSNS
    // MOTORACER_ICOUNT=1: executed x86 instructions per frame, averaged over 2 s
    static const bool icount_log = getenv("MOTORACER_ICOUNT") != nullptr;
    if (icount_log) {
        static uint64_t last_count = 0, last_ms = 0, frames = 0;
        uint64_t now = SDL_GetTicks();
        if (!last_ms) last_ms = now;
        if (++frames, now - last_ms >= 2000) {
            log("icount: %.2f M x86 instructions/frame (%llu frames, %u opponents)\n",
                (recomp_icount - last_count) / 1e6 / frames, (unsigned long long)frames, RD32(0x542874));
            last_count = recomp_icount;
            last_ms = now;
            frames = 0;
        }
    }
    // MOTORACER_ICOUNT_DUMP=<dir>: every 5 s (MOTORACER_ICOUNT_DUMP_MS), <dir>/ic_<ms>.txt with the
    // cumulative per-function counts ("frames <n>" then "<entry va> <count>"); scripts/dev/icprof.py ranks
    // the difference of two. (Also at every file open with MOTORACER_IO_STATS: icount_dump.)
    if (getenv("MOTORACER_ICOUNT_DUMP")) {
        static uint64_t last_dump = 0;
        static const uint64_t every = getenv("MOTORACER_ICOUNT_DUMP_MS") ? strtoull(getenv("MOTORACER_ICOUNT_DUMP_MS"), nullptr, 10) : 5000;
        icount_frames++;
        uint64_t now = SDL_GetTicks();
        if (now - last_dump >= every) {
            last_dump = now;
            rt::icount_dump("");
        }
    }
#endif
    if (settings::get().draw_distance > 1.f && RD32(TRACK_SECTIONS) == ORIGINAL_SECTIONS)
        WR32(TRACK_SECTIONS, static_cast<uint32_t>(ORIGINAL_SECTIONS * settings::get().draw_distance + 0.5f));
    if (!active() || !RD32(MODE_COUNT)) return;   // before the game enumerated display modes
    load_state();
    if (!defaults_applied && options_loaded) apply_first_run_defaults();
    if (options_loaded && !mode169_restored) {
        mode169_restored = true;
        if (!RD32(D3D_OFF)) {
            if (remembered_169 >= 0) {
                if (RD32(MODE_169) != static_cast<uint32_t>(remembered_169)) {
                    WR32(MODE_169, static_cast<uint32_t>(remembered_169));
                    reselect = true;
                    log("screen mode: restored Mode169=%d from recomp_state.txt\n", remembered_169);
                }
            }
#ifdef __vita__
            else if (defaults_applied && remembered[1].w != 0 && RD32(MODE_169) == 0) {
                // One-time migration for existing Vita installs whose CONFIG.BPT was never written
                // due to PS Home exits (Defaults=1 + ScreenMode169 present, but Mode169 unset).
                remembered_169 = 1;
                WR32(MODE_169, 1);
                reselect = true;
                save_state();
                log("screen mode: migrated Vita 16:9 mode on (restoring %ux%u)\n", remembered[1].w,
                    band_height(remembered[1]));
            }
#endif
        }
        last_mode_169 = RD32(MODE_169) ? 1 : 0;
    } else if (options_loaded && !RD32(D3D_OFF)) {
        const int cur_169 = RD32(MODE_169) ? 1 : 0;
        if (cur_169 != last_mode_169) {
            last_mode_169 = cur_169;
            remembered_169 = cur_169;
            save_state();
        }
    }
    if (options_loaded) {
        apply_controller_preset();
        sync_right_stick_conflicts();
    }
    if (options_loaded && psp_profile() && remembered[1].w != 480) {
        WR32(MODE_169, 1);
        remembered[1] = {480, 360};
        reselect = true;
        log("PSP profile: 16/9 MODE, 480x360 (480x270 band)\n");
    }
    List which = current_list();
    if (table_list != which) {
        write_table(which);
        select_for(which);
        static const char *names[3] = {"4:3", "16:9", "original (D3D off)"};
        log("screen mode: %s list, %ux%u\n", names[which], mode_at(static_cast<int>(RD32(MODE_INDEX))).w,
            mode_at(static_cast<int>(RD32(MODE_INDEX))).h);
        reselect = false;
        return;
    }
    if (reselect) {
        reselect = false;
        select_for(which);
        return;
    }
    if (which == LIST_ORIGINAL) return;   // the game saves its own modes; keep the D3D choices
    bool wide = which == LIST_169;
    uint32_t area = RD32(MODE_AREA);
    if (area == last_area) return;
    last_area = area;
    int i = find_mode(area);
    if (i < 0) return;
    Mode m = mode_at(i);
    Mode &r = remembered[wide ? 1 : 0];
    if (m.w != r.w || m.h != r.h) {
        r = m;
        save_state();
    }
}

}  // namespace game

// Draw distance (DrawDistance setting, 1 = original game).
// - Track: the track object (0x52c108) draws a fixed number of sections ahead of the camera,
//   [track + 0x24] = 10 set by its constructor (0x40c5b4) for every detail level; the visible list is
//   built by 0x40ce60.
// - Per-detail-level table (Options > DETAIL LEVELS 1..5 = index 0..4) at 0x51d1b8, 36 bytes per
//   level, read from the track configuration (loader 0x428580): LenRLPlane (scales the in-front
//   sign models' width, not a distance), LenBPlane (opponents are culled beyond 2 x LenBPlane,
//   0x458b80 -> 0x46e8b0), FlatZ, HorizFlatZ (0), MediumZone / HightZone (ints, copied into the
//   camera object; camera logic, not bike LOD), gouraudTexturedZ, texturedZ, gouraudZ (shading
//   falls back beyond these). Detail 5 originally: 3500, 18000, 8000, 0, 5500, 3500, 32000, 48000,
//   52000.
// - Opponent bike models: 0x45f160 picks the model from d = distance / FOV with hardcoded
//   thresholds: < 1000 full model, < 2500 / < 3000 reduced models, beyond 3000 a sprite.
extern "C" void game_hook_detail_loaded(void) {
    float d = settings::get().draw_distance;
    if (d <= 1.f) return;
    for (uint32_t lvl = 0; lvl < 5; lvl++) {
        uint32_t e = DETAIL_TABLE + 36 * lvl;
        WRF32(e + 4, RDF32(e + 4) * d);                                           // LenBPlane
        WRF32(e + 8, RDF32(e + 8) * d);                                           // FlatZ
        for (uint32_t f : {24u, 28u, 32u}) WRF32(e + f, RDF32(e + f) * d);        // shading distances
    }
    log("draw distance x%g: detail 5 LenBPlane %g, FlatZ %g, bike models x%g\n", d, RDF32(DETAIL_TABLE + 144 + 4),
        RDF32(DETAIL_TABLE + 144 + 8), 3.f * d);
}

// Before the bike LOD comparisons: shrink the distance so every threshold moves 3 x DrawDistance
// further out (at 2: full model to 6000, sprites from 18000). The value is also stored at
// [bike + 0x634] and read by a 900..1000 blend next to the full-model threshold, which stays matched.
extern "C" void game_hook_bike_lod(void) {
    float d = settings::get().draw_distance;
    // MOTORACER_BIKE_LOD_SCALE=<s> (dev experiment): every threshold x s (0.5: sprites from 1500)
    static const float lod_scale = getenv("MOTORACER_BIKE_LOD_SCALE") ? static_cast<float>(atof(getenv("MOTORACER_BIKE_LOD_SCALE"))) : 1.f;
    const double k = (d > 1.f ? 3.0 * d : 1.0) * (lod_scale > 0.f ? lod_scale : 1.f);
    if (k != 1.0) ST(0) /= k;
}

// ---- AI level of detail (setting AiLod; PSP default on) ----
// The per-frame loop 0x47df40 updates every racing opponent with 0x45d540(..., dt), dt = the frame
// time in hundredths of a second ([0x4e9808], at least 1). On a PSP that is ~22 ms of a race frame,
// bound by data memory (24 records of 0x3209 bytes). Opponents far from the player are updated less
// often: the skipped frames' time accumulates and the next update gets all of it (the frame-time
// global holds the sum for that one call, restored by game_hook_ai_lod_after), so they cover the same
// ground in fewer, larger steps. Near the player (where you see and touch them) every frame, exact.
//   near:  distance < R1 (40000: opponents are drawn up to 2 x LenBPlane = 36000 at detail 5): every
//          frame — every bike you can see or touch is simulated as before
//   mid:   R1..R2: an update per P_MID hundredths of a second (10: ~10 Hz)
//   far:   beyond R2: an update per P_FAR (10)
// The player's bike (bike +8 nonzero, any slot: the first version assumed slot 0 and skipped the
// player's own updates on a real PSP) is never skipped and is the reference for the distances.
// MOTORACER_AI_LOD="R1,R2,P_MID,P_FAR" (dev) changes them; "0" turns it off.
namespace {
constexpr uint32_t FRAME_DT = 0x4e9808, BIKE_POS = 0x3c;
constexpr uint32_t WARM_UP = 60;   // the grid / first seconds: skipping an opponent's first updates broke the race
struct AiLod {
    float r1 = 40000.f, r2 = 80000.f, p_mid = 10.f, p_far = 20.f;   // beyond twice the drawing range: 5 updates a second
    uint32_t player = 0x584421;   // the player's bike, as seen in the loop (previous frame until then)
    float acc[32] = {};
    uint32_t warm[32] = {};   // normal updates since the race was set up: none skipped before WARM_UP
    uint32_t saved_dt = 0;
    bool restore = false;
    uint64_t updates = 0, skips = 0;
};
AiLod &ai_lod() {
    static AiLod a = [] {
        AiLod l;
        if (const char *e = getenv("MOTORACER_AI_LOD"); e && strchr(e, ','))
            sscanf(e, "%f,%f,%f,%f", &l.r1, &l.r2, &l.p_mid, &l.p_far);
        log("ai lod: %s (near < %g every frame, to %g one update per %g, beyond one per %g hundredths)\n",
            settings::get().ai_lod ? "on" : "off", l.r1, l.r2, l.p_mid, l.p_far);
        return l;
    }();
    return a;
}
}  // namespace

void ai_lod_race_setup() {
    AiLod &l = ai_lod();
    l.player = 0x584421;
    l.restore = false;
    for (uint32_t i = 0; i < 32; i++) l.acc[i] = 0.f, l.warm[i] = 0;
}

extern "C" int game_hook_ai_lod(void) {
    if (!settings::get().ai_lod) return 0;
    // Bypass AI LOD only for the 1997 pre-recorded attract-mode demos (recorded without AI LOD
    // and using distant trackside cameras). Keep user race replays (REPLAY_MODE == 1,
    // DEMO_ACTIVE == 0) on the exact same player-referenced AI LOD schedule as the live race
    // so replays stay bit-identical to the race that recorded them.
    if (RD32(DEMO_ACTIVE) != 0) return 0;
    AiLod &l = ai_lod();
    const uint32_t slot = R.ebx, bike = R.edi - 0x68;   // loop registers at 0x47e189
    if (slot >= 32 || !RD32(R.edi)) return 0;           // not active: the game skips it anyway
    if (RD32(bike + 8)) {                               // the player: always, and the distance reference
        l.player = bike;
        l.acc[slot] = 0.f;
        return 0;
    }
    const float dt = RDF32(FRAME_DT);
    float &acc = l.acc[slot];
    if (acc > 4.f * l.p_far) acc = 0.f;                 // stale (previous race, menus)
    const uint32_t me = l.player;
    const float dx = RDF32(bike + BIKE_POS) - RDF32(me + BIKE_POS);
    const float dy = RDF32(bike + BIKE_POS + 4) - RDF32(me + BIKE_POS + 4);
    const float dz = RDF32(bike + BIKE_POS + 8) - RDF32(me + BIKE_POS + 8);
    const float d2 = dx * dx + dy * dy + dz * dz;
    const float period = (d2 < l.r1 * l.r1 || l.warm[slot] < WARM_UP) ? 0.f : d2 < l.r2 * l.r2 ? l.p_mid : l.p_far;
    acc += dt;
    if (acc < period) {   // not yet: skip this frame's update
        l.skips++;
        return 1;
    }
    if (acc != dt) {      // this update covers the skipped frames too
        l.saved_dt = RD32(FRAME_DT);
        WRF32(FRAME_DT, acc);
        l.restore = true;
    }
    acc = 0.f;
    if (l.warm[slot] < WARM_UP) l.warm[slot]++;
    l.updates++;
    return 0;
}

extern "C" void game_hook_ai_lod_after(void) {
    AiLod &l = ai_lod();
    if (l.restore) {
        WR32(FRAME_DT, l.saved_dt);
        l.restore = false;
    }
    static uint64_t last = 0;
    static const bool report = getenv("MOTORACER_PROF") != nullptr;
    if (report && SDL_GetTicks() - last >= 5000) {   // with the profiler: how much is skipped
        last = SDL_GetTicks();
        if (l.updates + l.skips)
            log("ai lod: %llu updates, %llu skipped (%.0f%%) in 5 s\n", static_cast<unsigned long long>(l.updates),
                static_cast<unsigned long long>(l.skips), 100.0 * l.skips / static_cast<double>(l.updates + l.skips));
        l.updates = l.skips = 0;
    }
}


#ifdef RECOMP_COUNT_INSNS
#endif
void rt::icount_dump(const char *tag) {
#ifdef RECOMP_COUNT_INSNS
    static const char *dir = getenv("MOTORACER_ICOUNT_DUMP");
    if (!dir) return;
    char path[1024];
    snprintf(path, sizeof path, "%s/ic_%07llu%s%s.txt", dir, (unsigned long long)SDL_GetTicks(), *tag ? "_" : "", tag);
    if (FILE *f = fopen(path, "w")) {
        fprintf(f, "frames %llu\n", (unsigned long long)icount_frames);
        for (uint32_t i = 0; i < 0x100000; i++)
            if (recomp_icf[i]) fprintf(f, "%x %llu\n", 0x400000 + i, (unsigned long long)recomp_icf[i]);
        fclose(f);
    }
    // per instruction address: <name>.va ("<va> <count>"), scripts/dev/icprof.py --va <function>
    snprintf(path, sizeof path, "%s/ic_%07llu%s%s.va", dir, (unsigned long long)SDL_GetTicks(), *tag ? "_" : "", tag);
    if (FILE *f = fopen(path, "w")) {
        for (uint32_t i = 0; i < 0x100000; i++)
            if (recomp_icv[i]) fprintf(f, "%x %u\n", 0x400000 + i, recomp_icv[i]);
        fclose(f);
    }
#else
    (void)tag;
#endif
}
