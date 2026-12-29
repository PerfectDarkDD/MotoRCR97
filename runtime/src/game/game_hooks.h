// Game-specific runtime behaviour (see game_hooks.cpp).
#pragma once

#include <cstdint>

namespace game {
void frame_tick();   // once per presented frame
void patch_image();  // after load_image: changes to the game's own data (the title's subtitle)
void tracks_apply();  // tracks.cpp: the Recomp menu toggled ALL TRACKS
bool first_run();    // no first-run defaults applied yet (recomp_state.txt has no Defaults=1)
uint32_t mixer_startup_volume(uint32_t id, uint32_t cfg_val);   // resolve startup mixer volume (recomp_state.txt / GOG 0 fix)
void mixer_note_volume(uint32_t id, uint32_t val);              // persist in-game mixer volume changes immediately
bool demo_active();              // attract-mode demo replay is playing with no pause dialog open
bool pause_dialog_active();      // in-race / in-demo pause dialog (0x4e8904) is currently open
void demo_suppress_confirm_edge();  // mark Cross held in 0x411a10's latch so opening the dialog doesn't auto-click NEXT DEMO
bool speedometer_button();      // a race is on and gamepad Back is free: Back sends F7 (speedometer)
bool race_active();             // a race / replay is currently running (not in menus / pause)
uint32_t race_select_vk();      // VK to send when gamepad Back/Select is pressed in a race (0 = ignore)
uint32_t speedometer_style();   // 0 = hidden, 1 = dials, 2 = digital
void set_speedometer_style(uint32_t style);
void joy_config_filter(uint32_t &ax, uint32_t &ay, uint32_t &buttons, uint32_t &count, uint32_t &pov);
bool joy_config_active();
bool joy_config_accept_ready();
void joy_config_restart();
bool rstick_dir_mapped(int dir);    // dir: 0=Up, 1=Down, 2=Left, 3=Right (virtual buttons 10..13 in BINDINGS)
void sync_right_stick_conflicts();  // clear any Recomp right-stick action whose direction is mapped in BINDINGS
bool initials_entry_active();   // the end-of-race record page (9) is waiting for initials
void ensure_initials_ready();   // clear MENU_MOUSE_MODE so page 9 accepts WM_CHAR immediately
int initials_count();           // initials typed so far (0..3)
bool bike_select_toggle_gearbox();   // page 10: toggle AU / MT natively via buttons 4 / 5
bool practice_adjust_laps(int delta);  // page 6 (Practice): trigger - / + lap buttons 5 / 6
bool practice_toggle_time_attack();    // page 6 (Practice): trigger Time Attack button 7
bool finish_celebration_active();    // in-race post-finish cruise / trophy celebration active
bool top5_back();                    // page 9 (solo, !initials): trigger Continue (button 0)
int menu_page();                // the page manager's current page (-1 before it exists)
int preferred_frame_width();    // width of the remembered SCREEN MODE (0 if none yet)
bool mode_169_live();           // the live 16/9 flag 0x4dc0d4 (0 in the 640x480 menus)
}
