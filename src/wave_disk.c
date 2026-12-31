// A second removable disk. No writes on mount. A committed half remains readable throughout an update.
#include "wave_disk.h"
#include <string.h>
#include "dataflash.h"
#include "dflash_layout.h"
#include "stockfat.h"
#include "res.h"
#include "genuser.h"
#include "gen.h"
#include "crc32.h"

#define BLOCKS 196U
#define STRIPE 7U
#define DATA 7U  // boot, two single-sector FATs, four root sectors
_Static_assert(DF_AWG_BASE >= DF_GW_END && DF_AWG_END <= DF_MLOG_BASE &&
    DF_AWG_END - DF_AWG_BASE == BLOCKS / STRIPE * 2 * DF_SECTOR, "AWG partition");
static bool ejected, checked;
static uint8_t scratch[512];  // main loop only, independent of the MSC transfer and SCPI reply
static bool available(void) {
    if (df_info()->state != DF_READY) return false;
    if (!checked) checked = stockfat_range(DF_AWG_BASE, DF_AWG_END) == SF_FREE;
    return checked;
}
static enum msc_media media(void *ctx) { (void)ctx; return !ejected && available() ? MSC_READY : MSC_ABSENT; }
static uint32_t capacity(void *ctx) { (void)ctx; return BLOCKS; }
static void eject(void *ctx, bool load) { (void)ctx; ejected = !load; }
void wave_disk_reset(void) { ejected = checked = false; }

// FAT12 superfloppy. Synthesize untouched sectors without formatting the chip.
static void initial(unsigned lba, uint8_t *p) {
    static const uint8_t boot[] = {0xeb,0x3c,0x90,'F','r','e','e','H','D','S',' ',0,2,1,1,0,2,64,0,BLOCKS,0,0xf8,1,0,1,0,1,0};
    memset(p, 0, 512);
    if (!lba) {
        memcpy(p, boot, sizeof boot);
        p[38] = 0x29;
        memcpy(p + 39, "FH01FREEHDS AWGFAT12   ", 23);
        p[510] = 0x55; p[511] = 0xaa;
    } else if (lba < 3) p[0] = 0xf8, p[1] = p[2] = 255;
    else if (lba == 3) memcpy(p, "FREEHDS AWG\010", 12);
}

// A sequence and its complement are written last, after every page has been verified.
static uint32_t current(unsigned lba, uint32_t *seq) {
    uint32_t a = DF_AWG_BASE + lba / STRIPE * 2 * DF_SECTOR, best = a;
    *seq = 0;
    for (int i = 0; i < 2; i++, a += DF_SECTOR) {
        uint32_t h[3];
        df_read(a, h, sizeof h);
        if (h[0] == 0x31475741 && h[1] == ~h[2] && h[1] > *seq) best = a, *seq = h[1];
    }
    return best;
}
static bool read_block(void *ctx, uint32_t lba, uint8_t *p) {
    (void)ctx;
    if (lba >= BLOCKS || !available()) return false;
    uint32_t seq, a = current(lba, &seq);
    if (seq) df_read(a + 512 * (1 + lba % STRIPE), p, 512);
    else initial(lba, p);
    return df_info()->state == DF_READY;
}
const struct msc_ops wave_disk_ops = {media, capacity, read_block, eject, NULL};

bool wave_disk_write(uint32_t lba, const uint8_t *p) {
    if (ejected || !res_wave_disk_may_write() || !read_block(NULL, lba, scratch)) return false;
    if (!memcmp(p, scratch, 512)) return true;
    uint32_t seq, old = current(lba, &seq), next = old ^ DF_SECTOR;
    if (seq == UINT32_MAX || !df_erase(next)) return false;
    for (unsigned i = 0; i < STRIPE; i++) {
        unsigned offset = 512 * (1 + i);
        if (seq) df_read(old + offset, scratch, 512);
        else initial(lba / STRIPE * STRIPE + i, scratch);
        if (!df_program(next + offset, i == lba % STRIPE ? p : scratch, 512)) return false;
    }
    uint32_t h[] = {0x31475741, seq + 1, ~(seq + 1)};
    return df_program(next, h, sizeof h);
}

static unsigned word(const uint8_t *p) { return p[0] | p[1] << 8; }
// WAVE0.AWG ... WAVE9.AWG. Root entries and FAT are untrusted. Limit traversal by file length.
bool wave_disk_load(unsigned slot) {
    if (!res_flash_may_write() || slot > 9 || gen_is_on() || gen_lent() || msc_busy() || !available()) return false;
    char name[] = "WAVE0   AWG";
    name[4] += slot;
    unsigned cluster = 0, size = 0;
    for (unsigned i = 3; !cluster && i < DATA; i++) {
        if (!read_block(NULL, i, scratch)) return false;
        for (uint8_t *d = scratch; d < scratch + 512; d += 32) {
            if (!*d) return false;
            if ((d[11] & 0x18) || memcmp(d, name, 11)) continue;
            if (word(d + 30)) return false;
            cluster = word(d + 26);
            size = word(d + 28);
            break;
        }
    }
    if (size < 16 || genuser_begin(scratch, size - 12)) return false;
    bool linear = false, runs = false;
    uint32_t crc = 0, rate = 0, expected = 0;
    for (unsigned done = 0; done < size; done += 512) {
        if (cluster < 2 || cluster >= BLOCKS - DATA + 2 || !read_block(NULL, DATA + cluster - 2, scratch)) goto bad;
        unsigned n = size - done < 512 ? size - done : 512;
        if (!done) {
            linear = !memcmp(scratch, "AWG1", 4);
            if (linear && size > 12 + 2 * GENUSER_RAM_POINTS) goto bad;
            runs = !memcmp(scratch, "AWG3", 4);
            if (runs && ((size & 3U) || !gen_runs_supported())) goto bad;
            if (!linear && !runs && memcmp(scratch, "AWG2", 4)) goto bad;
            memcpy(&rate, scratch + 4, 4);
            memcpy(&expected, scratch + 8, 4);
            if (!genuser_rate_ok(rate)) goto bad;
            crc = crc32(0, scratch, 8);
        }
        unsigned skip = done ? 0 : 12;
        crc = crc32(crc, scratch + skip, n - skip);
        genuser_data(scratch, scratch + skip, n - skip);
        if (!read_block(NULL, 1, scratch)) goto bad;
        unsigned pair = word(scratch + cluster * 3 / 2);
        cluster = (cluster & 1) ? pair >> 4 : pair & 4095;
    }
    if (cluster < 0xff8 || crc != expected) goto bad;
    if (genuser_end(scratch)) return false;
    genuser_mark_file(slot, linear);
    if (runs) genuser_mark_runs();
    gen_set_srate(rate);
    gen_user_loaded();
    return gen_load(GEN_ARB, false);
bad:
    genuser_abort(scratch);
    return false;
}
