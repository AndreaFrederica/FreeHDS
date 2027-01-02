#ifndef UI_LANGUAGE_H
#define UI_LANGUAGE_H

#include <stdint.h>

enum ui_language { UI_EN, UI_ZH_CN };
extern enum ui_language ui_language;

// Stored values. Zero lets records written before this option follow the system language.
enum readout_language { READOUT_SYSTEM, READOUT_EN, READOUT_ZH_CN };
extern enum readout_language ui_readout_language;
void ui_set_readout_language(int value);

#if defined(FLASH_FOR_LOADER) || defined(FREEHDS_NO_CHINESE)
static inline const char *ui_readout_label(const char *label) { return label; }
static inline const char *ui_tr(const char *label) { return label; }
static inline const char *ui_math_tr(const char *label) { return label; }
static inline const char *ui_math_readout_label(const char *label) { return label; }
static inline const char *ui_tr_value(const char *value) { return value; }
#else
// Translated strings survive the next seven successful lookups (one measurement row).
const char *ui_readout_label(const char *label);
// The math panel uses permanent strings, also suitable for key cards.
const char *ui_math_tr(const char *label);
const char *ui_math_readout_label(const char *label);
const char *ui_tr_value(const char *value);
const char *ui_tr(const char *label);
// Expand the 11 ink rows into two MSB-first bytes each. NULL for missing glyphs.
const uint8_t *ui_hanzi(uint16_t code, uint8_t rows[22]);
#endif
#endif
