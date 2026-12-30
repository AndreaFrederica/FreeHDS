#ifndef UI_LANGUAGE_H
#define UI_LANGUAGE_H

#include <stdint.h>

enum ui_language { UI_EN, UI_ZH_CN };
extern enum ui_language ui_language;

#ifdef FLASH_FOR_LOADER
static inline const char *ui_tr(const char *label) { return label; }
static inline const char *ui_tr_value(const char *value) { return value; }
#else
const char *ui_tr_value(const char *value);
const char *ui_tr(const char *label);
const uint8_t *ui_hanzi(uint16_t code);
#endif
#endif
