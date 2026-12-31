#include "genuser.h"

#include "hot.h"

// Two banks: the table in force and the one a block is staged in, which becomes the table at end()
static uint16_t bank[2][GENUSER_RAM_POINTS];
static unsigned in_force;  // its bank
static unsigned points;    // its points, 0: none
static uint32_t revision;
static const void *stager;  // the owner of the block being staged, NULL: none
static uint32_t staged, expected;  // bytes so far and announced
static unsigned from_file;
static bool interpolate;
static unsigned run_ticks, staged_ticks;
static int error;

#ifdef LONG_AWG
#include "dataflash.h"
#include "res.h"
_Static_assert(DF_ARB_END <= DF_FONT_MARK && DF_ARB_BYTES == GENUSER_TABLE_LEN * 2, "AWG snapshot layout");
static uint8_t page[DF_PAGE];
static uint32_t base(unsigned index) { return DF_ARB_BASE + index * DF_ARB_BYTES; }

void genuser_read(unsigned offset, void *dst, unsigned bytes) {
    df_read(base(in_force) + offset, dst, bytes);
}

// The inactive snapshot is disposable until the whole upload (and file CRC) passes.
SLOW static bool store_page(unsigned end) {
    unsigned offset = (end - 1) & ~(DF_PAGE - 1);
    uint32_t addr = base(in_force ^ 1U) + offset;
    if (!res_flash_may_write()) return false;
    if (offset % DF_SECTOR == 0 && !df_erase(addr)) return false;
    return df_program(addr, page, end - offset);
}
#endif

SLOW int genuser_begin(const void *owner, uint32_t bytes) {
    if (stager && stager != owner) return -200;
    if ((bytes & 1U) || bytes / 2U < GENUSER_POINTS_MIN || bytes / 2U > GENUSER_POINTS_MAX) return -223;
#ifdef LONG_AWG
    if (bytes > sizeof bank[0] && (df_info()->state != DF_READY || !res_flash_may_write())) return -200;
#endif
    stager = owner;
    staged = 0;
    staged_ticks = 0;
    expected = bytes;
    error = 0;
    return 0;
}

void genuser_data(const void *owner, const uint8_t *p, size_t n) {
    if (!owner || owner != stager) return;
    uint16_t *preview = bank[in_force ^ 1U];
    uint8_t *b = (uint8_t *)preview;
    for (size_t i = 0; i < n && staged < expected && !error; i++, staged++) {
        unsigned at = staged;
#ifdef LONG_AWG
        bool large = expected > sizeof bank[0];
        if (large) {
            b = page;
            at %= DF_PAGE;
        }
#endif
        b[at] = p[i];
        if (!(at & 1U)) continue;
        unsigned code = b[at - 1] | (unsigned)p[i] << 8;
        if ((staged & 3U) == 3U) staged_ticks += code + 1U;
        if (code > GENUSER_CODE_MAX) {
            error = -222;
            break;
        }
#ifdef LONG_AWG
        if (large) {
            unsigned bin = (staged / 2) * GENUSER_RAM_POINTS / expected;
            uint16_t *pair = &preview[2 * bin];
            if (staged == 1 || bin != ((staged - 2) / 2) * GENUSER_RAM_POINTS / expected)
                pair[0] = pair[1] = code;
            if (code < pair[0]) pair[0] = code;
            if (code > pair[1]) pair[1] = code;
            if ((at + 1 == DF_PAGE || staged + 1 == expected) && !store_page(staged + 1)) error = -200;
        }
#endif
    }
}

SLOW int genuser_end(const void *owner) {
    if (!owner || owner != stager) return -200;
    stager = NULL;
    if (error) return error;
    if (staged != expected) return -161;  // not reached through scpi_chan.c, which counts the block itself
    uint16_t *s = bank[in_force ^ 1U];
    unsigned ram_points = expected <= sizeof bank[0] ? expected / 2U : 0;
    for (unsigned i = 0; i < ram_points; i++) {  // the bytes as little-endian codes, on any host
        const uint8_t *b = (const uint8_t *)&s[i];
        s[i] = (uint16_t)(b[0] | b[1] << 8);
    }
    in_force ^= 1U;
    points = expected / 2U;
    from_file = 0;
    interpolate = false;
    run_ticks = 0;
    revision++;
    return 0;
}

void genuser_abort(const void *owner) {
    if (owner && owner == stager) stager = NULL;
}

unsigned genuser_points(void) { return points; }
const uint16_t *genuser_codes(void) { return points ? bank[in_force] : NULL; }
uint32_t genuser_revision(void) { return revision; }
void genuser_mark_file(unsigned slot, bool linear) {
    from_file = slot + 1;
    interpolate = linear;
}
bool genuser_linear(void) { return interpolate; }
unsigned genuser_file(void) { return from_file; }
enum genuser_source genuser_source(void) { return !points ? GENUSER_NONE : from_file ? GENUSER_FILE : GENUSER_REMOTE; }

bool genuser_rate_ok(double sps) {
    return sps >= (double)GENUSER_RATE_MIN && sps <= (double)GENUSER_RATE_MAX && sps == (double)(uint32_t)sps;
}

static uint16_t raw_code(const uint16_t *codes, unsigned n, unsigned k) {
#ifndef LONG_AWG
    (void)n;
#else
    // The preview and DDS loader read sequentially. Invalidate the page on every table swap.
    if (n > GENUSER_RAM_POINTS) {
        static uint16_t cache[DF_PAGE / 2];
        static unsigned cached = GENUSER_TABLE_LEN;
        static uint32_t cached_revision;
        unsigned start = k & ~(DF_PAGE / 2 - 1U);
        if (start != cached || cached_revision != revision) {
            cached_revision = revision;
            genuser_read(start * 2, cache, sizeof cache);
            cached = start;
        }
        codes = cache;
        k -= start;
    }
#endif
    return codes[k];
}

#define PREVIEW 256U
static uint16_t levels[PREVIEW];

// Draw in time order. Each pair of preview samples preserves the extrema in that interval.
SLOW void genuser_mark_runs(void) {
    run_ticks = staged_ticks;
    unsigned start = 0;
    for (unsigned i = 0; i < PREVIEW; i += 2) {
        levels[i] = GENUSER_CODE_MAX;
        levels[i + 1] = 0;
    }
    for (unsigned i = 0; i < points; i += 2) {
        unsigned code = raw_code(genuser_codes(), points, i);
        unsigned end = start + raw_code(genuser_codes(), points, i + 1) + 1U;
        unsigned last = (end * (PREVIEW / 2) - 1) / run_ticks;
        for (unsigned j = start * (PREVIEW / 2) / run_ticks; j <= last; j++) {
            if (levels[2 * j] > code) levels[2 * j] = code;
            if (levels[2 * j + 1] < code) levels[2 * j + 1] = code;
        }
        start = end;
    }
}

unsigned genuser_ticks(void) { return run_ticks ? run_ticks : points; }
bool genuser_runs(void) { return run_ticks != 0; }
const uint16_t *genuser_preview(uint16_t *count) {
    *count = run_ticks ? PREVIEW : points;
    return run_ticks ? levels : genuser_codes();
}

uint16_t genuser_entry(const uint16_t *codes, unsigned n, unsigned i) {
    unsigned phase = i * n;
    unsigned k = run_ticks ? i : phase / GENUSER_TABLE_LEN;
    unsigned c = raw_code(codes, n, k);
    if (run_ticks && (i & 1U)) return (uint16_t)c;
    if (interpolate && codes == genuser_codes() && n == points) {
        // Periodic linear interpolation to the 8192-entry DDS. Keep fractional precision to 14 bits.
        unsigned frac = phase % GENUSER_TABLE_LEN;
        unsigned next = codes[k + 1 == n ? 0 : k + 1];
        unsigned weighted = (GENUSER_TABLE_LEN - frac) * c + frac * next;
        const uint32_t divisor = GENUSER_CODE_MAX * GENUSER_TABLE_LEN;
        return (uint16_t)(((uint64_t)weighted * 16383 + divisor / 2) / divisor);
    }
    if (c > GENUSER_CODE_MAX) c = GENUSER_CODE_MAX;
    return (uint16_t)((c * 0x3FFFU + GENUSER_CODE_MAX / 2U) / GENUSER_CODE_MAX);
}
