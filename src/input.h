// input.h - keyboard/mouse simulation
#ifndef INPUT_H
#define INPUT_H
#include <stdint.h>
// key: VK code or unicode char via send_unicode. For text, use send_text.
int sim_key_down(uint16_t vk);
int sim_key_up(uint16_t vk);
int sim_key_tap(uint16_t vk);
// Compose a text string to active window (sends unicode chars).
int sim_text(const char *utf8);
// Special: Enter, Backspace, Tab handled by caller mapping.
// Mouse
int sim_mouse_move(int dx,int dy,int absolute,int sx,int sy);
int sim_mouse_button(int button,int down); // button:1 left,2 right,3 middle
int sim_mouse_scroll(int dx,int dy);
// Media/extended keys (volume, playback). name is a lower-case token.
int sim_media_key(const char *name);
// Combo: hold vks[0..n-2], tap vks[n-1], release all.
int sim_combo(const int *vks,int n);
// Combo with an explicit hold time before the modifiers are released.
// Needed by Alt+Tab: a short hold makes the switcher flash and close.
int sim_combo_hold(const int *vks,int n,int hold_ms);
#endif