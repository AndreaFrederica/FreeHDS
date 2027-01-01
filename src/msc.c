#include "msc.h"
#include "usb_desc.h"

#include <string.h>

#ifdef BIOS_DISK
#define WRITABLE true
#define OUT_SIZE 64U
#else
#define WRITABLE (M.lun != 0)
#define OUT_SIZE USBD_MPS_MSC_OUT
#endif
#define CBW_SIG 0x43425355U  // "USBC"
#define CSW_SIG 0x53425355U  // "USBS"
#define CBW_LEN 31U
#define CSW_LEN 13U
#define STUCK_MS 3000U  // a transfer the host stopped taking is dropped, so the shared buffer is freed

enum { CSW_GOOD = 0, CSW_FAILED = 1, CSW_PHASE = 2 };
enum { K_NONE = 0, K_NOT_READY = 2, K_MEDIUM = 3, K_ILLEGAL = 5, K_ATTENTION = 6, K_PROTECT = 7 };
enum state { S_IDLE, S_CBW, S_RECEIVE, S_DATA, S_CSW, S_DEAD };  // waiting for a block, got one, data to the host, status, reset needed

static struct {
    const struct msc_ops *ops, *drive[2];
    bool (*write)(uint32_t, const uint8_t *);
    volatile uint16_t received;
    unsigned lun;
    uint8_t *buf;
    volatile enum state st;
    uint8_t cbw[CBW_LEN];
    volatile uint16_t in_off, in_len;  // the part of buf the interrupt is sending
    volatile bool csw_ready;
    uint8_t csw[CSW_LEN];
    bool halt_in, halt_out;
    // the command in progress
    uint32_t host_len, sent, to_send;  // the host's length, bytes handed to the interrupt, bytes still to be produced
    uint32_t lba, sectors;             // the next sector of a read and how many follow
    uint32_t tag;
    uint8_t status;
    struct { bool ua; uint8_t sk, asc, ascq; } sense[2];
    uint32_t now, last_cmd, stamp; // main-loop time; last command; last progress
    uint16_t last_off;
} M;

void msc_init(const struct msc_ops *ops, uint8_t *buf) {
    memset(&M, 0, sizeof M);
    M.drive[0] = ops;
    M.buf = buf;
}

void msc_wave_disk(const struct msc_ops *ops, bool (*write)(uint32_t, const uint8_t *)) {
    M.drive[1] = ops;
    M.write = write;
}

void msc_reset(void) {
    M.st = S_IDLE;
    M.in_off = M.in_len = 0;
    M.csw_ready = false;
    M.halt_in = M.halt_out = false;
    memset(M.sense, 0, sizeof M.sense);
}

// --- the endpoints' side ---------------------------------------------------------------------------------------

static void dead(void) {
    M.st = S_DEAD;  // a block that is not valid and meaningful: both pipes stall until reset recovery
    M.halt_in = M.halt_out = true;
}

void msc_out(const uint8_t *pkt, unsigned n) {
    if (M.st == S_RECEIVE) {
        unsigned offset = M.received;
        if (n != OUT_SIZE || offset > MSC_SECTOR - n) { dead(); return; }
        memcpy(M.buf + offset, pkt, n);
        __atomic_signal_fence(__ATOMIC_SEQ_CST);
        M.received = (uint16_t)(offset + n);
        return;
    }
    if (M.st != S_IDLE || M.halt_out) return;
    if (n != CBW_LEN) {
        dead();
        return;
    }
    memcpy(M.cbw, pkt, CBW_LEN);
    M.st = S_CBW;
}

bool msc_wants_out(void) { return !M.halt_out && (M.st == S_IDLE || (M.st == S_RECEIVE && M.received < MSC_SECTOR)); }
bool msc_busy(void) { return M.st != S_IDLE; }
bool msc_halt_in(void) { return M.halt_in; }
bool msc_halt_out(void) { return M.halt_out; }
uint32_t msc_last_activity(void) { return M.last_cmd; }

void msc_halt_cleared(bool in) {
    if (in) M.halt_in = false;
    else M.halt_out = false;
    if (M.st == S_DEAD) return;  // only a reset recovers
}

bool msc_in_ready(void) {
    if (M.halt_in) return false;
    if (M.st == S_DATA) return M.in_off < M.in_len;
    return M.st == S_CSW && M.csw_ready;
}

int msc_in(uint8_t *pkt) {
    if (!msc_in_ready()) return -1;
    if (M.st == S_DATA) {
        unsigned n = M.in_len - M.in_off;
        if (n > 64U) n = 64U;
        memcpy(pkt, M.buf + M.in_off, n);
        M.in_off = (uint16_t)(M.in_off + n);
        return (int)n;
    }
    memcpy(pkt, M.csw, CSW_LEN);
    M.csw_ready = false;
    M.st = S_IDLE;
    return (int)CSW_LEN;
}

// --- SCSI ------------------------------------------------------------------------------------------------------

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }
static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void fail(uint8_t sk, uint8_t asc, uint8_t ascq) {
    M.status = CSW_FAILED;
    M.sense[M.lun].sk = sk;
    M.sense[M.lun].asc = asc;
    M.sense[M.lun].ascq = ascq;
}

// A command that needs the medium: absent, or changed since the host last looked, fails it
static bool medium_ok(void) {
    enum msc_media m = M.ops->media(M.ops->ctx);
    if (m == MSC_ABSENT) {
        fail(K_NOT_READY, 0x3A, 0x00);
        return false;
    }
    if (m == MSC_CHANGED) M.sense[M.lun].ua = true;
    if (M.sense[M.lun].ua) {
        M.sense[M.lun].ua = false;
        fail(K_ATTENTION, 0x28, 0x00);
        return false;
    }
    return true;
}

// Data for the host in buf: LEN bytes, cut to the allocation length ALLOC
static uint32_t give(uint32_t len, uint32_t alloc) { return len < alloc ? len : alloc; }

static uint32_t scsi_data(const uint8_t *cb) {  // bytes now in buf for the host, or 0; M.status and sense set
    uint32_t alloc;
    switch (cb[0]) {
    case 0x00:  // TEST UNIT READY
        medium_ok();
        return 0;
    case 0x03: {  // REQUEST SENSE
        memset(M.buf, 0, 18);
        M.buf[0] = 0x70;
        M.buf[7] = 10;
        if (M.sense[M.lun].sk == K_NONE && M.sense[M.lun].ua) {  // the attention nothing has reported yet
            M.sense[M.lun].sk = K_ATTENTION;
            M.sense[M.lun].asc = 0x28;
            M.sense[M.lun].ua = false;
        }
        M.buf[2] = M.sense[M.lun].sk;
        M.buf[12] = M.sense[M.lun].sk ? M.sense[M.lun].asc : 0;
        M.buf[13] = M.sense[M.lun].sk ? M.sense[M.lun].ascq : 0;
        M.sense[M.lun].sk = K_NONE;
        return give(18, cb[4]);
    }
    case 0x12: {  // INQUIRY: standard data only
        if ((cb[1] & 1) || cb[2]) {
            fail(K_ILLEGAL, 0x24, 0x00);
            return 0;
        }
        static const uint8_t inq[36] = {0x00, 0x80, 0x04, 0x02, 31, 0, 0, 0,  // direct access, removable, SPC-2
                                        'O', 'p', 'e', 'n', 'O', 'S', 'C', ' ',
                                        'H', 'D', 'S', '2', '5', 'S', ' ', 'D', 'r', 'i', 'v', 'e', ' ', ' ', ' ', ' ',
                                        '1', '.', '0', '0'};
        memcpy(M.buf, inq, sizeof inq);
#ifdef BIOS_DISK
        memcpy(M.buf + 8, "FreeHDS BIOS Update     ", 24);
#else
        if (M.lun) memcpy(M.buf + 8, "FreeHDS Wave Files      ", 24);
#endif
        return give(sizeof inq, cb[4]);
    }
    case 0x1A:  // MODE SENSE(6): the header only, write protected
        memset(M.buf, 0, 4);
        M.buf[0] = 3;
        M.buf[2] = WRITABLE ? 0 : 0x80;
        return give(4, cb[4]);
    case 0x5A:  // MODE SENSE(10)
        memset(M.buf, 0, 8);
        M.buf[1] = 6;
        M.buf[3] = WRITABLE ? 0 : 0x80;
        alloc = (uint32_t)cb[7] << 8 | cb[8];
        return give(8, alloc);
    case 0x1E:  // PREVENT ALLOW MEDIUM REMOVAL: nothing to lock
        return 0;
    case 0x1B:  // START STOP UNIT: only the load and eject bits mean anything
        if (cb[4] & 2U) M.ops->eject(M.ops->ctx, cb[4] & 1U);
        return 0;
    case 0x25:  // READ CAPACITY(10)
        if (!medium_ok()) return 0;
        put_be32(M.buf, M.ops->sectors(M.ops->ctx) - 1U);
        put_be32(M.buf + 4, MSC_SECTOR);
        return 8;
    case 0x23: {  // READ FORMAT CAPACITIES: one descriptor, the formatted medium
        if (!medium_ok()) return 0;
        memset(M.buf, 0, 12);
        M.buf[3] = 8;
        put_be32(M.buf + 4, M.ops->sectors(M.ops->ctx));
        M.buf[8] = 2;
        M.buf[10] = MSC_SECTOR >> 8;
        return give(12, (uint32_t)cb[7] << 8 | cb[8]);
    }
    default: return 0;
    }
}

static bool is_simple(uint8_t op) {
    return op == 0x00 || op == 0x03 || op == 0x12 || op == 0x1A || op == 0x5A || op == 0x1E || op == 0x1B || op == 0x25 || op == 0x23;
}

// Runs one command block: fills buf or sets up a read, sets M.status. Returns the bytes in buf, and *READ_BYTES the stream
static uint32_t scsi_run(const uint8_t *cb, uint32_t *read_bytes, bool *write) {
    *read_bytes = 0;
    *write = false;
    M.sectors = 0;
    M.status = CSW_GOOD;
    uint8_t op = cb[0];
    if (op != 0x03) M.sense[M.lun].sk = K_NONE;  // REQUEST SENSE reports the one before it
    if (is_simple(op)) return scsi_data(cb);
    if (WRITABLE && op == 0x35) return 0;  // SYNCHRONIZE CACHE: writes complete before CSW
    *write = WRITABLE && op == 0x2A;
    if (*write || op == 0x28 || op == 0x08) {  // READ(10), READ(6)
        uint32_t lba = op != 0x08 ? be32(cb + 2) : (uint32_t)(cb[1] & 0x1F) << 16 | (uint32_t)cb[2] << 8 | cb[3];
        uint32_t n = op != 0x08 ? (uint32_t)cb[7] << 8 | cb[8] : (cb[4] ? cb[4] : 256U);
        if (!medium_ok()) return 0;
        uint32_t total = M.ops->sectors(M.ops->ctx);
        if (lba >= total || n > total - lba) {
            fail(K_ILLEGAL, 0x21, 0x00);
            return 0;
        }
        M.lba = lba;
        M.sectors = n;
        *read_bytes = n * MSC_SECTOR;
        return 0;
    }
    if (op == 0x2A || op == 0x0A || op == 0xAA) {  // WRITE(10), WRITE(6), WRITE(12)
        *write = true;
        fail(K_PROTECT, 0x27, 0x00);
        return 0;
    }
    fail(K_ILLEGAL, 0x20, 0x00);  // any other operation code
    return 0;
}

// --- the transport ---------------------------------------------------------------------------------------------

static void make_csw(void) {
    uint32_t residue = M.host_len - M.sent;
    memset(M.csw, 0, CSW_LEN);
    M.csw[0] = 'U';
    M.csw[1] = 'S';
    M.csw[2] = 'B';
    M.csw[3] = 'S';
    M.csw[4] = (uint8_t)M.tag;
    M.csw[5] = (uint8_t)(M.tag >> 8);
    M.csw[6] = (uint8_t)(M.tag >> 16);
    M.csw[7] = (uint8_t)(M.tag >> 24);
    M.csw[8] = (uint8_t)residue;
    M.csw[9] = (uint8_t)(residue >> 8);
    M.csw[10] = (uint8_t)(residue >> 16);
    M.csw[11] = (uint8_t)(residue >> 24);
    M.csw[12] = M.status;
    M.csw_ready = true;
    M.st = S_CSW;
    M.stamp = M.now;
}

static void publish(uint32_t n) {  // buf holds N bytes for the interrupt
    M.in_off = 0;
    __atomic_signal_fence(__ATOMIC_SEQ_CST);
    M.in_len = (uint16_t)n;
    M.last_off = 0;
    M.stamp = M.now;
}

// The next sector of a read into buf, as much as the host asked for
static bool fill(void) {
    uint32_t n = M.to_send < MSC_SECTOR ? M.to_send : MSC_SECTOR;
    if (!M.ops->read(M.ops->ctx, M.lba, M.buf)) {
        fail(K_MEDIUM, 0x11, 0x00);
        return false;
    }
    M.lba++;
    M.sectors--;
    M.to_send -= n;
    publish(n);
    return true;
}

static void execute(void) {
    const uint8_t *c = M.cbw;
    M.last_cmd = M.now;
    M.tag = le32(c + 4);
    M.host_len = le32(c + 8);
    M.sent = 0;
    bool in = c[12] & 0x80U;
    if (le32(c) != CBW_SIG || c[13] > 1 || !M.drive[c[13]] || c[14] < 1 || c[14] > 16 || (c[12] & 0x7F)) {
        dead();
        return;
    }
    M.lun = c[13];
    M.ops = M.drive[M.lun];
    uint32_t stream;
    bool write;
    uint32_t len = scsi_run(c + 15, &stream, &write);
    uint32_t dev = len + stream;
    M.in_off = M.in_len = 0;
    M.to_send = 0;
    if (write && M.status == CSW_GOOD && M.write && !in && stream && M.host_len == stream) {
        M.received = M.last_off = 0;
        M.stamp = M.now;
        M.st = S_RECEIVE;
        return;
    }
    if (write && M.status == CSW_GOOD && (stream || M.host_len)) M.status = CSW_PHASE;
    if (write) {  // the host's data is not wanted: stall the pipe it would send it on
        if (M.host_len) {
            if (in) M.status = CSW_PHASE;
            else M.halt_out = true;
        }
    } else if (dev == 0) {
        if (M.host_len) {  // data wanted, none to give: the pipe stalls, the status follows
            if (in) M.halt_in = true;
            else M.halt_out = true;
        }
    } else if (M.host_len == 0 || !in) {
        M.status = CSW_PHASE;  // data the host did not expect, or in the other direction
        if (!in && M.host_len) M.halt_out = true;
    } else {
        if (M.host_len < dev) M.status = CSW_PHASE;  // the host takes less than the command has
        M.to_send = M.host_len < dev ? M.host_len : dev;
        M.st = S_DATA;
        if (stream) {
            M.to_send = M.to_send < stream ? M.to_send : stream;
            if (!fill()) {  // the first sector failed: no data, the pipe stalls
                M.to_send = 0;
                M.halt_in = true;
                make_csw();
                return;
            }
        } else {
            M.to_send = 0;
            publish(len < M.host_len ? len : M.host_len);
        }
        return;
    }
    make_csw();
}

bool msc_poll(uint32_t now, bool buffer_free) {
    M.now = now;
    bool before = msc_in_ready();
    switch (M.st) {
    case S_CBW:
        if (buffer_free) execute();
        break;
    case S_RECEIVE:
        if (M.received != M.last_off) M.stamp = M.now, M.last_off = M.received;
        if (M.received == MSC_SECTOR) {
            __atomic_signal_fence(__ATOMIC_SEQ_CST);
            bool ok = M.write(M.lba, M.buf);
            if (M.st != S_RECEIVE) break;  // reset during a flash operation
            if (!ok) {
                fail(K_MEDIUM, 0x0C, 0);
                M.halt_out = M.sectors > 1;
                make_csw();
                break;
            }
            M.sent += MSC_SECTOR;
            M.lba++;
            if (!--M.sectors) make_csw();
            else M.received = M.last_off = 0;
        }
        break;
    case S_DATA:
        if (M.in_off == M.in_len) {  // everything given to the interrupt has gone: the next piece, or the status
            M.sent += M.in_len;
            M.in_len = M.in_off = 0;
            if (M.sectors && M.to_send) {
                if (!fill()) {
                    M.halt_in = M.sent < M.host_len;
                    make_csw();
                }
            } else {
                if (M.sent < M.host_len) M.halt_in = true;  // short: the pipe stalls, then the status
                make_csw();
            }
        } else if (M.in_off != M.last_off) {
            M.last_off = M.in_off;
            M.stamp = now;
        }
        break;
    default: break;
    }
    if ((M.st == S_RECEIVE || M.st == S_DATA || M.st == S_CSW) && now - M.stamp > STUCK_MS) {  // the host went away mid-transfer
        msc_reset();
    }
    return !before && msc_in_ready();
}
