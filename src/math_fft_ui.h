#ifndef FREEHDS_MATH_FFT_UI_H
#define FREEHDS_MATH_FFT_UI_H
#include "math_fft.h"
#include "ui/widgets.h"

void mf_ui_reset(void);
void mf_ui_setup(void);
void mf_ui_auto(void);
bool mf_ui_editing(void);
int mf_ui_selection(void);
void mf_ui_keys(ui_key_t k[4]);
bool mf_ui_key(int key, unsigned repeat, bool full);
void mf_ui_draw(const char *error, bool ready, bool full, bool chooser, int bottom, bool cursors, bool pixel_frame);
int mf_ui_pin_id(void);
bool mf_tone(int index, float *freq, float *amp);
void mf_ui_page(unsigned page);
void mf_ui_range_changed(void);
#endif
