#include "board.h"
#ifdef UBL_BOOT_STATE
#include "boot_state.h"
#endif
#include "fpgaflash.h"
#include "gwinstall.h"
#include "handoff.h"
#include "loader/update.h"
#include "recovery.h"
#include "scpi.h"
#include "spi1_hw.h"
#include <string.h>
#ifdef BIOS_DISK
#include "loader/drop.h"
#include "crc32.h"
#else
#define BIOS_PAYLOAD SLOT_BYTES
#endif
static struct storage store = {.internal = (const uint8_t *)SLOT_A_BASE};
static bool trial;
static bool available, receiving, pending;
static uint32_t offset, stamp;
#ifdef UBL_SPI1_AB
static uint32_t destination;
static bool usb_ready;
// Retry only a failed initial probe. Leave active jobs and the journal alone.
bool service_reprobe(void) {
    if (!usb_ready || available || receiving || pending || update_receiving() || ff_active()) return false;
    available = nor_open(&store);
    return available;
}
#ifdef BIOS_PAIR
static uint32_t disk_for(uint32_t slot) {
    return slot == EXT_A ? DISK_A : slot == EXT_B ? DISK_B : 0;
}

// Stage 0 already switches the journal target atomically. Use that same decision for the disk.
static uint32_t current_slot(void) {
    struct ubl_txn_snapshot j;
    if (!available || !ubl_txn_load(&store.io, &j)) return 0;
    if (!j.valid || j.record.type == UBL_IMAGE_NONE) return trial ? 0 : EXT_A;
    uint32_t sum;
    memcpy(&sum, store.internal + SLOT_IMAGE_MAX, 4);
    if (j.record.type != UBL_IMAGE_LOADER || j.record.image_crc != sum ||
        j.record.state != (trial ? UBL_TXN_TRYING : UBL_TXN_NORMAL)) return 0;
    return disk_for(j.record.target) ? j.record.target : 0;
}
uint32_t service_disk_address(void) { return disk_for(current_slot()); }

static bool disk_ok(uint32_t slot, uint32_t expected) {
    uint32_t addr = disk_for(slot), sum = 0;
    uint8_t block[256];
    if (!addr) return false;
    for (unsigned i = 0; i < DROP_BYTES; i += sizeof block) {
        if (!store.io.read(NULL, addr + i, block, sizeof block)) return false;
        sum = crc32(sum, block, sizeof block);
    }
    return sum == expected;
}
bool service_disk_ok(void) {
    uint32_t sum;
    memcpy(&sum, store.internal + 264, 4);
    return disk_ok(current_slot(), sum);
}
#endif
// Read only. Never call inactive_slot() for a status query: it can seed slot A.
const char *service_mirror(void) {
    struct ubl_txn_snapshot j;
    if (!available || service_busy() || update_receiving() || !ubl_txn_load(&store.io, &j)) return "Unavailable";
    if (!j.valid || j.record.type == UBL_IMAGE_NONE) return "No active record";
    if (j.record.state != UBL_TXN_NORMAL || j.record.type != UBL_IMAGE_LOADER) return "Unconfirmed";
    return j.record.target == EXT_A ? "Slot A" : j.record.target == EXT_B ? "Slot B" : "Unknown";
}
bool service_trial(void) { return trial; }
uint32_t service_received(void) { return pending ? BIOS_PAYLOAD : receiving ? offset : 0; }
#else
#define destination NEW_IMAGE
#endif
bool service_busy(void) { return trial || receiving || pending || ff_active(); }
static int start(const scpi_req_t *r) {
    (void)r;
    struct ubl_txn_snapshot j;
    if (update_dry_run() || !available || update_receiving() || service_busy() || !ubl_txn_load(&store.io, &j))
        return SCPI_ERR_EXEC;
    if (!j.valid) {
        uint8_t buf[256];
        for (unsigned a = JOURNAL_A; a <
#if UBL_PROFILE == 4 && defined(BIOS_PAIR)
             DISK_END;
#else
             RESERVE_END;
#endif
             a += 256) {
            if (!store.io.read(NULL, a, buf, 256))
                return SCPI_ERR_EXEC;
            for (unsigned i = 0; i < 256; i++)
                if (buf[i] != 255)
                    return SCPI_ERR_EXEC;
        }
        struct ubl_record normal = {.sequence = 1};
        if (!ubl_txn_store(&store.io, &normal))
            return SCPI_ERR_EXEC;
    } else if (j.record.state != UBL_TXN_NORMAL)
        return SCPI_ERR_EXEC;
#ifdef UBL_SPI1_AB
    if (update_run_requested()) return SCPI_ERR_EXEC;
    destination = inactive_slot(&store);
    if (!destination) return SCPI_ERR_EXEC;
#endif
    offset = 0;
    stamp = board_millis();
    receiving = true;
    return SCPI_OK;
}
static bool append_page(const uint8_t *buf, unsigned n) {
    uint32_t a = destination + offset;
#ifdef BIOS_PAIR
    if (offset >= SLOT_BYTES) a = disk_for(destination) + (offset - SLOT_BYTES);
#endif
    if (offset > BIOS_PAYLOAD || n > BIOS_PAYLOAD - offset ||
        (!(offset % 4096) && !store.io.erase(NULL, a, 4096)) || !store.io.program(NULL, a, buf, n)) {
        receiving = false;
        return false;
    }
    offset += n;
    stamp = board_millis();
    return true;
}

static int put(const scpi_req_t *r, scpi_out_t *out) {
    const char *p = r->params;
    char t[12];
    long pos;
    uint8_t buf[64];
    if (!receiving || !scpi_param_next(&p, t, sizeof t) || !scpi_param_long(t, &pos) || pos < 0 ||
        (uint32_t)pos >= BIOS_PAYLOAD || pos % 64 || strlen(p) != 128)
        return SCPI_ERR_EXEC;
    if ((uint32_t)pos == offset) {
        for (unsigned i = 0; i < 128; i++) {
            const char *digits = "0123456789ABCDEF", *q = strchr(digits, p[i]);
            if (!q)
                return SCPI_ERR_EXEC;
            unsigned x = q - digits;
            if (i % 2)
                buf[i / 2] |= x;
            else
                buf[i / 2] = x << 4;
        }
        if (!append_page(buf, sizeof buf)) return SCPI_ERR_EXEC;
    }
    scpi_out_int(out, offset);
    return SCPI_OK;
}
static int end(const scpi_req_t *r, scpi_out_t *out) {
    (void)r;
    if (!receiving || offset != BIOS_PAYLOAD)
        return SCPI_ERR_EXEC;
    receiving = false;
#ifdef BIOS_PAIR
    uint32_t expected;
    if (!store.io.read(NULL, destination + 264, &expected, sizeof expected) || !disk_ok(destination, expected))
        return SCPI_ERR_EXEC;

#endif
    if (!prepare(&store))
        return SCPI_ERR_EXEC;
    pending = true;
    stamp = board_millis();
    scpi_out_str(out, "OK");
    return SCPI_OK;
}
#ifdef BIOS_DISK
#include "loader/drop.h"
// Feed the already verified file to the same inactive-slot transaction as WinUSB.
bool drop_loader(void) {
    if (start(NULL) != SCPI_OK) return false;
    while (offset < BIOS_PAYLOAD) {
        if (!drop_next()) goto failed;
        for (unsigned i = 0; i < 512 && offset < BIOS_PAYLOAD; i += 256)
            if (!append_page(drop_window() + DROP_BUFFER + i, 256)) goto failed;
    }
    char reply[8];
    scpi_out_t out = {.buf = reply, .cap = sizeof reply};
    return end(NULL, &out) == SCPI_OK;
failed:
    receiving = false;
    return false;
}
#endif
static int info(const scpi_req_t *r, scpi_out_t *out) {
    (void)r;
    scpi_out_int(out, UBL_PROFILE);
    scpi_out_str(out, ",");
    uint32_t version;
    memcpy(&version, store.internal + LOADER_TAG_OFF + 4, sizeof version);
    scpi_out_int(out, version);
    scpi_out_str(out, ",");
    scpi_out_int(out, available);
    scpi_out_str(out, ",");
    scpi_out_int(out, trial);
    return SCPI_OK;
}
static int golden(const scpi_req_t *r) {
    (void)r;
    return !update_dry_run() && !service_busy() && !update_receiving() && ff_jedec() == FF_JEDEC &&
                   ff_restore(GWI_STOCK_CRC)
               ? SCPI_OK
               : SCPI_ERR_EXEC;
}
static int probe(const scpi_req_t *r, scpi_out_t *out) {
    (void)r;
    if (service_busy() || update_receiving())
        return SCPI_ERR_EXEC;
    uint32_t id = ff_jedec();
    scpi_out_int(out, id);
    if (id == FF_JEDEC)
        ff_crc(FF_GOLDEN, FF_SLOT);
    return SCPI_OK;
}
static int status(const scpi_req_t *r, scpi_out_t *out) {
    (void)r;
    struct ff_status st;
    ff_status(&st);
    scpi_out_int(out, st.state);
    scpi_out_str(out, ",");
    scpi_out_int(out, st.job);
    scpi_out_str(out, ",");
    scpi_out_int(out, st.crc == GWI_STOCK_CRC && st.state == FF_DONE && st.job == FF_CRC);
    return SCPI_OK;
}
bool service_keep(void) {
    if (!trial || !available || receiving) return false;
#ifdef BIOS_PAIR
    if (!service_disk_ok()) return false;
#endif
    if (!confirm(&store)) return false;
#ifdef UBL_BOOT_STATE
    boot_confirmed(*(const uint32_t *)(SLOT_A_BASE + SLOT_IMAGE_MAX));
#endif
    trial = false;
    MAILBOX[2] = 0;
    return true;
}
static int accept(const scpi_req_t *r, scpi_out_t *out) {
    (void)r;
    if (!service_keep()) return SCPI_ERR_EXEC;
    scpi_out_str(out, "OK");
    return SCPI_OK;
}
static const scpi_cmd_t commands[] = {

                                      {":UBL:PROBE", NULL, probe, NULL}, {":UBL:CONFIRM", NULL, accept, NULL},
                                      {":UBL:INFO", NULL, info, NULL},   {":UBL:START", start, NULL, NULL},
                                      {":UBL:PUT", NULL, put, NULL},     {":UBL:END", NULL, end, NULL},
                                      {":UBL:GOLD", golden, NULL, NULL}, {":UBL:FPGA", NULL, status, NULL}};
void service_init(bool usb_ok, bool storage_ready) {
#ifdef UBL_SPI1_AB
    usb_ready = usb_ok;
#endif
    available = usb_ok && storage_ready && nor_open(&store);
    ff_init(&spi1_hw_bus, spi1_hw_hold);
    SCPI_REGISTER(commands);
    if (MAILBOX[2] == 0x55424c54 && MAILBOX[3] == ~MAILBOX[2]) {
        trial = true;
        stamp = board_millis();
    }
}
void service_poll(void) {
#ifdef BIOS_PAIR
    if (trial && board_millis() - stamp > 60000)
#else
    if (trial && board_millis() - stamp > 15000)
#endif
        handoff_jump(0x08000000, MAILBOX_LOADER);
    ff_poll();
    if (receiving && board_millis() - stamp > 30000)
        receiving = false;
    if (pending && board_millis() - stamp > 500)
        handoff_jump(0x08000000, MAILBOX_LOADER);
}
