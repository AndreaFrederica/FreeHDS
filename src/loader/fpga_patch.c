#include "fpga_patch.h"
#include "board.h"
#include "fpga.h"
#include "fpgaflash.h"
#include "gwinstall.h"
#include "handoff.h"
#include "recovery.h"
#include "update.h"
#include "spi1_hw.h"
#include <string.h>

_Static_assert(FF_GOLDEN < OWON864_SPI_BYTES && OWON864_SPI_BYTES < FF_GOLDEN + FF_SLOT &&
               FF_GOLDEN + FF_SLOT <= JOURNAL_A, "OWON window crosses Golden, not BIOS slots");
static struct patch_report report;

static uint32_t started;
static bool power_after_scan;

bool patch_freehds(void) {
    return fpga_read(FPGA_READY) == 1 && fpga_read(0) == 0x4648 && fpga_read(4) == 0x4453;
}

// V3/V4 are APP layouts. Both upstream and extended FPGA designs use map 1.
const char *patch_running(void) {
    if (fpga_read(FPGA_READY) != 1) return "Not ready";
    if (!patch_freehds()) return "Ready / other";
    if (fpga_read(5) != GWI_MAP_VERSION) return "Unknown FH map";
    uint16_t features = fpga_read(0x0f);
    bool runs = features != 0xffff && (features & 0x8000);
    bool group = fpga_read(0x98) == 0x534d;
    if (runs && group) return "Map 1 + AWG3 + group";
    return runs ? "Map 1 + AWG3" : group ? "Map 1 + group" : "Map 1";
}

// A running map-v1 FreeHDS design can reconfigure its SRAM. A stock design
// cannot be assumed to implement those registers. Never write the NOR here.
enum patch_action patch_target(void) {
    if (!report.complete || update_dry_run() || service_busy() || update_receiving() ||
        update_run_requested() || fpga_read(FPGA_READY) != 1) return PATCH_NONE;
    if (!patch_freehds()) {
        // Only a known FreeHDS Primary + stock Golden qualifies for a cold start.
        return stock_layout(report.primary, report.golden, report.window) == FF_GOLDEN
                   ? PATCH_FREEHDS_COLD : PATCH_NONE;
    }
    if (fpga_read(5) != GWI_MAP_VERSION) return PATCH_NONE;
    return report.primary == GWI_STOCK_CRC || report.golden == GWI_STOCK_CRC ? PATCH_STOCK : PATCH_NONE;
}

static bool request(uint32_t slot) {
    // Re-read the slot after confirmation. The on-screen report is only a snapshot.
    if (!patch_freehds() || fpga_read(5) != GWI_MAP_VERSION || !ff_crc(slot, FF_SLOT)) return false;
    uint32_t start = board_millis();
    while (ff_active()) {
        if (board_millis() - start > 4000) {
            ff_leave();
            return false;
        }
        ff_poll();
        board_watchdog_feed();
    }
    struct ff_status st;
    ff_status(&st);
    uint8_t head[FF_START_LEN];
    if (st.state != FF_DONE || st.crc != GWI_STOCK_CRC || !ff_read(slot, head, sizeof head) ||
        !ff_start_ok(head, sizeof head) || !patch_freehds() || fpga_read(5) != GWI_MAP_VERSION) return false;
    // ff_read releases the SPI pins before the configuration controller takes over.
    fpga_write(0x0a, slot >> 16);
    fpga_write(0x0b, 0xb007);
    return true;
}

static bool load_stock(bool owon) {
    // For an OWON application only use the slot validated with its entire SPI1 layout.
    if (owon) {
        uint32_t slot = stock_slot();
        if (slot == FF_SIZE || !request(slot)) return false;
    } else if (!request(FF_PRIMARY) && !request(FF_GOLDEN)) return false;
    // Never retry on failure. Require a stable non-FreeHDS READY before handoff.
    uint32_t start = board_millis();
    uint32_t unstable = start;
    for (;;) {
        uint32_t now = board_millis();
        if (now - start > 2000) return false;
        if (fpga_read(FPGA_READY) != 1 || patch_freehds()) unstable = now;
        if (now - unstable >= 20) break;
        board_watchdog_feed();
    }
    return true;
}

// Use the same embedded capability string as the host updater. Bound the
// search to the committed image, excluding stale bytes from a larger APP.
static bool supports_map(void) {
    const struct commit *c = (const struct commit *)COMMIT_PAGE;
    const uint8_t *data = (const uint8_t *)APP_LINK_BASE;
    if (c->length > APP_LINK_END - APP_LINK_BASE) return false;
    for (uint32_t i = 0; i + sizeof(GWI_MAP_TEXT) <= c->length; ++i) {
        if (data[i] == 'F' && !memcmp(data + i, GWI_MAP_TEXT, sizeof(GWI_MAP_TEXT))) return true;
    }
    return false;
}

const char *patch_prepare_app(void) {
    bool owon = update_stock();
    fpga_bus_init();
    // FreeHDS also supports a dark display for host recovery. OWON does not.
    if (!fpga_wait_ready(1500)) return owon ? "FPGA not ready" : NULL;
    if (!patch_freehds()) return NULL;  // Both FreeHDS drivers support the stock design.
    if (fpga_read(5) != GWI_MAP_VERSION) return "Unsupported FPGA map";
    if (!owon && supports_map()) return NULL;
    ff_init(&spi1_hw_bus, spi1_hw_hold);
    return load_stock(owon) ? NULL : "Stock FPGA reload failed";
}

void patch_reload(enum patch_action confirmed) {
    if (!confirmed || confirmed != patch_target()) return;
    if (confirmed == PATCH_FREEHDS_COLD) {
        patch_scan();
        power_after_scan = report.running;
        return;
    }
    if (request(report.primary == GWI_STOCK_CRC ? FF_PRIMARY : FF_GOLDEN))
        handoff_jump(0x08000000, MAILBOX_LOADER);
    report.complete = false;
}

const struct patch_report *patch_report(void) { return &report; }

void patch_scan(void) {
    if (service_busy() || update_receiving() || update_run_requested()) return;
    power_after_scan = false;
    report = (struct patch_report){.running = ff_layout_crc(OWON864_SPI_BYTES)};
    started = board_millis();

}

// Called after service_poll() and before the next transport poll.

bool patch_poll(void) {
    if (!report.running) return false;
    if (board_millis() - started > 15000U) {
        ff_leave();
        report.running = false;
        return true;
    }
    if (ff_active()) return false;
    struct ff_status st;
    ff_status(&st);
    report.running = false;
    if (st.job != FF_CRC || st.state != FF_DONE) return true;
    report.primary = st.primary;
    report.golden = st.golden;
    report.window = st.window;
    report.complete = true;
    // Stock has no known MBOOT command. Release PA1 only after the second
    // full scan and a fresh check that the confirmed action is still valid.
    if (power_after_scan && patch_target() == PATCH_FREEHDS_COLD) board_power_off();
    return true;
}
