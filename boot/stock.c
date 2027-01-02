// HDS272S V8.6.4 platform with known V8 applications. A separate offline authorization record binds the
// untouched application to this unit's settings. Never manufacture settings.
#include "board.h"
#include "recovery.h"
#include "loader/fpga_patch.h"
#ifdef UBL_SPI1_AB
#include "fpga.h"
#include "gwinstall.h"
#endif
#include "crc32.h"
#include "fpgaflash.h"
#include "gd32f303.h"
#include "layout.h"
#include "spi1_hw.h"
#include <string.h>

#if UBL_PROFILE == 1 || UBL_PROFILE == 4
// The APP reads the entire SPI1 window even after a warm FPGA reload.
// Keep the original checksum and recognize only measured image combinations.
struct layout_crc {
    uint32_t primary, window, combined[3]; // 864, 882, OpenHDS 30469525
};
static const struct layout_crc layouts[] = {
    {0xe9967213, OWON864_SPI_CRC, {0xd0e2cc0a, 0x436aee41, 0x456cfe24}},
#ifdef UBL_SPI1_AB
    {GWI_STOCK_CRC, 0xb2918367, {0xdc28ae0a, 0x4fa08c41, 0x49a69c24}}, // two stock copies
    {0x8401b3f3, 0xc128a57d, {0xaf918810, 0x3c19aa5b, 0x3a1fba3e}}, // BC9D5AAF
    {0xaa7faf90, 0xdfc03fc6, {0xb17912ab, 0x22f130e0, 0x24f72085}}, // BC9D5AA5
    {0x962c698a, 0x873bece5, {0xe982c188, 0x7a0ae3c3, 0x7c0cf3a6}}, // 8B14DC21
#endif
};

static bool stock_record(uint32_t tail_crc) {
    const uint32_t original = 0xd0e2cc0a;
    uint32_t combined = REG32(APP_LINK_END);
    for (unsigned i = 0; i < sizeof layouts / sizeof layouts[0]; ++i)
        for (unsigned j = 0; j < 3; ++j)
            if (combined == layouts[i].combined[j])
                return tail_crc == crc32(crc32(0, &original, sizeof original), (const void *)(APP_LINK_END + 4), 0x2ffc);
    return false;
}

static bool checksum(struct ff_status *out) {
#ifdef UBL_SPI1_AB
    // READY can precede NOR bus release. Retry only job start, never a bad CRC.
    uint32_t since = board_millis();
    while (!ff_layout_crc(OWON864_SPI_BYTES)) {
        if (ff_active() || board_millis() - since >= 1000) return false;
        uint32_t pause = board_millis();
        while (board_millis() - pause < 50) board_watchdog_feed();
    }
#else
    if (!ff_crc(0, OWON864_SPI_BYTES)) return false;
#endif
    uint32_t start = board_millis();
    while (ff_active()) {
        if (board_millis() - start > 6000) {
            ff_leave();
            return false;
        }
        ff_poll();
        board_watchdog_feed();
    }
    ff_status(out);
    return out->state == FF_DONE;
}

#ifdef UBL_SPI1_AB
static uint32_t selected;
static const char *failure;
const char *stock_reason(void) { return UBL_PROFILE == 4 ? "Requires GD32 VE" : failure; }
uint32_t stock_slot(void) { return selected; }

uint32_t stock_layout(uint32_t primary, uint32_t golden, uint32_t window) {
    for (unsigned i = 0; i < sizeof layouts / sizeof layouts[0]; ++i) {
        if (window != layouts[i].window || primary != layouts[i].primary) continue;
        if (i && golden != GWI_STOCK_CRC) break;
        return primary == GWI_STOCK_CRC ? FF_PRIMARY : FF_GOLDEN;
    }
    return FF_SIZE;
}
#endif

static bool stock_flash(uint32_t tail_crc) {
#ifdef UBL_SPI1_AB
    failure = "Device record mismatch";
#endif
    if (UBL_PROFILE == 4) return false; // GD32 stock APP does not fit the VC.
    if (ff_active() || memcmp((const void *)(OWON_REC_512K + 0x3c), "HDS272S", 7) ||
        memcmp((const void *)(OWON_REC_512K + 0x14), "V8.6.4", 6) || !stock_record(tail_crc))
        return false;
#ifdef UBL_SPI1_AB
    failure = "SPI1 flash not ready";
#endif
    ff_init(&spi1_hw_bus, spi1_hw_hold);
    struct ff_status st;
    if (!checksum(&st)) return false;
#ifdef UBL_SPI1_AB
    failure = "FPGA image CRC mismatch";
    selected = stock_layout(st.primary, st.golden, st.window);
    return selected != FF_SIZE;
#else
    return st.crc == OWON864_SPI_CRC;
#endif
}

bool stock_platform(uint32_t tail_crc) {
#ifdef UBL_SPI1_AB
    selected = FF_SIZE;
    fpga_bus_init();
    failure = "FPGA not ready";
    if (!fpga_wait_ready(1500)) return false;
    failure = "Unsupported FPGA map";
    if (patch_freehds() && fpga_read(5) != GWI_MAP_VERSION) return false;
#endif
    return stock_flash(tail_crc);
}

static __attribute__((unused)) bool stock_image(void) {
    const uint32_t *token = (const uint32_t *)COMMIT_PAGE;
    return token[0] == 0x384e574f && token[3] == crc32(0, token, 12) &&
           stock_vectors(token[1], REG32(APP_LINK_BASE), REG32(APP_LINK_BASE + 4)) &&
           crc32(0, (void *)APP_LINK_BASE, APP_LINK_END - APP_LINK_BASE) == token[1];
}
#endif

bool stock_ready(void) {
#if UBL_PROFILE == 1
#ifdef UBL_SPI1_AB
    failure = "APP CRC or header mismatch";
#endif
    return stock_image() && stock_platform(REG32(COMMIT_PAGE + 8));
#else
    return false;
#endif
}
