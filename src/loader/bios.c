// VE SPI1 recovery console. Never needed for normal boot or host confirmation.
#include "bios.h"
#ifdef BIOS_DISK
#include "drop.h"
static bool last_eject, eject_busy;
#else
#define BIOS_PAYLOAD SLOT_BYTES
#endif
#include "board.h"
#include "fpga.h"
#include "fpga_patch.h"
#include "gwinstall.h"
#include "gd32f303.h"
#include "handoff.h"
#include "keys.h"
#include "lcd.h"
#include "recovery.h"
#include "ui/widgets.h"
#include "update.h"
#include "usb.h"

#define STR_(n) #n
#define STR(n) STR_(n)
static enum { PAGE_BOOT, PAGE_INFO, PAGE_HARDWARE, PAGE_RECOVERY } page;
static bool patch_page;
static enum patch_action confirm_reload;
static bool screen, armed, valid, dirty, configured;
static unsigned choice;
static uint32_t last_draw, jedec;
static const char *reason, *result, *mirror;
static enum update_state previous;
static const char *const tabs[] = {"Boot", "Firmware", "Hardware", "Recovery"};

static void verify(void) {
    const char *why = NULL;
    valid = update_image_ok(&why);
    if (!valid) reason = why;
    choice = 0;
    dirty = true;
}

void bios_init(const char *why) {
    reason = why;
    page = PAGE_BOOT;
    screen = armed = patch_page = false;
    confirm_reload = PATCH_NONE;
    fpga_bus_init();
    if (!service_trial()) verify();
}

static void display(void) {
    lcd_init();
    lcd_palette(gfx_palette, 13);
    gfx_init(lcd_frame());
    screen = dirty = true;
}

static const char *format(void) {
    if (!valid) return update_stock() ? "Check failed" : "No valid APP";
    if (update_stock()) return update_stock_name();
    return update_alternate() ? "FreeHDS upstream V3" : "FreeHDS native V4";
}

static const char *hex8(char *s, uint32_t v) {
    for (unsigned i = 0; i < 8; ++i) s[i] = "0123456789ABCDEF"[(v >> (28 - 4*i)) & 15];
    s[8] = 0;
    return s;
}

static void text(int x, int y, const char *s, int c) {
    gfx_text_box(x, y, 314-x, 18, s, &font_medium, c, GFX_LEFT);
}
static void row(int i, const char *key, const char *value, int c) {
    int y = 63 + i*25;
    if (!(i & 1)) gfx_fill(10, y-2, 300, 22, UI_PANEL);
    text(17, y, key, UI_MUTED);
    text(151, y, value, c);
}
static void option(int i, const char *label, const char *value) {
    int y = 85 + i*30;
    gfx_fill(10, y-4, 300, 26, choice == (unsigned)i ? UI_SELECT : UI_PANEL);
    if (choice == (unsigned)i) gfx_fill(10, y-4, 4, 26, UI_ACCENT);
    text(21, y, label, UI_WHITE);
    text(222, y, value, UI_CH2);
}
static void hint(const char *s) {
    gfx_text_box(4, 184, 312, 18, s, &font_small, UI_MUTED, GFX_CENTRE);
}
static void contents(void) {
    char buf[16];
    switch (page) {
    case PAGE_BOOT:
        text(14, 54, format(), valid ? UI_GREEN : UI_RED);
        if (valid) {
            option(0, "Application", hex8(buf, update_entry()));
            if (update_alternate()) option(1, "V3 lead page", hex8(buf, update_alternate()));
            text(14, 152, reason, UI_MUTED);
            hint(update_dry_run() ? "Rehearsal / launch disabled" : update_alternate() ? "Up / Down select    PLAY starts once" : "PLAY starts the verified application");
        } else {
            text(14, 88, reason, UI_TEXT);
            text(14, 119, update_stock() ? "F2 then PLAY to recheck" : "Upload a matching APP over USB or UART.", UI_TEXT);
            hint("F4 opens recovery tools");
        }
        break;
    case PAGE_INFO: {
        const struct commit *c = (const struct commit *)COMMIT_PAGE;
        row(0, "Format", format(), valid ? UI_GREEN : UI_RED);
        row(1, "Vector table", valid ? hex8(buf, update_entry()) : "-", UI_TEXT);
        row(2, "Image bytes", valid ? ui_fmt_fixed(buf, update_stock() ? APP_LINK_END-APP_LINK_BASE : c->length, 0) : "-", UI_TEXT);
        row(3, "APP CRC32", valid ? hex8(buf, update_stock() ? c->length : c->crc) : "-", UI_CH2);
        row(4, "SPI1 journal", mirror, UI_TEXT);
        hint(valid ? (UBL_PROFILE == 4 ? "One application slot   /   188 KiB" : "One application slot   /   450 KiB") : reason);
        break;
    }
    case PAGE_HARDWARE:
        if (patch_page) {
            const struct patch_report *r = patch_report();
            text(14, 31, "FPGA patch check", UI_ACCENT);
            row(0, "Running", patch_running(), UI_CH2);
            if (!r->complete) {
                row(1, "SPI1", "Scan failed", UI_RED);
            } else {
                row(1, "Primary CRC", hex8(buf, r->primary), r->primary == GWI_STOCK_CRC ? UI_GREEN : UI_TEXT);
                row(2, "Golden CRC", hex8(buf, r->golden), r->golden == GWI_STOCK_CRC ? UI_GREEN : UI_TEXT);
                uint32_t slot = stock_layout(r->primary, r->golden, r->window);
                row(3, "OWON range CRC", hex8(buf, r->window), slot != FF_SIZE ? UI_GREEN : UI_RED);
                row(4, "OWON / OpenHDS", slot == FF_SIZE ? "Flash mismatch" :
                    slot == FF_GOLDEN ? "Stock: Golden" : "Stock: Primary", UI_TEXT);
            }
            enum patch_action action = patch_target();
            if (confirm_reload == PATCH_FREEHDS_COLD) {
                gfx_fill(10, 58, 300, 120, UI_PANEL);
                text(18, 67, "Switch to FreeHDS FPGA?", UI_CH1);
                text(18, 94, "PLAY checks flash and powers off.", UI_TEXT);
                text(18, 120, "Power on to load Primary.", UI_TEXT);
                text(18, 146, "Hold F1 at power-on for BIOS.", UI_MUTED);
                hint("PLAY powers off    BACK cancels");
            } else if (confirm_reload) {
                gfx_fill(10, 58, 300, 120, UI_PANEL);
                text(18, 67, "Load stock FPGA once?", UI_CH1);
                text(18, 94, "Returns to BIOS. No flash writes.", UI_TEXT);
                text(18, 120, "Power cycle to load Primary again.", UI_TEXT);
                text(18, 146, "OWON APP checks still apply.", UI_MUTED);
                hint("PLAY confirms    BACK cancels");
            } else if (action == PATCH_FREEHDS_COLD) {
                hint("RIGHT FreeHDS (power off)    PLAY rescan");
            } else if (action == PATCH_STOCK) {
                hint(r->primary == GWI_STOCK_CRC ? "RIGHT loads stock Primary    PLAY rescans" :
                                                     "RIGHT loads stock Golden    PLAY rescans");
            } else hint("F3 returns    PLAY rescans");
            break;
        }
        row(0, "MCU ID", hex8(buf, REG32(0xe0042000U)), UI_TEXT);
        row(1, "Flash (KiB)", ui_fmt_fixed(buf, *(volatile uint16_t *)0x1ffff7e0, 0), UI_TEXT);
        row(2, "FPGA", patch_running(), UI_GREEN);
        row(3, "SPI1 JEDEC", hex8(buf, jedec), jedec == FF_JEDEC ? UI_GREEN : UI_RED);
        row(4, "USB device", configured ? "Configured" : "Not configured", configured ? UI_GREEN : UI_MUTED);
        hint("PLAY rescans    RIGHT checks FPGA patch");
        break;
    case PAGE_RECOVERY:
#ifdef BIOS_DISK
        if (drop_active) {
            text(14, 60, "USB disk update", UI_CH2);
#ifdef DROP_UPP
            text(14, 93, "APP / UPP + VERIFY.OK or LOADER.UBL", UI_TEXT);
#else
            text(14, 93, "APP + VERIFY.OK or LOADER.UBL", UI_TEXT);
#endif
            text(14, 123, drop_ejected ? "Ejected. PLAY verifies and installs" : "Eject on computer when done", UI_CH1);
            if (!drop_ejected)
                text(14, 150, eject_busy ? "USB busy. Retry RIGHT after eject" : "Already ejected? Press RIGHT", UI_WHITE);
            hint("BACK cancels and returns to BIOS");
            break;
        }
#endif
        text(14, 54, result ? result : "Connect USB and run ublupdate.py", UI_CH2);
        option(0, "Verify application", "CRC32");
        option(1, "Verify internal BIOS", "CRC32");
        option(2, "Restart in recovery", update_dry_run() ? "Disabled" : "Stage 0");
#ifdef BIOS_DISK
        hint("RIGHT USB disk    Up / Down select    PLAY runs");
#else
        hint("Up / Down select    PLAY runs    BACK exits");
#endif
        break;
    }
}

static void draw(const struct update_progress *p, uint32_t n, uint32_t total) {
    gfx_fill(0, 0, 320, 240, UI_BG);
    gfx_fill(0, 0, 320, 25, UI_PANEL);
    text(10, 3, "FreeHDS  /  BIOS V" STR(LOADER_VERSION), UI_WHITE);
    text(226, 3, UBL_PROFILE == 4 ? "HDS272S VC" : "HDS272S VE", UI_CH2);
    bool busy = service_busy() || update_receiving();
    if (patch_report()->running) {
        text(14, 31, "FPGA patch check", UI_ACCENT);
        text(14, 80, "Reading SPI1 flash...", UI_TEXT);
        text(14, 112, "Primary / Golden / OWON range", UI_CH2);
        return;
    }
    if (busy || !patch_page) text(14, 31, busy ? "Transfer in progress" : tabs[page], UI_ACCENT);
    if (busy) {
        text(14, 80, update_receiving() ? "Receiving APP" : total ? "Updating BIOS" : "Storage busy", UI_TEXT);
        gfx_fill(14, 112, 292, 8, UI_PANEL);
        if (total) gfx_fill(14, 112, n*292/total, 8, UI_GREEN);
        text(14, 148, "Keep power connected", UI_CH1);
        return;
    }
    if (update_dry_run()) text(185, 31, "Rehearsal", UI_CH1);
    else if (p->state == UPDATE_FAILED) text(185, 31, "Transfer failed", UI_RED);
    contents();
    for (int i = 0; i < 4; i++) {
        int x = 2+i*80;
        char key[] = {'F', (char)('1'+i), 0};
        gfx_fill(x, 205, 76, 34, i == (int)page ? UI_SELECT : UI_PANEL);
        gfx_text_box(x, 207, 76, 12, key, &font_small, i == (int)page ? UI_CH1 : UI_MUTED, GFX_CENTRE);
        gfx_text_box(x, 219, 76, 18, tabs[i], &font_medium, UI_WHITE, GFX_CENTRE);
    }
}

static void input(int key) {
    dirty = true;
#ifdef BIOS_DISK
    if (drop_active) {
        if (key == KEY_RIGHT && !drop_ejected) eject_busy = !drop_manual_eject();
        if (key == KEY_BACK || (key == KEY_PLAY && drop_ejected && !msc_busy())) {
            text(14, 153, "Working... Keep power connected", UI_CH1);
            lcd_flush();
            bool ok = drop_leave(key == KEY_PLAY);
            verify();
            result = !ok ? "Disk / image error" : key == KEY_PLAY ? "Installed" : "Disk closed";
        }
        return;
    }
    if (page == PAGE_RECOVERY && key == KEY_RIGHT) {
        text(14, 31, "Checking disk space...", UI_CH1);
        lcd_flush();
        eject_busy = false;
        result = drop_enter() ? NULL : "Check BIOS disk image / log space";
        return;
    }
#endif
    if (patch_page && confirm_reload) {
        if (key == KEY_PLAY) patch_reload(confirm_reload);
        confirm_reload = PATCH_NONE;
        return;
    }
    if (patch_page && key == KEY_RIGHT) {
        confirm_reload = patch_target();
        return;
    }
    if (page == PAGE_HARDWARE && (key == KEY_RIGHT || (key == KEY_PLAY && patch_page))) {
        patch_page = true;
        patch_scan();
        return;
    }
    if (key == KEY_BACK || (key >= KEY_F1 && key <= KEY_F4)) {
        patch_page = false;
        page = key == KEY_BACK ? PAGE_BOOT : key - KEY_F1;
        choice = 0;
        result = NULL;
        if (page == PAGE_HARDWARE) jedec = ff_jedec();
        if (page == PAGE_INFO) mirror = service_mirror();
    } else if (key == KEY_UP || key == KEY_DOWN) {
        unsigned count = page == PAGE_RECOVERY ? 3 : page == PAGE_BOOT && valid && update_alternate() ? 2 : 1;
        choice = (choice + (key == KEY_DOWN ? 1 : count-1)) % count;
        result = NULL;
    } else if (key == KEY_PLAY) {
        if (page == PAGE_HARDWARE) jedec = ff_jedec();
        if (page == PAGE_INFO) {
            verify();
            if (valid) reason = "Application verified";
            mirror = service_mirror();
        }
        if (page == PAGE_BOOT && valid && !update_dry_run()) {
            if (update_boot_once(choice ? update_alternate() : update_entry()) != SCPI_OK) verify();
        } else if (page == PAGE_RECOVERY) {
            if (!choice) {
                verify();
                if (valid) reason = "Application verified";
                result = reason;
            } else if (choice == 1) {
                result = intact((const uint8_t *)SLOT_A_BASE) ? "Internal BIOS verified" : "Internal BIOS CRC failed";
            } else if (!update_dry_run()) handoff_jump(0x08000000, MAILBOX_LOADER);
        }
    }
}

void bios_poll(uint32_t now, bool link_idle) {
    static uint32_t progress;
    static bool was_busy, trial;
#ifdef BIOS_DISK
    if (drop_active && last_eject != drop_ejected) {
        last_eject = drop_ejected;
        dirty = true;
    }
#endif
    if (patch_poll()) dirty = true;
    static uint32_t probe_time;
    bool recovered = false;
    if (link_idle && now - probe_time >= 500U) {
        probe_time = now;
#ifdef BIOS_DISK
        if (!drop_active)
#endif
            recovered = fpga_read(FPGA_READY) == 1 && service_reprobe();
    }
    if (service_trial()) {
        if (recovered) trial = false;
#ifdef BIOS_PAIR
        if (!link_idle) { armed = false; return; }
        if (!trial) {
            if (fpga_read(FPGA_READY) != 1) return;
            if (!screen) display();
            gfx_fill(0, 0, 320, 240, UI_BG);
            text(14, 35, "BIOS V" STR(LOADER_VERSION) " trial", UI_WHITE);
            text(14, 80, service_disk_ok() ? "PLAY confirms BIOS + USB disk" : "Disk CRC failed. Press BACK", UI_CH1);
            hint("BACK or 60 s idle rolls back");
            lcd_flush();
            trial = true;
            armed = false;
        }
        int key = keys_number(keys_code());
        if (!key) armed = true;
        else if (armed) {
            armed = false;
            if (key == KEY_BACK) handoff_jump(0x08000000, MAILBOX_LOADER);
            if (key == KEY_PLAY) service_keep();
        }
#else
        trial = true;
        armed = false;
#endif
        return;
    }
    if (update_run_requested()) return;
    struct update_progress p;
    update_progress(&p);
    bool busy = service_busy() || update_receiving();
    if (!busy && link_idle && previous == p.state) {
        if (recovered && !valid && update_stock()) {
            verify();
            if (valid) reason = "Application verified";
        }
        // SCPI validation and the panel must agree without a second full FPGA scan.
        const char *error;
        if (update_stock_result(&error) && update_stock() && (valid != !error || (error && reason != error))) {
            valid = !error;
            reason = error ? error : "Application verified";
            dirty = true;
        }
    }
    if (recovered && page == PAGE_INFO) { mirror = service_mirror(); dirty = true; }
    if ((busy && !patch_report()->running) || previous != p.state) {
        patch_page = false;
        confirm_reload = PATCH_NONE;
    }
    int key = keys_number(keys_code());
    if (!key) armed = true;
    else if (busy) armed = false;  // never queue a launch across an update
    else if (armed && link_idle) {
        armed = false;
        if (!was_busy && previous == p.state) {
            if (screen) input(key);
            else if (key == KEY_F1 && fpga_read(FPGA_READY) != 1) update_boot_once(update_entry());
        }
    }
    if (!link_idle || update_run_requested()) return;
    busy = service_busy() || update_receiving();  // a key can start a scan
    if (!screen) {
        if (busy || fpga_read(FPGA_READY) != 1) return;
        display();
    }
    if (!busy && (trial || previous != p.state || (was_busy && !patch_page))) {
        if (trial) reason = "BIOS confirmed";
        trial = false;
        verify();
        result = NULL;
        if (previous != p.state && p.state == UPDATE_FAILED) { page = PAGE_RECOVERY; result = p.reason; }
        if (previous != p.state && p.state == UPDATE_DONE && valid) { page = PAGE_BOOT; reason = "Transfer complete"; }
        if (page == PAGE_INFO) mirror = service_mirror();
    }
    uint32_t n = update_receiving() ? p.received : service_received();
    uint32_t total = update_receiving() ? p.length : n ? BIOS_PAYLOAD : 0;
    uint32_t bar = total ? n*292/total : 0;
    if (busy != was_busy || previous != p.state || bar != progress || configured != usb_configured()) dirty = true;
    was_busy = busy;
    previous = p.state;
    configured = usb_configured();
    progress = bar;
    if (dirty && now-last_draw >= 75) {
        draw(&p, n, total);
        lcd_flush();
        last_draw = now;
        dirty = false;
    }
}
