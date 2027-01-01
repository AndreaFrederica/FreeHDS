#pragma once
#include <stdint.h>
#include <stdbool.h>
#define STATE_PAGE 0x08001800U
bool boot_normal(uint32_t crc);
bool boot_interlock(void);
void boot_confirmed(uint32_t crc);
