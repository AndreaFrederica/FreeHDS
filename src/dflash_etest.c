#include "dflash_etest.h"

#include <string.h>

#include "dataflash.h"
#include "hot.h"
#include "textwin.h"

#define PATTERN 256U  // one page programmed
#define PIECE 64U     // bytes read per poll
#define TIMEOUT_US 5000000U

enum phase { P_ERASE1, P_BLANK1, P_PROG, P_READ, P_ERASE2, P_BLANK2, P_END };
enum { S_IDLE, S_RUNNING, S_DONE, S_FAILED };

static struct {
    int state;
    enum phase phase;
    uint32_t at;  // bytes of the sector or pattern checked so far
    uint32_t t0, last;
    bool seen;  // a poll has happened: LAST is valid
    uint32_t erase_us[2], prog_us, polls, max_gap;
    bool verify, blank[2];
    const char *why;
} E;

static uint8_t pat(uint32_t i) { return (uint8_t)(i * 7U + 0x5AU) ^ (uint8_t)(i >> 3); }

static void fail(const char *why) {
    E.state = S_FAILED;
    E.why = why;
}

bool dflash_etest_running(void) { return E.state == S_RUNNING; }

bool dflash_etest_start(void) {
    if (E.state == S_RUNNING) return false;
    memset(&E, 0, sizeof E);
    if (df_info()->state != DF_READY) {
        E.state = S_FAILED;
        E.why = "data flash not ready";
        return false;
    }
    if (df_busy()) {  // the ring's erase: a second one would wait for it
        E.state = S_FAILED;
        E.why = "an erase is running";
        return false;
    }
    E.t0 = df_now_us();
    if (!df_erase_start(DF_TEST_BASE)) {
        E.state = S_FAILED;
        E.why = "erase refused";
        return false;
    }
    E.state = S_RUNNING;
    E.phase = P_ERASE1;
    return true;
}

// A piece of the sector read: false on a byte that is not FF
static bool blank_piece(void) {
    uint8_t b[PIECE];
    df_read(DF_TEST_BASE + E.at, b, sizeof b);
    for (unsigned i = 0; i < sizeof b; i++) {
        if (b[i] != 0xFFU) return false;
    }
    E.at += PIECE;
    return true;
}

static __attribute__((noinline)) void program_and_check(void) {
    uint8_t b[PATTERN];
    for (uint32_t i = 0; i < PATTERN; i++) b[i] = pat(i);
    if (!df_program(DF_TEST_BASE, b, sizeof b)) return fail("program failed");
    E.prog_us = df_info()->last_prog_us;
    df_read(DF_TEST_BASE, b, sizeof b);
    E.verify = true;
    for (uint32_t i = 0; i < PATTERN; i++) E.verify = E.verify && b[i] == pat(i);
    if (!E.verify) return fail("read back differs");
    E.phase = P_ERASE2;
    if (!df_erase_start(DF_TEST_BASE)) fail("second erase refused");
}

static void step(void) {
    uint32_t now = df_now_us();
    if (E.seen && now - E.last > E.max_gap) E.max_gap = now - E.last;
    E.seen = true;
    E.last = now;
    if (now - E.t0 > TIMEOUT_US) return fail("timeout");
    switch (E.phase) {
    case P_ERASE1:
    case P_ERASE2: {
        int k = E.phase == P_ERASE2;
        E.polls++;
        if (df_busy()) return;
        E.erase_us[k] = df_info()->last_erase_us;
        E.at = 0;
        E.phase = k ? P_BLANK2 : P_BLANK1;
        return;
    }
    case P_BLANK1:
    case P_BLANK2: {
        int k = E.phase == P_BLANK2;
        if (!blank_piece()) return fail(k ? "not blank after the second erase" : "not blank after the erase");
        if (E.at < DF_SECTOR) return;
        E.blank[k] = true;
        if (k) {
            E.phase = P_END;
            E.state = S_DONE;
        } else {
            E.phase = P_PROG;
        }
        return;
    }
    case P_PROG: program_and_check(); return;
    default: return;
    }
}

FAST void dflash_etest_poll(void) {
    if (E.state == S_RUNNING) step();
}

size_t dflash_etest_report(char *buf, size_t cap) {
    if (cap < ETEST_REPORT_MIN) return 0;
    static const char *const names[] = {"idle", "running", "done", "failed"};
    struct tw r;
    tw_init(&r, (uint8_t *)buf, 0, cap - 1);
    tw_str(&r, "state=");
    tw_str(&r, names[E.state]);
    if (E.state == S_FAILED) {
        tw_str(&r, ",why=");
        tw_str(&r, E.why);
    }
    tw_str(&r, ",erase_us=");
    tw_u(&r, E.erase_us[0]);
    tw_str(&r, "/");
    tw_u(&r, E.erase_us[1]);
    tw_str(&r, ",prog_us=");
    tw_u(&r, E.prog_us);
    tw_str(&r, ",verify=");
    tw_str(&r, E.verify ? "ok" : E.state == S_IDLE ? "-" : "fail");
    tw_str(&r, ",blank=");
    tw_str(&r, E.blank[0] ? "ok" : "-");
    tw_str(&r, "/");
    tw_str(&r, E.blank[1] ? "ok" : "-");
    tw_str(&r, ",polls=");
    tw_u(&r, E.polls);
    tw_str(&r, ",max_gap_us=");
    tw_u(&r, E.max_gap);
    tw_str(&r, ",loop=");
    tw_str(&r, E.state == S_IDLE ? "-" : E.max_gap <= ETEST_GAP_OK_US ? "ok" : "stalled");
    return tw_finish_string(&r);
}
