#pragma once
#include "dflash_layout.h"
#include "layout.h"
#include "transaction.h"
#define JOURNAL_A 0x67f000U
#define JOURNAL_B (JOURNAL_A + DF_SECTOR)
#define NEW_IMAGE 0x681000U
#define OLD_IMAGE 0x68b000U
#define SLOT_BYTES 40960U
#define UBL_WRITE_END (OLD_IMAGE + SLOT_BYTES)
_Static_assert(DF_MLOG_END == JOURNAL_A && JOURNAL_B + DF_SECTOR == NEW_IMAGE && NEW_IMAGE + SLOT_BYTES == OLD_IMAGE &&
                   UBL_WRITE_END + 8192 == DF_WAVE_BASE,
               "NOR partitions");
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
bool prepare(struct storage *s);
enum action recover(struct storage *s);
bool confirm(struct storage *s);
bool nor_open(struct storage *s);
void service_init(bool usb_ok);
void service_poll(void);
bool stock_ready(void);
bool service_busy(void);
