#pragma once
#include "dflash_layout.h"
#include "layout.h"
#include "transaction.h"
#ifdef UBL_SPI1_AB
#include "fpgaflash.h"
#if UBL_PROFILE == 4
// Keep the original GD32 journal and its two disk overlays untouched.
#define JOURNAL_A 0x1b0000U
#define JOURNAL_B 0x1b1000U
#define EXT_A 0x1b2000U
#define EXT_B 0x1bc000U
#else
#define JOURNAL_A 0x190000U
#define JOURNAL_B 0x191000U
#define EXT_A 0x192000U
#define EXT_B 0x19c000U
#endif
#define SLOT_BYTES 40960U
#define UBL_WRITE_END (EXT_B + SLOT_BYTES)
#define RESERVE_END UBL_WRITE_END
_Static_assert(JOURNAL_A >= FF_GOLDEN + FF_SLOT && EXT_A == JOURNAL_B + FF_SECTOR &&
               EXT_A + SLOT_BYTES == EXT_B && UBL_WRITE_END <= FF_SIZE, "FPGA NOR partitions");
#else
#define RESERVE_END DF_WAVE_BASE
#define JOURNAL_A 0x67f000U
#define JOURNAL_B (JOURNAL_A + DF_SECTOR)
#define NEW_IMAGE 0x681000U
#define OLD_IMAGE 0x68b000U
#define SLOT_BYTES 40960U
#define UBL_WRITE_END (OLD_IMAGE + SLOT_BYTES)
_Static_assert(DF_MLOG_END == JOURNAL_A && JOURNAL_B + DF_SECTOR == NEW_IMAGE && NEW_IMAGE + SLOT_BYTES == OLD_IMAGE &&
                   UBL_WRITE_END + 8192 == DF_WAVE_BASE,
               "NOR partitions");
#endif
_Static_assert(SLOT_A_BASE + SLOT_BYTES == COMMIT_PAGE && SLOT_IMAGE_MAX + 4 == SLOT_BYTES &&
                   COMMIT_PAGE + FLASH_PAGE <= APP_LINK_BASE,
               "internal partitions");
struct storage {
    struct ubl_txn_io io;
    const uint8_t *internal;
    bool (*replace)(uint32_t, const void *);
};
enum action { STOP, BOOT, TRIAL, RESCUE };
bool intact(const uint8_t *p);
#ifdef UBL_SPI1_AB
uint32_t inactive_slot(struct storage *s);
#endif
bool prepare(struct storage *s);
enum action recover(struct storage *s);
bool confirm(struct storage *s);
bool nor_open(struct storage *s);
void service_init(bool usb_ok, bool storage_ready);
void service_poll(void);
// Whole VE APP region, including erased trailing pages.
#define OWON_CRC 0x5b79d004U
#define OWON882_CRC 0x08bebf02U
#define OPENHDS_CRC 0xf8209c11U
static inline bool stock_vectors(uint32_t crc, uint32_t sp, uint32_t pc) {
    return pc == 0x0800c945 && ((crc == OWON_CRC && sp == 0x2000ffd8) ||
           ((crc == OWON882_CRC || crc == OPENHDS_CRC) && sp == 0x2000fde8));
}
bool stock_ready(void);
bool stock_platform(uint32_t tail_crc);
bool service_busy(void);
#ifdef UBL_SPI1_AB
const char *service_mirror(void);
bool service_reprobe(void);
const char *stock_reason(void);
bool service_trial(void);
uint32_t service_received(void);
#endif
