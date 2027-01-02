#pragma once
#include "msc.h"

#if UBL_PROFILE == 4
#define DROP_BASE 0x1c6000U
#else
#define DROP_BASE 0x1a6000U
#endif
#define DROP_BYTES 8448U
#ifdef BIOS_PAIR
#define DISK_A DROP_BASE
#define DISK_B (DISK_A + 0x3000U)
#define DISK_END (DISK_B + 0x3000U)
#define BIOS_PAYLOAD (SLOT_BYTES + DROP_BYTES)
#define BIOS_FILE (BIOS_PAYLOAD + 256U)
#define BIOS_MAGIC 0x324b5344U /* DSK2 */
uint32_t service_disk_address(void);
bool service_disk_ok(void);
bool service_keep(void);
#else
#define BIOS_PAYLOAD SLOT_BYTES
#define BIOS_FILE SLOT_BYTES
#endif
extern bool drop_active, drop_ejected;
bool drop_enter(void);
bool drop_manual_eject(void);
bool drop_leave(bool install);
bool drop_open(void);
bool drop_close(bool install);
#define DROP_BUFFER 7168U
uint8_t *drop_window(void);
bool drop_begin(uint32_t size, uint32_t sum, uint32_t audit, bool stock);
bool drop_push(const void *p, unsigned n);
bool drop_finish(void);
bool drop_next(void);
bool drop_loader(void);
bool drop_storage(void);
bool drop_read(uint32_t addr, void *dst, unsigned size);
bool drop_program(uint32_t addr, const void *src, unsigned size);
bool drop_erase(uint32_t addr);
