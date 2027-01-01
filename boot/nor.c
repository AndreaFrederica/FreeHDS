#include "recovery.h"
#include "spi_hw.h"
#include "stockfat.h"
#include <string.h>
#ifdef UBL_SPI1_AB
#include "spi1_hw.h"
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
static bool fault;
static uint8_t cmd(uint8_t op) {
    select_bus(true);
    B.xfer(op);
    uint8_t r = B.xfer(255);
    select_bus(false);
    return r;
}
static bool wait_ready(void) {
    for (unsigned n = 0; n < 600000; n++)
        if (!(cmd(5) & 1))
            return true;
    return false;
}
static void begin(uint8_t op, uint32_t a) {
    select_bus(true);
    B.xfer(op);
    B.xfer(a >> 16);
    B.xfer(a >> 8);
    B.xfer(a);
}
static bool rd(void *ctx, uint32_t a, void *dst, size_t n) {
    (void)ctx;
#ifdef UBL_SPI1_AB
    if (a < JOURNAL_A || a >= UBL_WRITE_END || n > UBL_WRITE_END - a) return false;
#endif
    if (a >= DF_SIZE || n > DF_SIZE - a || !wait_ready())
        return false;
    begin(3, a);
    uint8_t *p = dst;
    while (n--)
        *p++ = B.xfer(255);
    select_bus(false);
    return true;
}
void df_read(uint32_t a, void *p, size_t n) {
    if (!rd(NULL, a, p, n)) {
        memset(p, 255, n);
        fault = true;
    }
}
static bool write_enable(uint32_t a, size_t n) {
    if (a < JOURNAL_A || a >= UBL_WRITE_END || !n || n > UBL_WRITE_END - a || !wait_ready())
        return false;
    B.feed();
    select_bus(true);
    B.xfer(6);
    select_bus(false);
    return (cmd(5) & 3) == 2;
}
static bool erase(void *ctx, uint32_t a, uint32_t n) {
    if (n != 4096 || a % 4096 || !write_enable(a, n))
        return false;
    begin(0x20, a);
    select_bus(false);
    uint8_t b[64];
    for (unsigned i = 0; i < n; i += 64) {
        if (!rd(ctx, a + i, b, 64))
            return false;
        for (unsigned j = 0; j < 64; j++)
            if (b[j] != 255)
                return false;
    }
    return true;
}
static bool program(void *ctx, uint32_t a, const void *src, size_t n) {
    if (n > 256 - a % 256 || !write_enable(a, n))
        return false;
    begin(2, a);
    const uint8_t *p = src;
    for (unsigned i = 0; i < n; i++)
        B.xfer(p[i]);
    select_bus(false);
    uint8_t b[256];
    return rd(ctx, a, b, n) && !memcmp(b, p, n);
}
bool nor_open(struct storage *s) {
#ifdef UBL_SPI1_AB
#ifdef FLASH_FOR_STAGE0
    // Leave configuration pins floating during FPGA power-up.
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    uint32_t start = DWT->CYCCNT;
    for (unsigned i = 0; DWT->CYCCNT - start < 60000000U; i++) {
        if (i >= 60000000U) return false;
        if (!(i % 65536U)) B.feed();
    }
#endif
#else
    spi_hw_init();
#endif
    // An absent chip pulls MISO high. Avoid a full erase timeout at every boot.
    if (cmd(5) == 255 || !wait_ready())
        return false;
    select_bus(true);
    B.xfer(0x9f);
    uint32_t id = 0;
    for (int i = 0; i < 3; i++)
        id = id * 256 + B.xfer(255);
    select_bus(false);
#ifdef UBL_SPI1_AB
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
