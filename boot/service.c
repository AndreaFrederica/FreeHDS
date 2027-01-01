#include "board.h"
#include "fpgaflash.h"
#include "gwinstall.h"
#include "handoff.h"
#include "loader/update.h"
#include "recovery.h"
#include "scpi.h"
#include "spi1_hw.h"
#include <string.h>
static struct storage store = {.internal = (const uint8_t *)SLOT_A_BASE};
static bool trial;
static bool available, receiving, pending;
static uint32_t offset, stamp;
#ifdef UBL_SPI1_AB
static uint32_t destination;
// Read only. Never call inactive_slot() for a status query: it can seed slot A.
const char *service_mirror(void) {
    struct ubl_txn_snapshot j;
    if (!available || service_busy() || update_receiving() || !ubl_txn_load(&store.io, &j)) return "Unavailable";
    if (!j.valid || j.record.type == UBL_IMAGE_NONE) return "No active record";
    if (j.record.state != UBL_TXN_NORMAL || j.record.type != UBL_IMAGE_LOADER) return "Unconfirmed";
    return j.record.target == EXT_A ? "Slot A" : j.record.target == EXT_B ? "Slot B" : "Unknown";
}
bool service_trial(void) { return trial; }
uint32_t service_received(void) { return pending ? SLOT_BYTES : receiving ? offset : 0; }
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
        for (unsigned a = JOURNAL_A; a < RESERVE_END; a += 256) {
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
static int put(const scpi_req_t *r, scpi_out_t *out) {
    const char *p = r->params;
    char t[12];
    long pos;
    uint8_t buf[64];
    if (!receiving || !scpi_param_next(&p, t, sizeof t) || !scpi_param_long(t, &pos) || pos < 0 ||
        (uint32_t)pos >= SLOT_BYTES || pos % 64 || strlen(p) != 128)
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
        uint32_t a = destination + offset;
        if ((!(offset % 4096) && !store.io.erase(NULL, a, 4096)) || !store.io.program(NULL, a, buf, 64)) {
            receiving = false;
            return SCPI_ERR_EXEC;
        }
        offset += 64;
        stamp = board_millis();
    }
    scpi_out_int(out, offset);
    return SCPI_OK;
}
static int end(const scpi_req_t *r, scpi_out_t *out) {
    (void)r;
    if (!receiving || offset != SLOT_BYTES)
        return SCPI_ERR_EXEC;
    receiving = false;
    if (!prepare(&store))
        return SCPI_ERR_EXEC;
    pending = true;
    stamp = board_millis();
    scpi_out_str(out, "OK");
    return SCPI_OK;
}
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
static int accept(const scpi_req_t *r, scpi_out_t *out) {
    (void)r;
    if (!trial || !available || !confirm(&store))
        return SCPI_ERR_EXEC;
    trial = false;
    MAILBOX[2] = 0;
    scpi_out_str(out, "OK");
    return SCPI_OK;
}
static const scpi_cmd_t commands[] = {{":UBL:PROBE", NULL, probe, NULL}, {":UBL:CONFIRM", NULL, accept, NULL},
                                      {":UBL:INFO", NULL, info, NULL},   {":UBL:START", start, NULL, NULL},
                                      {":UBL:PUT", NULL, put, NULL},     {":UBL:END", NULL, end, NULL},
                                      {":UBL:GOLD", golden, NULL, NULL}, {":UBL:FPGA", NULL, status, NULL}};
void service_init(bool usb_ok) {
    available = usb_ok && nor_open(&store);
    ff_init(&spi1_hw_bus, spi1_hw_hold);
    SCPI_REGISTER(commands);
    if (MAILBOX[2] == 0x55424c54 && MAILBOX[3] == ~MAILBOX[2]) {
        trial = true;
        stamp = board_millis();
    }
}
void service_poll(void) {
    if (trial && board_millis() - stamp > 15000)
        handoff_jump(0x08000000, MAILBOX_LOADER);
    ff_poll();
    if (receiving && board_millis() - stamp > 30000)
        receiving = false;
    if (pending && board_millis() - stamp > 500)
        handoff_jump(0x08000000, MAILBOX_LOADER);
}
