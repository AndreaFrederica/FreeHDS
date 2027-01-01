// HDS272S V8.6.4 only. A separate offline authorization record binds the
// untouched application to this unit's settings. Never manufacture settings.
#include "board.h"
#include "crc32.h"
#include "fpgaflash.h"
#include "gd32f303.h"
#include "layout.h"
#include "spi1_hw.h"
#include <string.h>

#if UBL_PROFILE == 1
bool stock_platform(uint32_t tail_crc) {
    if (ff_active() || memcmp((const void *)(OWON_REC_512K + 0x3c), "HDS272S", 7) ||
        memcmp((const void *)(OWON_REC_512K + 0x14), "V8.6.4", 6) || REG32(APP_LINK_END) != 0xd0e2cc0a ||
        tail_crc != crc32(0, (void *)APP_LINK_END, 0x3000))
        return false;
    ff_init(&spi1_hw_bus, spi1_hw_hold);
    if (!ff_crc(0, 150U * 0x2800U))
        return false;
    uint32_t start = board_millis();
    while (ff_active()) {
        if (board_millis() - start > 6000) {
            ff_leave();
            return false;
        }
        ff_poll();
        board_watchdog_feed();
    }
    struct ff_status result;
    ff_status(&result);
    return result.state == FF_DONE && result.crc == 0xbe5be167;
}
#endif

bool stock_ready(void) {
#if UBL_PROFILE == 1
    const uint32_t *token = (const uint32_t *)COMMIT_PAGE;
    return token[0] == 0x384e574f && token[1] == 0x5b79d004 && token[3] == crc32(0, token, 12) &&
           REG32(APP_LINK_BASE) == 0x2000ffd8 && REG32(APP_LINK_BASE + 4) == 0x0800c945 &&
           crc32(0, (void *)APP_LINK_BASE, APP_LINK_END - APP_LINK_BASE) == token[1] && stock_platform(token[2]);
#else
    return false;
#endif
}
