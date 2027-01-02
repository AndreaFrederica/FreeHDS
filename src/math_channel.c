#include "math_channel.h"
#include "scope_workspace.h"
#include "refs_app.h"
#include "res.h"
#include "analysis.h"
#include "timebase.h"
#include "uart_scpi.h"
#include "hot.h"
#include <string.h>

#define REC scope_work.math
#define DSP REC.dsp
#define BAD __builtin_nanf("")
#define ABS(x) __builtin_fabsf(x)
#define OK(x) __builtin_isfinite(x)
#define DEFAULT_MATH { .expr = {{MX_SUB, 0, 0, 0}}, .div = {M_AUTO, M_AUTO}, .fft_len = 1, .fft_track = 1, \
    .params = {.gain = 1, .reference = 1, .cutoff = 1000, .q = 0.70710678f, .ohms = 1, .taps = 9} }

struct math_setup math_cfg = DEFAULT_MATH;
struct math_pins math_pins;

void math_defaults(void) {
    math_cfg = (struct math_setup)DEFAULT_MATH;
    math_pins = (struct math_pins){0};
}

bool math_valid(const struct math_setup *s) {
    if (!mx_params_valid(&s->params) || !s->expr[0].op || s->expr[1].op == MX_FFT ||
        s->enabled > 1 || s->hide > M_ONLY2 || s->legacy > 2 || s->window > 4 ||
        s->fft_len > 3 || s->fft_unit > M_FFT_PEAK || s->fft_run > M_FFT_MIN ||
        s->fft_layout > 2 || s->fft_track > 1 || s->fft_zoom > 7 || s->fft_source > 2 || s->fft_scale > 4 || s->fft_center > 2048) return false;
    for (int k = 0; k < 2; ++k) {
        unsigned op = s->expr[k].op;
        if (s->expr[k].source && (op == MX_SUB || op == MX_RSUB || op == MX_POWER || op == MX_MATCH ||
                                  op == MX_IMPEDANCE || op == MX_ADD)) return false;
        if (!mx_formula_valid(s->expr[k]) || s->position[k] < -100 || s->position[k] > 100 ||
            ((s->div[k] < -36 || s->div[k] > 54) && s->div[k] != M_AUTO && s->div[k] != M_FOLLOW))
            return false;
    }
    return true;
}

void math_change_op(int lane, unsigned op) {
    if ((unsigned)lane > 1 || op >= MX_COUNT || (lane && op == MX_FFT)) return;
    if (!lane) {
        math_cfg.enabled = (uint8_t)(op != MX_OFF);
        if (!op) return;
    }
    struct mx_formula *f = math_cfg.expr + lane;
    if (f->op == op) return;
    f->op = (uint8_t)op;
    f->post = 0;
    if (op == MX_ADD || op == MX_SUB || op == MX_RSUB || op == MX_POWER || op == MX_MATCH || op == MX_IMPEDANCE) f->source = 0;
    math_cfg.div[lane] = M_AUTO;
    math_cfg.position[lane] = 0;
    if (!lane) math_cfg.legacy = 0;
}

bool math_uses_ref(void) {
    for (int k = 0; k < 2; ++k)
        if (math_cfg.expr[k].op == MX_REF || math_cfg.expr[k].op == MX_COMPARE || math_cfg.expr[k].op == MX_REFDIV) return true;
    return false;
}

static float volts(const struct scope_channel *c) {
    return (float)(scope_range_mv(c->rec_range) * c->probe) * (0.001f / 25);
}

static bool read_range(int ch, int8_t *dst, unsigned first, unsigned n) {
    return deep_read_at(ch, dst, first, n) == (int)n;
}

static float mean(int ch, unsigned first, unsigned end, const struct scope_channel *c) {
    int total = 0;
    int8_t *buf = deep_buffer();
    for (unsigned i = first; i < end;) {
        unsigned n = end - i > DEEP_LEN ? DEEP_LEN : end - i;
        if (!read_range(ch, buf, i, n)) return BAD;
        for (unsigned j = 0; j < n; ++j) total += buf[j];
        i += n;
    }
    return ((float)total / (float)(end - first) - c->rec_pos) * volts(c);
}

static inline int8_t trace_y(int raw, float gain, const struct scope_channel *c) {
    float y = (float)(raw - c->rec_pos) * gain + c->pos;
    return y > 127 ? 127 : y < -128 ? -128 : (int8_t)y;
}

static inline bool clipped(int x) { return x == -128 || x == 127; }

static inline void source_column(int k, int col, int8_t y) {
    struct span *s = &REC.channels[k][col];
    if (s->low > y) s->low = y;
    if (s->high < y) s->high = y;
}

static int ceil_sample(int64_t v) { return v <= 0 ? 0 : (int)((v + 65535) >> 16); }

static float auto_div(const struct mx_stats *s) {
    float peak = ABS(s->min) > ABS(s->max) ? ABS(s->min) : ABS(s->max);
    return peak > 1e-12f ? mx_step(mx_ceil(peak / 3.1f)) : 1;
}

float math_division(int lane) {
    int d = math_cfg.div[lane];
    return d == M_AUTO || d == M_FOLLOW ? (REC.div[lane] > 0 ? REC.div[lane] : 1) : mx_step(d);
}

void math_autoscale(int lane) {
    const struct mx_stats *s = &DSP.lane[lane].stats;
    if (!s->n) return;
    math_cfg.div[lane] = (int8_t)mx_ceil(auto_div(s));
    math_cfg.position[lane] = 0;
    if (!lane) math_cfg.legacy = 0;
}

float math_value(int lane, int col) {
    if ((unsigned)col >= MX_COLS) return BAD;
    const struct mx_span *s = &DSP.lane[lane].span[col];
    return s->hi >= s->lo ? (s->hi + s->lo) * 0.5f : BAD;
}

static bool reference(float *scale, int *pos) {
    struct scope_info si;
    struct ref_info ri;
    scope_info(&si);
    unsigned index = math_cfg.params.ref;
    if (!refs_info(index, &ri) || ri.hoff != scope_hoff() ||
        (ri.tb_fine ? ri.tb_fine : ri.timebase) != si.timebase ||
        !refs_read(index, 0, REC.reference, REF_POINTS)) return false;
    static const uint16_t factors[] = {1, 10, 100, 1000};
    *scale = (float)scope_range_mv(ri.range) * factors[ri.probe & 3] * (0.001f / 25);
    *pos = ri.pos;
    return true;
}

static float ref_value(int col, float scale, int pos) {
    if (!scale) return 0;
    // R1..R4 hold screen envelopes, not raw ADC samples. A comparison uses
    // the interval centre; do not invent a time order within a stored column.
    int pair = REC.reference[2 * col] + REC.reference[2 * col + 1];
    return ((float)pair * 0.5f - pos) * scale;
}

static void estimate_alignment(int8_t *a, int8_t *b, unsigned n, const struct scope_channel *c) {
    struct mx_alignment *m = &REC.align;
    REC.aligned = mx_align(a, b, n > 2048 ? 2048 : n, m);
    if (!REC.aligned) return;
    m->bias = (m->bias + m->gain * c[1].rec_pos - c[0].rec_pos) * volts(c);
    m->gain *= volts(c) / volts(c + 1);
}

bool math_auto_align(bool match) {
    if (!REC.aligned || REC.align.correlation < 0.65f || !math_raw_available()) return false;
    struct mx_params p = math_cfg.params;
    p.skew = REC.align.samples;
    if (match) {
        p.gain = REC.align.gain;
        p.bias = REC.align.bias;
    }
    if (!mx_params_valid(&p)) return false;
    math_cfg.params = p;
    return true;
}

static inline void raw_pair(const int8_t *a, const int8_t *b, int i, int len, int lag, float frac,
                            float av, float bv, const struct scope_channel *c, float *x, float *y, unsigned *clip) {
    *x = (float)(a[i] - c[0].rec_pos) * av;
    *clip = clipped(a[i]) ? 1 : 0;
    int j = i + lag;
    if (j < 0 || j + (frac != 0) >= len) { *y = BAD; return; }
    float v = b[j];
    if (clipped(b[j])) *clip |= 2;
    if (frac != 0) {
        v += (b[j + 1] - v) * frac;
        if (clipped(b[j + 1])) *clip |= 2;
    }
    *y = (v - c[1].rec_pos) * bv;
}

static void interpolate_empty(struct mx_lane *l, unsigned stride) {
    if (stride >= 65536) return;
    int last = -1;
    for (int x = 0; x < MX_COLS; ++x) {
        if (l->span[x].lo > l->span[x].hi) continue;
        if (last >= 0 && (unsigned)(x - last) * stride < 65536U + stride) {
            float a = l->span[last].hi, step = (l->span[x].lo - a) / (float)(x - last);
            for (int j = last + 1; j < x; ++j) {
                float v = a + step * (j - last);
                l->span[j] = (struct mx_span){v, v};
            }
        }
        last = x;
    }
}

static void render_scale(int k, unsigned previous, float source) {
    struct mx_lane *l = &DSP.lane[k];
    if (math_cfg.div[k] == M_FOLLOW) REC.div[k] = source / (1U << math_cfg.legacy);
    else if (!previous || !REC.div[k]) REC.div[k] = auto_div(&l->stats);
    // Limit connected lines on noisy traces. Each complete height change
    // adds runs on the LCD, even though the display is drawn in bands.
    float cost = 0;
    struct mx_span prev = {1, -1};
    for (int x = 0; x < MX_COLS; ++x) {
        struct mx_span s = l->span[x];
        if (s.lo <= s.hi) {
            cost += s.hi - s.lo;
            if (prev.lo <= prev.hi) {
                if (prev.hi < s.lo) cost += s.lo - prev.hi;
                else if (prev.lo > s.hi) cost += prev.lo - s.hi;
            }
        }
        prev = s;
    }
    REC.draw_cost[k] = cost;
}

// Only one physical input is painted by the MCU. In overlay mode both
// physical traces are still rendered by the FPGA.
static void physical_scale(int k, int pos) {
    REC.ground = (int16_t)pos;
    REC.physical_cost = 0;
    struct span prev = {127, -128};
    for (int x = 0; x < MX_COLS; ++x) {
        struct span s = REC.channels[k][x];
        if (s.low <= s.high) {
            REC.physical_cost += s.high - s.low;
            if (prev.low <= prev.high) {
                if (prev.high < s.low) REC.physical_cost += s.low - prev.high;
                else if (prev.low > s.high) REC.physical_cost += prev.low - s.high;
            }
        }
        prev = s;
    }
}

// Called with one held acquisition, even for a view split across reads.
const char *math_capture(unsigned previous) {
    struct scope_window w;
    struct scope_channel c[2];
    struct scope_info si;
    scope_info(&si);
    scope_window(&w);
    scope_channel(1, c);
    scope_channel(2, c + 1);
    if (w.roll || w.peak) return "Use normal acquisition";
    if (!w.len || w.rate_hz <= 0) return "No record";
    unsigned stride = w.col16 ? w.col16 : w.step * 65536U;
    int64_t start = w.col16 ? w.start16 : (int64_t)w.start * 65536;
    unsigned first = (unsigned)ceil_sample(start);
    unsigned end = (unsigned)ceil_sample(start + (int64_t)stride * MX_COLS);
    if (end > w.len) end = w.len;
    if (!stride || first >= end) return "Pan back to record";
    float av = volts(c), bv = volts(c + 1), rate = (float)w.rate_hz;
    unsigned need = 0;
    float dc[2] = {0};
    for (int k = 0; k < 2; ++k) {
        struct mx_formula f = math_cfg.expr[k];
        if (!f.op || f.op == MX_REF) continue;
        need |= mx_binary(f.op) ? 3U : 1U << f.source;
    }
    if ((need & 1) && !c[0].on) return "Enable CH1";
    if ((need & 2) && !c[1].on) return "Enable CH2";
    float ref_scale = 0;
    int ref_pos = 0;
    if (math_uses_ref() && !reference(&ref_scale, &ref_pos)) return "REF missing or time mismatch";
    for (int k = 0; k < 2; ++k) {
        struct mx_formula f = math_cfg.expr[k];
        if (f.op == MX_ACINT) {
            dc[f.source] = mean(1 + f.source, first, end, c + f.source);
            if (!OK(dc[f.source])) return "Record read failed";
        }
        REC.probe[k] = c[k].on ? c[k].probe : 0;
        REC.rec_pos[k] = c[k].rec_pos;
        REC.rec_range[k] = c[k].rec_range;
        REC.show[k] = c[k].on && math_cfg.hide == M_ONLY1 + k;
        if (REC.show[k]) need |= 1U << k;
        for (int x = 0; x < MX_COLS; ++x) REC.channels[k][x] = (struct span){127, -128};
    }
    struct scope_segs seg;
    scope_segs(&seg);
    REC.segment = seg.shown;
    REC.trigger = (float)w.trig;
    REC.stops = si.stops;
    REC.timebase = si.timebase;
    REC.hoff = scope_hoff();
    REC.stride = stride;
    REC.start16 = start;
    REC.ref_pos = ref_pos;
    REC.ref_scale = ref_scale;
    REC.first = first;
    REC.length = end - first;
    REC.rate = rate;
    REC.seconds = (float)stride / (65536.0f * rate);
    REC.origin = ((float)start / 65536.0f - (float)w.trig) / rate;
    REC.aligned = false;
    mx_begin(&DSP, math_cfg.expr, &math_cfg.params, rate, previous, dc);

    // Two raw lanes and the overlap for a fractional time shift all fit in
    // the 8064-byte SCPI/record buffer. Neither channel uses display extrema.
    enum { CAP = DEEP_BUF_LEN / 2, BLOCK = CAP - 2 * MX_SKEW };
    int8_t *a = deep_buffer(), *b = a + CAP;
    float skew = (need == 3) ? math_cfg.params.skew : 0;
    int lag = (int)skew;
    if (skew < (float)lag) --lag;
    float frac = skew - (float)lag;
    int col = 0;
    int64_t next = start + stride;
    float ga = (float)scope_range_mv(c[0].rec_range) * 1000 / (c[0].uv ? (float)c[0].uv : 1);
    float gb = (float)scope_range_mv(c[1].rec_range) * 1000 / (c[1].uv ? (float)c[1].uv : 1);
    for (unsigned chunk = first; chunk < end;) {
        unsigned stop = end - chunk > BLOCK ? chunk + BLOCK : end;
        unsigned lo = chunk > MX_SKEW ? chunk - MX_SKEW : 0;
        unsigned hi = stop + MX_SKEW < w.len ? stop + MX_SKEW : w.len;
        unsigned n = hi - lo;
        if ((need & 1) && !read_range(1, a, lo, n)) return "CH1 read failed";
        if ((need & 2) && !read_range(2, b, lo, n)) return "CH2 read failed";
        if (!(need & 1)) memset(a, 0, n);
        if (!(need & 2)) memset(b, 0, n);
        if (need == 3 && chunk == first && !si.running) estimate_alignment(a, b, n, c);
        for (unsigned j = chunk; j < stop; ++j) {
            // Drain the bridge DMA ring into its line queue only. Do not
            // dispatch commands or repaint while the acquisition is held.
            if (!(j & 255U)) uart_link_poll();
            while ((int64_t)j * 65536 >= next && col < MX_COLS - 1) { ++col; next += stride; }
            int i = (int)(j - lo);
            if (REC.show[0]) source_column(0, col, trace_y(a[i], ga, c));
            if (REC.show[1]) source_column(1, col, trace_y(b[i], gb, c + 1));
            float x, y;
            unsigned clip;
            raw_pair(a, b, i, (int)n, lag, frac, av, bv, c, &x, &y, &clip);
            float raw = (float)(b[i] - c[1].rec_pos) * bv;
            mx_feed_pair(&DSP, col, x, raw, y, ref_value(col, ref_scale, ref_pos),
                         (clip & 1) | (clipped(b[i]) ? 2 : 0) | ((clip & 2) << 1));
        }
        chunk = stop;
    }
    mx_end(&DSP);
    for (int k = 0; k < 2; ++k) {
        if (REC.show[k]) physical_scale(k, c[k].pos);
        struct mx_formula f = math_cfg.expr[k];
        if (!f.op) continue;
        interpolate_empty(&DSP.lane[k], stride);
        render_scale(k, previous, (f.source ? bv : av) * 25);
    }
    return NULL;
}

// MTH1 snapshot: little-endian float32 seconds/column, column-zero time,
// sample rate and lane count, then 300 min/max pairs per lane. Invalid
// columns carry two NaNs. No later frame can modify an in-flight reply.
unsigned math_export(void) {
    uint8_t *buf = (uint8_t *)deep_buffer();
    unsigned count = DSP.formula[1].op ? 2U : 1U;
    float header[] = {REC.seconds, REC.origin, REC.rate, (float)count};
    _Static_assert(4 + sizeof header + 2 * MX_COLS * sizeof(struct mx_span) <= DEEP_LEN, "math snapshot");
    memcpy(buf, "MTH1", 4);
    memcpy(buf + 4, header, sizeof header);
    unsigned off = 4 + sizeof header;
    for (unsigned k = 0; k < count; ++k) {
        for (int x = 0; x < MX_COLS; ++x) {
            struct mx_span s = DSP.lane[k].span[x];
            if (s.lo > s.hi) s.lo = s.hi = BAD;
            memcpy(buf + off, &s, sizeof s);
            off += sizeof s;
        }
    }
    return off;
}

// Raw CSV uses the stopped, *visible* part of the same record. The data
// in other views may change during a transfer. Never splice a new record
// into an in-flight export, including a different segment of the same stop.
bool math_raw_available(void) {
    struct scope_info si;
    struct scope_segs seg;
    struct scope_window w;
    scope_info(&si);
    scope_segs(&seg);
    scope_window(&w);
    for (int k = 0; k < 2; ++k) {
        struct scope_channel c;
        scope_channel(k + 1, &c);
        if ((c.on ? c.probe : 0) != REC.probe[k] ||
            (c.on && (c.rec_pos != REC.rec_pos[k] || c.rec_range != REC.rec_range[k]))) return false;
    }
    return !si.running && !si.stopping && si.stops == REC.stops && seg.shown == REC.segment &&
        si.timebase == REC.timebase && scope_hoff() == REC.hoff &&
        scope_has_record() && !w.roll && !w.peak && w.len >= REC.first + REC.length &&
        REC.stride && (float)w.rate_hz == REC.rate && (float)w.trig == REC.trigger &&
        (w.col16 ? w.start16 : (int64_t)w.start * 65536) == REC.start16 &&
        (w.col16 ? w.col16 : w.step * 65536U) == REC.stride;
}

// R1..R4 use one signed 8-bit (high, low) pair per column. Choose the
// smallest legacy scale that fits the entire envelope, independently of
// the user's zoom. Never wrap a result or silently turn gaps into zeroes.
SLOW const char *math_save_reference(unsigned slot, unsigned lane) {
    if (slot >= REF_SLOTS || lane >= MX_LANES || !analysis_math_ready() || math_cfg.expr[0].op == MX_FFT ||
        !math_cfg.expr[lane].op || !math_raw_available()) return "Stop on a valid trace";
    if (!res_record_may_read()) return "Busy - retry";
    const struct mx_lane *l = &DSP.lane[lane];
    if (l->stats.unit != MX_V) return "Voltage traces only";
    if (!l->stats.n || l->stats.flags) return "Gaps or clipping";
    float peak = 0;
    for (unsigned x = 0; x < MX_COLS; ++x) {
        struct mx_span v = l->span[x];
        if (!OK(v.lo) || !OK(v.hi) || v.lo > v.hi) return "Gaps or clipping";
        if (ABS(v.lo) > peak) peak = ABS(v.lo);
        if (ABS(v.hi) > peak) peak = ABS(v.hi);
    }
    unsigned probe = 0, range = 0, factor = 1;
    float div;
    for (;;) {
        div = (float)(scope_range_mv(range) * factor) * 0.001f;
        if (peak <= 4 * div) break;
        if (++range == 10) {
            if (++probe == 4) return "Outside REF range";
            factor *= 10;
            range = 7;  // 2 V/div at the BNC, after the preceding 10 V/div step
        }
    }
    int8_t *pts = deep_buffer();
    int lo = 127, hi = -128;
    for (unsigned x = 0; x < MX_COLS; ++x) {
        for (unsigned j = 0; j < 2; ++j) {
            float y = (j ? l->span[x].lo : l->span[x].hi) * (25 / div);
            int count = (int)(y + (y < 0 ? -0.5f : 0.5f));
            if (count < lo) lo = count;
            if (count > hi) hi = count;
            pts[2 * x + j] = (int8_t)count;
        }
    }
    if (lo == hi && ((peak && !hi) || l->stats.min != l->stats.max)) return "Outside REF range";
    struct ref_info info = {
        .ch = (uint8_t)(DSP.formula[lane].source + 1), .math = (uint8_t)(lane + 1),
        .range = (uint8_t)range, .probe = (uint8_t)probe, .hoff = REC.hoff,
        .timebase = (uint8_t)timebase_nearest(REC.timebase),
        .tb_fine = timebase_is_fine(REC.timebase) ? (uint16_t)REC.timebase : 0,
    };
    enum ref_result result = refs_save(slot, &info, pts);
    if (result != REF_OK) return result == REF_BUSY ? "Busy - retry" : "Save failed";
    refs_app_set_follow(slot, false);
    refs_app_show(slot, false);  // enabling a duplicate under M would hide the comparison
    return NULL;
}

bool math_raw_chunk(int8_t *scratch, unsigned offset, unsigned count, uint8_t *out) {
    struct scope_window w;
    struct scope_channel c[2];
    if (!math_raw_available() || offset > REC.length || count > REC.length - offset) return false;
    scope_window(&w);
    scope_channel(1, c);
    scope_channel(2, c + 1);
    float av = volts(c), bv = volts(c + 1);
    unsigned first = REC.first + offset, stop = first + count;
    unsigned lo = first > MX_SKEW ? first - MX_SKEW : 0;
    unsigned hi = stop + MX_SKEW < w.len ? stop + MX_SKEW : w.len;
    unsigned n = hi - lo;
    int8_t *a = scratch, *b = a + n;
    if (c[0].on && !read_range(1, a, lo, n)) return false;
    if (c[1].on && !read_range(2, b, lo, n)) return false;
    if (!c[0].on) memset(a, 0, n);
    if (!c[1].on) memset(b, 0, n);
    int lag = (int)DSP.p.skew;
    if (DSP.p.skew < (float)lag) --lag;
    float frac = DSP.p.skew - lag;
    unsigned col = (unsigned)(((int64_t)first * 65536 - REC.start16) / REC.stride);
    int64_t next = REC.start16 + (int64_t)(col + 1) * REC.stride;
    for (unsigned j = first; j < stop; ++j) {
        while ((int64_t)j * 65536 >= next && col < MX_COLS - 1) { ++col; next += REC.stride; }
        if (col >= MX_COLS) return false;
        int i = (int)(j - lo);
        float x, aligned;
        unsigned clip;
        raw_pair(a, b, i, (int)n, lag, frac, av, bv, c, &x, &aligned, &clip);
        if (!c[0].on) x = BAD;
        float y = c[1].on ? (float)(b[i] - c[1].rec_pos) * bv : BAD;
        if (!c[1].on) aligned = BAD;
        float ref = ref_value((int)col, REC.ref_scale, REC.ref_pos);
        float row[] = {x, y, mx_replay_value(&DSP, 0, x, y, aligned, ref),
                            mx_replay_value(&DSP, 1, x, y, aligned, ref)};
        memcpy(out, row, sizeof row);
        out += sizeof row;
    }
    return true;
}
