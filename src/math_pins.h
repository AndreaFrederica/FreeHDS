#ifndef FREEHDS_MATH_PINS_H
#define FREEHDS_MATH_PINS_H
#include "math_channel.h"
#include "ui/widgets.h"

// IDs are stored in settings and exposed over SCPI. Append, never reorder.
enum { MT_FIRST = 1, MT_SECOND = 8, MT_POWER = 15, MT_DELAY = 24 };
enum { MF_FIRST = 1, MF_THD = 11, MF_H2 = 16, MF_BIN = 25 };
int math_pin_step(bool fft, int id, int direction, bool group);
void math_pin_assign(bool fft, int id, int slot);
int math_pin_cards(bool fft, int id, ui_key_t keys[M_PIN_SLOTS]);
void math_pin_preview(bool fft, int id, bool ready);
int math_pin_height(bool fft);
void math_pin_draw(bool fft, int bottom);
#endif
