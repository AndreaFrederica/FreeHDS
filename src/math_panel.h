#ifndef FREEHDS_MATH_PANEL_H
#define FREEHDS_MATH_PANEL_H
#include "math_channel.h"
#include "ui/scope_screen.h"

bool math_panel_active(void);
bool math_panel_editing(void);
void math_panel_leave(void);
void math_panel_focus(int lane);
int math_panel_lane(void);
void math_panel_markers(int *a, int *b);
void math_panel_set_markers(int a, int b);
bool math_panel_key(int key, unsigned repeat, bool full);
void math_panel_cards(ui_scope_view_t *v);
void math_panel_draw(const char *error, bool ready, bool full, int bottom, bool cursors, bool pixel_frame);
void math_panel_pins(int id);
void math_panel_tools(void);
void math_panel_presets(void);
void math_panel_page(int page);
bool math_panel_pending(void);
// out holds at least 28 bytes. Keep ratios, percentages and dB unprefixed.
const char *math_readout(char *out, float value, const char *unit);
int math_overlay_text(int x, int y, const char *s, uint8_t colour);
#endif
