#include "fpga_patch.h"
#include "board.h"
#include "fpga.h"
#include "fpgaflash.h"
#include "gwinstall.h"
#include "handoff.h"
#include "recovery.h"
#include "update.h"

_Static_assert(FF_GOLDEN < OWON864_SPI_BYTES && OWON864_SPI_BYTES < FF_GOLDEN + FF_SLOT &&
               FF_GOLDEN + FF_SLOT <= JOURNAL_A, "OWON window crosses Golden, not BIOS slots");
static struct patch_report report;
static unsigned step;
static uint32_t started;

bool patch_freehds(void) {
    return fpga_read(FPGA_READY) == 1 && fpga_read(0) == 0x4648 && fpga_read(4) == 0x4453;
}

// A running map-v1 FreeHDS design can reconfigure its SRAM. A stock design
// cannot be assumed to implement those registers. Never write the NOR here.
const char *patch_target(void) {
    if (!report.complete || update_dry_run() || service_busy() || update_receiving() ||
        update_run_requested() || !patch_freehds() || fpga_read(5) != GWI_MAP_VERSION) return NULL;
    if (report.primary == GWI_STOCK_CRC) return "Primary";
    return report.golden == GWI_STOCK_CRC ? "Golden" : NULL;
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

bool patch_primary_once(void) {
    if (!request(FF_PRIMARY)) return false;
    // Never retry on failure. Require a stable non-FreeHDS READY before handoff.
    uint32_t start = board_millis();
    while (board_millis() - start < 500) board_watchdog_feed();
    if (!fpga_wait_ready(1500)) return false;
    start = board_millis();
    while (board_millis() - start < 20) {
        if (fpga_read(FPGA_READY) != 1 || patch_freehds()) return false;
        board_watchdog_feed();
    }
    return true;
}

void patch_reload(void) {
    if (!patch_target()) return;
    if (request(report.primary == GWI_STOCK_CRC ? FF_PRIMARY : FF_GOLDEN))
        handoff_jump(0x08000000, MAILBOX_LOADER);
    report.complete = false;
}

const struct patch_report *patch_report(void) { return &report; }

void patch_scan(void) {
    if (service_busy() || update_receiving() || update_run_requested()) return;
    report = (struct patch_report){.running = ff_crc(FF_PRIMARY, FF_SLOT)};
    started = board_millis();
    step = 0;
}

// Called immediately after service_poll(), before the next transport poll. Each new
// range takes the SPI1 bus before another command can start a job on it.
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
    if (step == 0) {
        report.primary = st.crc;
        report.running = ff_crc(FF_GOLDEN, FF_SLOT);
    } else if (step == 1) {
        report.golden = st.crc;
        report.running = ff_crc(0, OWON864_SPI_BYTES);
    } else {
        report.window = st.crc;
        report.complete = true;
    }
    step++;
    return !report.running;
}
