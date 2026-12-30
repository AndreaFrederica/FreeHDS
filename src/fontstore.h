#ifndef FONTSTORE_H
#define FONTSTORE_H
#include <stdbool.h>
#include <stdint.h>
#include "font_layout.h"

void fontstore_open(void);
bool fontstore_theme(unsigned slot, uint16_t palette[13]);
bool fontstore_save_theme(unsigned slot, const uint16_t palette[13]);
bool fontstore_ready(void);
bool fontstore_begin(uint32_t length, uint32_t crc);
bool fontstore_put(uint32_t offset, const uint8_t *data, unsigned length);
bool fontstore_finish(void);
void fontstore_read(unsigned offset, uint8_t *data, unsigned length);
#endif
