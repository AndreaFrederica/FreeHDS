#include "recovery.h"
#include "spi_hw.h"
#include "stockfat.h"
#include <string.h>
#ifdef UBL_SPI1_AB
#include "spi1_hw.h"
#include "fpga.h"
#include "gd32f303.h"
#define B spi1_hw_bus
// Release the shared configuration bus between commands, including all error paths.
static void select_bus(bool on) {
    if (on) spi1_hw_hold(true);
    B.select(on);
    if (!on) spi1_hw_hold(false);
}
#else
#define B spi_hw_bus
#define select_bus B.select
#endif
#ifdef BIOS_DISK
#include "loader/drop.h"
_Static_assert(DROP_BASE == UBL_WRITE_END && DROP_BASE + DROP_BYTES <= FF_SIZE, "overlay range");
#endif
#define NOR_FIRST JOURNAL_A
#ifdef BIOS_PAIR
_Static_assert(DISK_A == UBL_WRITE_END && DISK_B >= DISK_A + DROP_BYTES &&
               DISK_END >= DISK_B + DROP_BYTES && DISK_END <= FF_SIZE, "paired overlays");
#define NOR_LIMIT DISK_END
#else
#define NOR_LIMIT UBL_WRITE_END
#endif
#include "nor_io.inc"
bool nor_open(struct storage *s) {
#ifdef UBL_SPI1_AB
#ifdef FLASH_FOR_STAGE0
    // Leave configuration pins floating during FPGA power-up.
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    uint32_t start = DWT->CYCCNT;
#ifdef UBL_BOOT_STATE
    fpga_bus_init();
    unsigned tries = 0;
retry:
    ;
    uint32_t low = DWT->CYCCNT;
    for (unsigned i = 0;; i++) {
        uint32_t now = DWT->CYCCNT;
        if (now - start > 240000000U || i >= 24000000U) return false;
        if (fpga_read(FPGA_READY) != 1) low = now;
        if (now - low >= (UBL_PROFILE == 4 ? 1200000U : 600000U)) break; // 5 ms continuously ready at 120 MHz
        B.feed();
    }
#else
    for (unsigned i = 0; DWT->CYCCNT - start < 60000000U; i++) {
        if (i >= 60000000U) return false;
        if (!(i % 65536U)) B.feed();
    }
#endif
#endif
#else
    spi_hw_init();
#endif
    // An absent chip pulls MISO high. Avoid a full erase timeout at every boot.
#if defined(UBL_BOOT_STATE) && defined(FLASH_FOR_STAGE0)
    if (cmd(5) & 1) {
        if (++tries < 40) goto retry;
        return false;
    }
#else
    if (cmd(5) == 255 || !wait_ready()) return false;
#endif
    select_bus(true);
    B.xfer(0x9f);
    uint32_t id = 0;
    for (int i = 0; i < 3; i++)
        id = id * 256 + B.xfer(255);
    select_bus(false);
#ifdef UBL_SPI1_AB
#if defined(UBL_BOOT_STATE) && defined(FLASH_FOR_STAGE0)
    if (id != FF_JEDEC && ++tries < 40) goto retry;
#endif
    if (id != FF_JEDEC) return false;
#else
    if (id != DF_JEDEC_GD && id != DF_JEDEC_MX)
        return false;
#ifndef FLASH_FOR_STAGE0
    fault = false;
    if (stockfat_range(JOURNAL_A, DF_WAVE_BASE) != SF_FREE || fault)
        return false;
#endif
#endif
    s->io = (struct ubl_txn_io){NULL, {JOURNAL_A, JOURNAL_B}, DF_SECTOR, rd, erase, program};
    return true;
}
