#include "math_fft.h"
#include "scope_workspace.h"
#include "uart_scpi.h"
#include <string.h>

#define W scope_work.spectrum
#define CFG math_cfg

static int8_t bounded(int y) {
    return (int8_t)(y < -128 ? -128 : y > 127 ? 127 : y);
}

// For each column use hardware extrema only for groups entirely inside it.
// A group crossing the boundary must be split using the original samples.
static void overview(const int8_t *raw, unsigned width, int pos, bool reduced) {
    for (int x = 0; x < MF_COLS; ++x) {
        unsigned a = (unsigned)x * width / MF_COLS, b = (unsigned)(x + 1) * width / MF_COLS;
        int lo = 127, hi = -128;
        for (unsigned i = a; i < b;) {
            if (reduced && !(i & 3) && i + 4 <= b) {
                struct span g = W.groups[i / 4];
                if (g.low < lo) lo = g.low;
                if (g.high > hi) hi = g.high;
                i += 4;
            } else {
                int y = raw[i++];
                if (y < lo) lo = y;
                if (y > hi) hi = y;
            }
        }
        W.waveform[x] = (struct span){bounded(lo - pos), bounded(hi - pos)};
    }
}

// Read paired samples, not a difference of display extrema. Process the
// context either side first so the last pair stays in FFT input order.
static bool difference(unsigned start, unsigned offset, unsigned width, unsigned n, int pa, int pb) {
    int8_t *buf = deep_buffer();
    for (unsigned x = 0; x < MF_COLS; ++x) W.waveform[x] = (struct span){127, -128};
    float gain = W.ratio > 1 ? 1 / W.ratio : 1;
    for (unsigned part = 0; part < 3; ++part) {
        unsigned begin = !part ? 0 : part == 1 ? offset + n : offset;
        unsigned end = !part ? offset : part == 1 ? width : offset + n;
        while (begin < end) {
            unsigned count = end - begin > MF_MAX ? MF_MAX : end - begin;
            unsigned left = DEEP_BUF_LEN - count;
            if (left > count) left = count;
            if (deep_read_at(1, buf, start + begin, count) != (int)count ||
                deep_read_at(2, buf + count, start + begin, left) != (int)left ||
                (left < count && deep_read_at(2, W.tail, start + begin + left, count - left) != (int)(count - left)))
                return false;
            for (unsigned i = 0; i < count; ++i) {
                int b = i < left ? buf[count + i] : W.tail[i - left];
                float y = (buf[i] - pa - (b - pb) * W.ratio) * gain;
                int8_t v = bounded((int)(y + (y < 0 ? -0.5f : 0.5f)));
                struct span *s = &W.waveform[((begin + i + 1) * MF_COLS - 1) / width];
                if (v < s->low) s->low = v;
                if (v > s->high) s->high = v;
            }
            begin += count;
            uart_link_poll();
        }
    }
    return true;
}

const char *mf_read(void) {
    struct scope_window w;
    struct scope_channel a, b;
    int source = CFG.fft_source == 1 ? 2 : 1;
    scope_window(&w);
    scope_channel(source, &a);
    scope_channel(2, &b);
    unsigned n = 512U << CFG.fft_len;
    if (!a.on) return source == 2 ? "Enable CH2" : "Enable CH1";
    if (CFG.fft_source == 2 && !b.on) return "Enable CH2";
    if (w.roll || w.peak) return "Use normal acquisition";
    if (w.rate_hz <= 0 || !w.len) return "No record";
    if (w.len < n) return "Short record - reduce FFT";
    int first = (int)w.trig + CFG.fft_shift - (int)n / 2;
    if (first < 0) first = 0;
    if ((unsigned)first > w.len - n) first = (int)(w.len - n);
    unsigned width = w.len < DEEP_LEN ? w.len : DEEP_LEN;
    int start = first - (int)(width - n) / 2;
    if (start < 0) start = 0;
    if ((unsigned)start + width > w.len) start = (int)(w.len - width);
    int8_t *buf = deep_buffer();
    unsigned offset = (unsigned)(first - start);
    W.start_x = (int16_t)(((offset + 1) * MF_COLS - 1) / width);
    W.end_x = (int16_t)(((offset + n) * MF_COLS - 1) / width);
    W.vdiv = (float)scope_range_mv(a.rec_range) * a.probe * 0.001f;
    W.ratio = 0;
    if (CFG.fft_source == 2) {
        W.ratio = (float)scope_range_mv(b.rec_range) * b.probe * 0.001f / W.vdiv;
        if (!difference((unsigned)start, offset, width, n, a.rec_pos, b.rec_pos)) return "Record read failed";
    } else {
        bool groups = CFG.fft_run == M_FFT_LIVE && !(width % 4);
        int got = groups ? deep_read_columns(source, buf, (unsigned)start, width, W.groups) :
                           deep_read_at(source, buf, (unsigned)start, width);
        if (got != (int)width) return "Record read failed";
        overview(buf, width, a.rec_pos, groups && W.groups[0].low <= W.groups[0].high);
        memmove(buf, buf + offset, n);
    }
    W.first = (uint32_t)first;
    W.len = w.len;
    W.rate = (float)w.rate_hz;
    W.origin = ((float)first - (float)w.trig) / W.rate;
    return NULL;
}

void mf_process(bool reset) {
    mf_transform(&W, deep_buffer(), 512 << CFG.fft_len, W.ratio, CFG.window, CFG.fft_run, reset);
    int first, end;
    mf_range(&W, CFG.fft_zoom, CFG.fft_center, &first, &end);
    if (CFG.fft_track && W.result.peaks[0]) W.marker[0] = (uint16_t)mf_peak(&W, first, end);
    mf_waterfall(&W, first, end);
}

// FFT1 remains the default for a 1024-point chart. FFT2 is fixed-point
// dBFS and carries its own bin count and voltage calibration.
unsigned mf_export(bool packed) {
    uint8_t *buf = (uint8_t *)deep_buffer();
    const struct mf_result *r = &W.result;
    if (!packed && W.n == 1024) {
        memcpy(buf, "FFT1", 4);
        bool valid = __builtin_isfinite(r->thdn);
        float values[] = {W.rate / W.n, r->peak_bin * W.rate / W.n,
                          __builtin_isfinite(r->thd) ? r->thd : -1, valid ? r->thdn : -1,
                          valid ? r->sinad : 0, valid ? r->enob : 0};
        memcpy(buf + 4, values, sizeof values);
        for (int i = 0; i < W.n / 2; ++i) {
            // Legacy ANAL:DATA? readers plot float dBFS directly. Only the
            // averaging path uses linear power.
            float value = W.db[i] / 128.0f;
            memcpy(buf + 4 + sizeof values + i * sizeof value, &value, sizeof value);
        }
        return 4 + sizeof values + sizeof(float) * (W.n / 2);
    }
    memcpy(buf, "FFT2", 4);
    float info[] = {W.rate / W.n, W.n, W.vdiv, W.origin, r->peak_bin * W.rate / W.n,
                    r->peak_db, r->thd, r->thdn, r->snr, r->sinad, r->enob, r->clipped};
    _Static_assert(4 + sizeof info + sizeof W.db <= DEEP_LEN, "packed spectrum reply");
    memcpy(buf + 4, info, sizeof info);
    memcpy(buf + 4 + sizeof info, W.db, W.n);
    return 4 + sizeof info + W.n;
}
