#include "update.h"
#ifdef UBL_PROFILE
#include "recovery.h"
#endif

#include <string.h>

#include "boardmap.h"
#include "crc32.h"
#include "flash.h"
#include "layout.h"

static enum { IDLE, RECEIVING, DONE, FAILED } state;
static const char *reason;  // why the loader stayed, or why the last job failed
static uint32_t length, crc, received;
// Bytes [base, received) of the image wait in win; base is a page boundary. Flash is touched only by sync().
static uint32_t base;
static uint8_t win[UPDATE_WINDOW];
static uint8_t chunk[UPDATE_PUT_MAX];
static bool run_requested;
static uint32_t lines, lines_seen, line_ms;  // update lines taken; update_poll's view of them and when they last moved
// The migration image's rehearsal (mailbox MAILBOX_LOADER_DRY): every check runs, nothing is erased or programmed
static bool dry;
static uint32_t dry_crc;  // CRC-32 of the bytes "written" so far
static uint8_t dry_head[8];  // the image's vector words
static struct app_tag dry_tag;  // and what it has at APP_TAG_OFF

_Static_assert(UPDATE_WINDOW % FLASH_PAGE == 0, "the window holds whole pages");
_Static_assert(UPDATE_DATA_MAX <= UPDATE_PUT_MAX, "chunk holds either form");

bool update_receiving(void) { return state == RECEIVING; }

// The image's vectors and its tag (lead.c) fit the place it lies in. Images up to 0.24 carry no tag: right on a 512 KB
// board, as is app.bin with its lead page (no tag at that place either); a 1 MB board takes only what is linked for it
static bool vectors_ok(uint32_t len) { return update_vectors_ok(boardmap()->app_base, boardmap()->app_base + len); }
#ifdef UBL_SPI1_AB
// The first page stands in for the V3 stage 0 on a software return to Loader.
// It deliberately has no OSS0 tag: upstream must never manage internal A/B slots.
#define V3_BRIDGE 0x33425255U
#define V3_LEAD 0x0800D000U
#define V3_CODE 0x0800D800U
#define OWON_COMMIT 0x384e574fU
static uint32_t requested, unit_crc;
static bool importing_stock;
static const char *stock_check_error;
static bool stock_result_pending;
bool update_stock_result(const char **error) {
    if (!stock_result_pending) return false;
    stock_result_pending = false;
    *error = stock_check_error;
    return true;
}

const char *update_stock_name(void) {
    uint32_t id;
    memcpy(&id, update_flash(COMMIT_PAGE + 4), sizeof id);
    return id == OPENHDS_CRC ? "OPENHDS30469525" : id == OWON882_CRC ? "OWON882" : "OWON864";
}
void update_launch_failed(const char *why) {
    requested = 0;
    run_requested = false;
    state = IDLE;
    reason = why;
}
bool update_stock(void) {
    uint32_t marker;
    memcpy(&marker, update_flash(COMMIT_PAGE), 4);
    return marker == OWON_COMMIT;
}
static bool bridge(const void *tag) {
    struct app_tag t;
    memcpy(&t, tag, sizeof t);
    return UBL_PROFILE != 4 && t.magic == V3_BRIDGE && t.link == V3_CODE;
}
static bool upstream(void) { return bridge(update_flash(APP_LINK_BASE + APP_TAG_OFF)); }
uint32_t update_entry(void) {
    if (update_stock() || !upstream()) return APP_LINK_BASE;
    return requested == V3_LEAD ? V3_LEAD : V3_CODE;
}
static uint32_t word_at(uint32_t addr) {
    uint32_t value;
    memcpy(&value, update_flash(addr), sizeof value);
    return value;
}
static bool upstream_ok(uint32_t len) {
    if (len < 4096 + 266 || len > 0x0806C800U - APP_LINK_BASE) return false;
    uint32_t pc = word_at(V3_CODE + 4);
    return word_at(APP_LINK_BASE + 4) == APP_LINK_BASE + 265 &&
           word_at(APP_LINK_BASE + 264) == 0x68004801 && word_at(APP_LINK_BASE + 268) == 0xbf004700 &&
           word_at(APP_LINK_BASE + 272) == 0x08000004 && word_at(APP_LINK_BASE + 0x7f0) == 0xffffffff &&
           word_at(V3_LEAD + 0x7f0) == 0xffffffff && word_at(V3_LEAD) == MAILBOX_ADDR &&
           word_at(V3_LEAD + 4) == pc && word_at(V3_LEAD + 16) == LEAD_TAG_MAGIC &&
           word_at(V3_LEAD + 20) == LEAD_VERSION && word_at(V3_LEAD + 24) == V3_CODE &&
           word_at(V3_CODE) == MAILBOX_ADDR && pc >= V3_CODE + 264 && (pc & 1) && pc < APP_LINK_BASE + len &&
           word_at(V3_CODE + APP_TAG_OFF) == 0x4F534154 && word_at(V3_CODE + APP_TAG_OFF + 4) == V3_CODE;
}
#endif
static bool linked_here(const void *tag) {
    struct app_tag t;
    memcpy(&t, tag, sizeof t);
#ifdef UBL_SPI1_AB
    if (bridge(tag)) return true;
#endif
    return t.magic == APP_TAG_MAGIC ? t.link == boardmap()->app_base :
#ifdef UBL_PROFILE
        false;
#else
        !boardmap()->is_1m;
#endif
}
static bool tag_ok(uint32_t len) {
#ifdef UBL_SPI1_AB
    if (upstream()) return upstream_ok(len);
#else
    (void)len;
#endif
    return linked_here(update_flash(boardmap()->app_base + APP_TAG_OFF));
}

// The rehearsal's copy of what a real update reads back from the image's first page, N bytes of it in win
static void dry_first(size_t n) {
    memcpy(dry_head, win, n < sizeof dry_head ? n : sizeof dry_head);
    memset(&dry_tag, 0xFF, sizeof dry_tag);
    if (n >= APP_TAG_OFF + sizeof dry_tag) memcpy(&dry_tag, win + APP_TAG_OFF, sizeof dry_tag);
}

static int fail(const char *why);

void update_poll(uint32_t now_ms) {
    if (lines != lines_seen) {
        lines_seen = lines;
        line_ms = now_ms;
    } else if (state == RECEIVING && now_ms - line_ms >= UPDATE_STALL_MS) {
        fail("no data for 30 s");
    }
}
bool update_run_requested(void) { return run_requested; }
void update_set_dry_run(bool on) { dry = on; }
bool update_dry_run(void) { return dry; }

void update_progress(struct update_progress *p) {
    p->state = (enum update_state)state;  // the same order
    p->received = received;
    p->length = length;
    p->reason = reason ? reason : "";
}

bool update_image_ok(const char **why) {
    struct commit c;
    memcpy(&c, update_flash(COMMIT_PAGE), sizeof c);
#ifdef UBL_SPI1_AB
    if (c.magic == OWON_COMMIT) {
        bool ok = stock_ready();
        stock_check_error = ok ? NULL : stock_reason();
        stock_result_pending = true;
        if (!ok) *why = stock_check_error;
        return ok;
    }
#endif
    if (c.magic != COMMIT_MAGIC || c.check != ~(c.magic ^ c.length ^ c.crc)) *why = "no committed image";
    else if (c.length < 8U || c.length > boardmap()->app_max) *why = "bad image length";
#ifdef UBL_PROFILE
    else if (c.length < 266 || *(const uint32_t *)update_flash(boardmap()->app_base) != MAILBOX_ADDR ||
             *(const uint32_t *)update_flash(boardmap()->app_base + 4) < boardmap()->app_base + 264)
        *why = "invalid UBL header";
#endif
    else if (!vectors_ok(c.length)) *why = "bad vector table";
    else if (!tag_ok(c.length)) *why = "an image for another board";
    else if (crc32(0, update_flash(boardmap()->app_base), c.length) != c.crc) *why = "image CRC mismatch";
    else return true;
    return false;
}

static int fail(const char *why) {
    state = FAILED;
    reason = why;
    return SCPI_ERR_EXEC;
}

static unsigned hexdigit(char c) {  // 16 if not a hex digit
    return c >= '0' && c <= '9' ? (unsigned)(c - '0') : c >= 'a' && c <= 'f' ? (unsigned)(c - 'a' + 10)
         : c >= 'A' && c <= 'F' ? (unsigned)(c - 'A' + 10) : 16U;
}

static bool parse_hex(const char *s, uint32_t *v) {
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    uint32_t r = 0;
    int n = 0;
    for (; *s; s++, n++) {
        unsigned d = hexdigit(*s);
        if (d > 15U || n == 8) return false;
        r = r << 4 | d;
    }
    *v = r;
    return n > 0;
}

static unsigned b64val(char c) {  // RFC 4648 alphabet; 64 if not one
    return c >= 'A' && c <= 'Z' ? (unsigned)(c - 'A') : c >= 'a' && c <= 'z' ? (unsigned)(c - 'a' + 26)
         : c >= '0' && c <= '9' ? (unsigned)(c - '0' + 52) : c == '+' ? 62U : c == '/' ? 63U : 64U;
}

// n characters, no '=' padding (a length of 1 mod 4 and leftover bits are damage) -> bytes in out, or 0
static size_t b64_decode(const char *s, size_t n, uint8_t *out, size_t cap) {
    if (n == 0 || n % 4U == 1U) return 0;
    size_t o = 0;
    uint32_t acc = 0;
    unsigned bits = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned v = b64val(s[i]);
        if (v > 63U) return 0;
        acc = acc << 6 | v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (o == cap) return 0;
            out[o++] = (uint8_t)(acc >> bits);
            acc &= (1U << bits) - 1U;
        }
    }
    return acc ? 0 : o;
}

// The pages of win that are complete: erased, programmed, compared. The CPU stalls in each erase, so the host
// must have nothing in flight (it waits for the reply of the line that asked).
#ifdef UBL_PROFILE
static bool first_page_ok(void) {
    uint32_t sp, pc;
    memcpy(&sp, win, 4);
    memcpy(&pc, win + 4, 4);
#ifdef UBL_SPI1_AB
    if (importing_stock)
        return !dry && stock_vectors(crc, sp, pc) && length == APP_LINK_END - APP_LINK_BASE &&
               flash_erase_page(COMMIT_PAGE);
#endif
    return sp == MAILBOX_ADDR && (pc & 1U) && pc >= APP_LINK_BASE + 264 && pc < APP_LINK_BASE + length &&
           linked_here(win + APP_TAG_OFF) && (dry || flash_erase_page(COMMIT_PAGE));
}
#endif
static bool sync(void) {
    uint32_t whole = (received - base) / FLASH_PAGE * FLASH_PAGE;
#ifdef UBL_PROFILE
    if (!base && whole && !first_page_ok()) return false;
#endif
    for (uint32_t i = 0; i < whole; i += FLASH_PAGE) {
        if (dry) {
            if (base + i == 0) dry_first(FLASH_PAGE);
            dry_crc = crc32(dry_crc, win + i, FLASH_PAGE);
            continue;
        }
        update_feed();
        bool ok = flash_erase_page(boardmap()->app_base + base + i);
        update_feed();
        if (!ok || !flash_program(boardmap()->app_base + base + i, win + i, FLASH_PAGE)) return false;
    }
    memmove(win, win + whole, received - base - whole);
    base += whole;
    return true;
}

// The last, partial page
static bool flush_tail(void) {
    uint32_t n = received - base;  // below FLASH_PAGE after sync()
    if (n == 0) return true;
#ifdef UBL_PROFILE
    if (!base && !first_page_ok()) return false;
#endif
    if (dry) {
        if (base == 0) dry_first(n);
        dry_crc = crc32(dry_crc, win, n);
        return true;
    }
    if (n % 2U) win[n++] = 0xFF;
    update_feed();
    bool ok = flash_erase_page(boardmap()->app_base + base);
    update_feed();
    return ok && flash_program(boardmap()->app_base + base, win, n);
}

// :LOADer:BEGin <length>,<crc32 hex>: the commit goes first, so a cut-short update leaves the loader in charge
static int s_begin(const scpi_req_t *req) {
    const char *p = req->params;
    char tok[16];
    long n;
    uint32_t c;
    if (!scpi_param_next(&p, tok, sizeof tok) || !scpi_param_long(tok, &n)) return SCPI_ERR_MISSING_PARAM;
    if (!scpi_param_next(&p, tok, sizeof tok) || !parse_hex(tok, &c)) return SCPI_ERR_MISSING_PARAM;
    if (n < 8 || (unsigned long)n > boardmap()->app_max) return SCPI_ERR_ILLEGAL_VALUE;
    update_feed();
#ifdef UBL_PROFILE
    if (service_busy() || n < 266) return SCPI_ERR_EXEC;
#else
    if (!dry && !flash_erase_page(COMMIT_PAGE)) return fail("commit page erase failed");
#endif
#ifdef UBL_SPI1_AB
    if (run_requested) return SCPI_ERR_EXEC;
    importing_stock = false;
#endif
    dry_crc = 0;
    length = (uint32_t)n;
    crc = c;
    received = base = 0;
    run_requested = false;
    lines++;
    state = RECEIVING;
    reason = "receiving";
    return SCPI_OK;
}

enum form { HEX_PLAIN, HEX_CRC, B64_CRC };

// "<offset>,<data>" plus ",<crc32 hex>" of the bytes unless HEX_PLAIN: their count, decoded into chunk, or 0 for
// a damaged line. Nothing is stored yet.
static size_t decode(const char *p, enum form form, uint32_t *off) {
    const char *data = strchr(p, ','), *end;
    char tok[12];
    long v;
    if (!data || (size_t)(data - p) >= sizeof tok) return 0;
    memcpy(tok, p, (size_t)(data - p));
    tok[data - p] = '\0';
    if (!scpi_param_long(tok, &v) || v < 0) return 0;
    data++;
    uint32_t want = 0;
    if (form == HEX_PLAIN) end = data + strlen(data);
    else if (!(end = strrchr(data, ',')) || !parse_hex(end + 1, &want)) return 0;
    size_t digits = (size_t)(end - data), n;
    if (form == B64_CRC) {
        n = b64_decode(data, digits, chunk, sizeof chunk);
        if (n == 0) return 0;
    } else {
        if (digits == 0 || digits % 2U || digits > 2U * UPDATE_DATA_MAX) return 0;
        for (size_t i = 0; i < digits; i += 2) {
            unsigned hi = hexdigit(data[i]), lo = hexdigit(data[i + 1]);
            if (hi > 15U || lo > 15U) return 0;
            chunk[i / 2] = (uint8_t)(hi << 4 | lo);
        }
        n = digits / 2U;
    }
    if (form != HEX_PLAIN && crc32(0, chunk, n) != want) return 0;
    *off = (uint32_t)v;
    return n;
}

// n bytes of chunk into the window: SCPI_OK, an error (the job failed), or NO_ROOM (the host sent more than
// a window since the last sync: the line is ignored)
#define NO_ROOM 1
static int store(size_t n) {
    if (received + n > length) return fail("data past the announced length");
    if (received - base + n > UPDATE_WINDOW) return NO_ROOM;
    memcpy(win + (received - base), chunk, n);
    received += (uint32_t)n;
    return SCPI_OK;
}

// :LOADer:DATA <offset>,<hex> (USB): in order, at most UPDATE_DATA_MAX bytes a line; any fault ends the job
static int s_data(const scpi_req_t *req) {
    if (state != RECEIVING) return SCPI_ERR_EXEC;
    lines++;
    uint32_t off;
    size_t n = decode(req->params, HEX_PLAIN, &off);
    if (n == 0) return fail("bad data line");
    if (off != received) return fail("data out of order");
    int r = store(n);  // the window is synced after every line, so it has room
    if (r) return r < 0 ? r : fail("window full");
    return sync() ? SCPI_OK : fail("page write failed");
}

// A line of the acknowledged forms: kept when whole and next in order, else ignored. Then the complete pages
// are written (sync), and the reply is the bytes received in order, so the host resends from there.
static int ack_line(const scpi_req_t *req, enum form form, scpi_out_t *out) {
    if (state != RECEIVING) return SCPI_ERR_EXEC;
    lines++;
    uint32_t off;
    size_t n = decode(req->params, form, &off);
    if (n && off == received) {
        int r = store(n);
        if (r < 0) return r;  // failed: the job ended
    }
    if (!sync()) return fail("page write failed");
    scpi_out_int(out, (long)received);
    return SCPI_OK;
}

// :LOADer:DATA? <offset>,<hex>,<crc32 hex> (UART, one line at a time) -> bytes received in order
static int q_data(const scpi_req_t *req, scpi_out_t *out) { return ack_line(req, HEX_CRC, out); }

// :LOADer:PUT? <offset>,<base64>,<crc32 hex> -> the same with base64, and a bare :LOADer:PUT? only syncs
static int q_put(const scpi_req_t *req, scpi_out_t *out) { return ack_line(req, B64_CRC, out); }

// :LOADer:PUT <offset>,<base64>,<crc32 hex>: no reply and no flash write, so a host can send a window of them
// back to back, the last one as PUT?. A damaged, repeated or early line is ignored.
static int s_put(const scpi_req_t *req) {
    if (state != RECEIVING) return SCPI_ERR_EXEC;
    lines++;
    uint32_t off;
    size_t n = decode(req->params, B64_CRC, &off);
    if (n && off == received && store(n) < 0) return SCPI_ERR_EXEC;
    return SCPI_OK;
}

// :LOADer:WINdow? -> <window bytes>,<most bytes in a PUT line>
static int q_window(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_int(out, (long)UPDATE_WINDOW);
    scpi_out_str(out, ",");
    scpi_out_int(out, (long)UPDATE_PUT_MAX);
    return SCPI_OK;
}

// The rehearsal's end: the CRC over what was received, the vectors from its first bytes; nothing is committed
static int end_dry(scpi_out_t *out) {
    uint32_t sp = (uint32_t)(dry_head[0] | dry_head[1] << 8 | dry_head[2] << 16 | (uint32_t)dry_head[3] << 24);
    uint32_t reset = (uint32_t)(dry_head[4] | dry_head[5] << 8 | dry_head[6] << 16 | (uint32_t)dry_head[7] << 24);
    if (dry_crc != crc) return fail("CRC mismatch (rehearsal)");
    if (!(sp > RAM_BASE && sp <= MAILBOX_ADDR && sp % 8U == 0 && (reset & 1U) && reset - 1U >= boardmap()->app_base &&
          reset - 1U < boardmap()->app_base + length)) {
        return fail("not an image linked at APP_BASE");
    }
#ifdef UBL_SPI1_AB
    if (bridge(&dry_tag)) return fail("V3 rehearsal unavailable");
#endif
    if (!linked_here(&dry_tag)) return fail("an image for another board");
    state = DONE;
    reason = "rehearsal done, nothing written";
    scpi_out_str(out, "OK");
    return SCPI_OK;
}

// :LOADer:END?: last page, CRC over the flash, vectors, then the commit record. "OK" or error.
static int q_end(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    if (state != RECEIVING) return SCPI_ERR_EXEC;
    if (received != length) return fail("fewer bytes than announced");
    if (!sync() || !flush_tail()) return fail("page write failed");
    if (dry) return end_dry(out);
    update_feed();
    if (crc32(0, update_flash(boardmap()->app_base), length) != crc) return fail("CRC mismatch after writing");
#ifdef UBL_SPI1_AB
    if (importing_stock) {
        uint32_t token[4] = {OWON_COMMIT, crc, unit_crc, 0};
        token[3] = crc32(0, token, 12);
        if (!stock_platform(unit_crc) || !flash_program(COMMIT_PAGE, token, sizeof token))
            return fail("OWON commit refused");
        state = DONE;
        reason = "OWON committed";
        scpi_out_str(out, "OK");
        return SCPI_OK;
    }
#endif
    if (!vectors_ok(length)) return fail("not an image linked at APP_BASE");
    if (!tag_ok(length)) return fail("an image for another board");
    struct commit c = {COMMIT_MAGIC, length, crc, ~(COMMIT_MAGIC ^ length ^ crc)};
    if (!flash_program(COMMIT_PAGE, &c, sizeof c)) return fail("commit write failed");
    const char *why;
    if (!update_image_ok(&why)) return fail(why);
    state = DONE;
    reason = "image committed";
    scpi_out_str(out, "OK");
    return SCPI_OK;
}

// :LOADer:RUN: start the committed image (after this command's line is done)
#ifdef BIOS_DISK
#include "drop.h"
uint8_t *drop_window(void) { return win; }

// The top half holds FAT metadata while disk mode owns the console.
bool drop_begin(uint32_t size, uint32_t sum, uint32_t audit, bool stock) {
    if (dry || run_requested || update_receiving() || service_busy() || size < 266 || size > boardmap()->app_max)
        return false;
    // Disk import always uses the original payload and full FPGA compatibility check.
    importing_stock = stock;
    if (stock && (size != APP_LINK_END - APP_LINK_BASE || (sum != OWON882_CRC && sum != OPENHDS_CRC) ||
                  !stock_platform(audit))) {
        importing_stock = false;
        return false;
    }
    unit_crc = audit;
    received = base = 0;
    length = size;
    crc = sum;
    state = RECEIVING;
    return true;
}
bool drop_push(const void *p, unsigned n) {
    if (state != RECEIVING || n > 512 || n > length - received) return false;
    memcpy(win + (received - base), p, n);
    received += n;
    return sync();
}
bool drop_finish(void) {
    char reply[8];
    scpi_out_t out = {.buf = reply, .cap = sizeof reply};
    return q_end(NULL, &out) == SCPI_OK;
}
#endif
static int s_run(const scpi_req_t *req) {
    (void)req;
#ifdef UBL_PROFILE
    if (service_busy() || update_receiving()) return SCPI_ERR_EXEC;
#endif
    if (dry) return fail("rehearsal: nothing to start");
    const char *why;
    if (!update_image_ok(&why)) return fail(why);
    run_requested = true;
    return SCPI_OK;
}

// :LOADer:LAYout? -> <main image base, 8 hex digits>,<its most bytes>,<layout number>,<1 in a rehearsal else 0>: where
// this loader puts the image (an older loader answers with an error: layout 1, base 0x08025000)
static int q_layout(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    char hex[9];
    for (int i = 0; i < 8; i++) hex[i] = "0123456789ABCDEF"[(boardmap()->app_base >> (28 - 4 * i)) & 15U];
    hex[8] = 0;
    scpi_out_str(out, hex);
    scpi_out_str(out, ",");
    scpi_out_int(out, (long)boardmap()->app_max);
    scpi_out_str(out, ",");
    scpi_out_int(out, LAYOUT_NUMBER);
    scpi_out_str(out, dry ? ",1" : ",0");
    return SCPI_OK;
}

// :LOADer:STATus? -> IDLE|RECEIVING|DONE|FAILED,<received>,<length>,"<reason>"
static int q_status(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    static const char *const names[] = {"IDLE", "RECEIVING", "DONE", "FAILED"};
    scpi_out_str(out, names[state]);
    scpi_out_str(out, ",");
    scpi_out_int(out, (long)received);
    scpi_out_str(out, ",");
    scpi_out_int(out, (long)length);
    scpi_out_str(out, ",\"");
    scpi_out_str(out, reason ? reason : "");
    scpi_out_str(out, "\"");
    return SCPI_OK;
}

#ifdef UBL_SPI1_AB
// Legacy requests select the audited backup. UPP selects a known V8 APP by its padded CRC.
static int stock_start(const char *params, scpi_out_t *out, bool upp) {
    uint32_t tail, image = OWON_CRC;
    char field[9];
    if (dry || service_busy() || update_receiving() || run_requested || strlen(params) != (upp ? 17U : 8U) ||
        (upp && (params[8] != ',' || !parse_hex(params + 9, &image) ||
                 (image != OWON882_CRC && image != OPENHDS_CRC))) ||
        !scpi_param_next(&params, field, sizeof field) || !parse_hex(field, &tail) || !stock_platform(tail)) {
        scpi_out_str(out, "REFUSED");
        return SCPI_OK;
    }
    length = APP_LINK_END - APP_LINK_BASE;
    crc = image;
    unit_crc = tail;
    importing_stock = true;
    received = base = 0;
    lines++;
    state = RECEIVING;
    reason = "receiving OWON";
    scpi_out_str(out, "OK");
    return SCPI_OK;
}
static int stock_begin(const scpi_req_t *req, scpi_out_t *out) { return stock_start(req->params, out, false); }
static int upp_begin(const scpi_req_t *req, scpi_out_t *out) { return stock_start(req->params, out, true); }
static int bios_info(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    if (service_busy() || update_receiving() || dry) return SCPI_ERR_EXEC;
    const char *why;
    const char *format = !update_image_ok(&why) ? "INVALID" : update_stock() ? update_stock_name() :
                         upstream() ? "UPSTREAM_V3" : "FREEHDS_V4";
    scpi_out_str(out, UBL_PROFILE == 4 ? "HDS272S,VC,SPI1-AB," : "HDS272S,VE,SPI1-AB,");
    scpi_out_str(out, format);
    return SCPI_OK;
}
static int boot_list(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    const char *why;
    if (service_busy() || update_receiving() || dry || !update_image_ok(&why)) return SCPI_ERR_EXEC;
    scpi_out_str(out, !update_stock() && upstream() ? "0800D800,0800D000" : UBL_PROFILE == 4 ? "0800D000" : "0800C800");
    return SCPI_OK;
}
uint32_t update_alternate(void) { return !update_stock() && upstream() ? V3_LEAD : 0; }
static int boot_once(const scpi_req_t *req) {
    uint32_t addr;
    return parse_hex(req->params, &addr) ? update_boot_once(addr) : SCPI_ERR_EXEC;
}
int update_boot_once(uint32_t addr) {
    const char *why;
    if (service_busy() || update_receiving() || dry || run_requested ||
        !update_image_ok(&why)) return SCPI_ERR_EXEC;
    if (!update_stock() && upstream() ? (addr != V3_CODE && addr != V3_LEAD) : addr != APP_LINK_BASE) return SCPI_ERR_ILLEGAL_VALUE;
    requested = addr;
    run_requested = true;
    return SCPI_OK;
}
#endif
static const scpi_cmd_t cmds[] = {
#ifdef UBL_SPI1_AB
    {":UBL:BIOS", NULL, bios_info, NULL},
    {":UBL:UPP", NULL, upp_begin, NULL},
    {":UBL:OWON", NULL, stock_begin, NULL},
    {":UBL:BOOT", boot_once, boot_list, NULL},
#endif
    {":LOADer:BEGin", s_begin, NULL, NULL},
    {":LOADer:DATA", s_data, q_data, NULL},
    {":LOADer:PUT", s_put, q_put, NULL},
    {":LOADer:WINdow", NULL, q_window, NULL},
    {":LOADer:LAYout", NULL, q_layout, NULL},
    {":LOADer:END", NULL, q_end, NULL},
    {":LOADer:RUN", s_run, NULL, NULL},
    {":LOADer:STATus", NULL, q_status, NULL},
};

void update_register(const char *why) {
    reason = why;
    SCPI_REGISTER(cmds);
}
