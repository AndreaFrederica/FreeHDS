#include "dflash_report.h"

#include "dataflash.h"
#include "textwin.h"

// "v<version>:<length>:<CRC-32 of the payload>" of the newest valid record, or "none"
struct rec_sum {
    bool any;
    uint16_t ver, len;
    uint32_t crc;
};

static void record(struct tw *r, const struct rec_sum *q) {
    if (!q->any) {
        tw_str(r, "none");
        return;
    }
    tw_str(r, "v");
    tw_u(r, q->ver);
    tw_str(r, ":");
    tw_u(r, q->len);
    tw_str(r, ":");
    tw_hex(r, q->crc, 8);
}

static void pair(struct tw *r, uint32_t a, uint32_t b) {
    tw_u(r, a);
    tw_str(r, "/");
    tw_u(r, b);
}

size_t dflash_report(char *buf, size_t cap, const char *store, uint32_t sck_hz) {
    if (cap < REPORT_MIN) return 0;
    df_status();  // allowed while an erase runs
    const struct df_info *i = df_info();
    struct rec_sum q = {false, 0, 0, 0};
    if (i->state == DF_READY) q.any = slog_newest_sum(df_ring(), &q.ver, &q.len, &q.crc);
    struct tw r;
    tw_init(&r, (uint8_t *)buf, 0, cap - 1);
    tw_str(&r, "jedec=");
    for (int k = 0; k < 3; k++) tw_hex(&r, i->jedec[k], 2);
    tw_str(&r, ",state=");
    tw_str(&r, df_state_name(i->state));
    tw_str(&r, ",sr=");
    tw_hex(&r, i->sr1, 2);
    tw_str(&r, "/");
    tw_hex(&r, i->sr2, 2);
    tw_str(&r, ",store=");
    tw_str(&r, store);
    tw_str(&r, ",sck=");
    tw_u(&r, sck_hz);
    tw_str(&r, ",prog_us=");
    pair(&r, i->last_prog_us, i->max_prog_us);
    tw_str(&r, ",erase_us=");
    pair(&r, i->last_erase_us, i->max_erase_us);
    tw_str(&r, ",progs=");
    tw_u(&r, i->progs);
    tw_str(&r, ",erases=");
    tw_u(&r, i->erases);
    tw_str(&r, ",errors=");
    tw_u(&r, i->errors);
    tw_str(&r, ",refused=");
    tw_u(&r, i->refused);
    tw_str(&r, ",ring=");
    record(&r, &q);
    return tw_finish_string(&r);
}
