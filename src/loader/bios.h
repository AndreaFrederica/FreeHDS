#pragma once
#include <stdbool.h>
#include <stdint.h>

void bios_init(const char *why);
void bios_poll(uint32_t now, bool link_idle);
