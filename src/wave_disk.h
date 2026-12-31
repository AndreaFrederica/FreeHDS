#pragma once
#include "msc.h"
extern const struct msc_ops wave_disk_ops;
bool wave_disk_write(uint32_t lba, const uint8_t *sector);
void wave_disk_reset(void);
bool wave_disk_load(unsigned slot);
