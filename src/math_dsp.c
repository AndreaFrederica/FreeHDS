#include "math_dsp.h"
#include "genwave.h"
#include "hot.h"
#include <stddef.h>
#include <string.h>

#define ABS(x) __builtin_fabsf(x)
#define BAD __builtin_nanf("")
#define OK(x) __builtin_isfinite(x)

static inline float root(float x) {
#if defined(__arm__) && defined(__ARM_FP)
    float result;
    __asm__("vsqrt.f32 %0, %1" : "=t"(result) : "t"(x));
    return result;
#else
    return __builtin_sqrtf(x);
#endif
}

struct mx_params mx_defaults(void) {
    return (struct mx_params){.gain = 1, .reference = 1, .cutoff = 1000, .q = 0.70710678f, .ohms = 1, .taps = 9};
}

bool mx_params_valid(const struct mx_params *p) {
    return ABS(p->gain) <= 1e5f && ABS(p->bias) <= 1e6f && p->reference >= 1e-9f && p->reference <= 1e6f &&
        p->cutoff >= 0.01f && p->cutoff <= 125e6f && p->q >= 0.1f && p->q <= 100 &&
        p->ohms >= 1e-6f && p->ohms <= 1e6f && ABS(p->skew) <= MX_SKEW && ABS(p->threshold) <= 1e18f &&
        p->taps >= 3 && p->taps <= MX_TAPS && (p->taps & 1) && p->event <= MX_BELOW && p->ref < 4 &&
        p->current_probe <= 1;
}

bool mx_binary(unsigned op) {
    return op == MX_ADD || op == MX_SUB || (op >= MX_RSUB && op <= MX_MEAN) || op == MX_POWER || op == MX_MATCH || op == MX_IMPEDANCE;
}

bool mx_post(unsigned op) {
    return op == MX_OFF || (op >= MX_INV && op <= MX_N60 && op != MX_ACINT);
}

static unsigned base_unit(unsigned op) {
    switch (op) {
    case MX_MUL: case MX_SQUARE: return MX_V2;
    case MX_DIV: case MX_REFDIV: return MX_RATIO;
    case MX_IMPEDANCE: return MX_OHM;
    case MX_ROOT: return MX_ROOT_V;
    case MX_LOG: return MX_DB;
    case MX_DIFF: case MX_SDIFF: return MX_VPS;
    case MX_INT: case MX_ACINT: return MX_VS;
    case MX_POWER: return MX_W;
    default: return MX_V;
    }
}

static unsigned result_unit(struct mx_formula f) {
    unsigned u = base_unit(f.op);
    if (f.post == MX_DIFF || f.post == MX_SDIFF)
        return u == MX_W ? MX_WPS : u == MX_V2 ? MX_V2PS : u == MX_RATIO ? MX_HZ : MX_VPS;
    if (f.post == MX_INT)
        return u == MX_W ? MX_WS : u == MX_V2 ? MX_V2S : u == MX_RATIO ? MX_SEC : MX_VS;
    if (f.post == MX_ROOT && u == MX_V2) return MX_V;
    if (f.post == MX_SQUARE || f.post == MX_LOG || f.post == MX_ROOT) return base_unit(f.post);
    return u;
}

bool mx_formula_valid(struct mx_formula f) {
    if (f.op >= MX_COUNT || f.source > 1 || f._reserved || !mx_post(f.post)) return false;
    if (f.op <= MX_FFT || f.op == MX_AVG || f.op == MX_ENV) return !f.post;
    unsigned u = base_unit(f.op);
    if (f.post == MX_ROOT) return u == MX_V || u == MX_V2;
    if (f.post == MX_SQUARE || f.post == MX_LOG || f.post == MX_GAIN) return u == MX_V;
    if (f.post == MX_DIFF || f.post == MX_SDIFF || f.post == MX_INT)
        return u == MX_V || u == MX_W || u == MX_RATIO || u == MX_V2;
    return true;
}

const char *mx_unit_name(unsigned u) {
    static const char *const names[] = {"V", "V^2", "", "sqrtV", "dB", "V/s", "Vs", "W", "W/s", "J",
                                        "V^2/s", "V^2s", "Hz", "s", "ohm"};
    return u < sizeof names / sizeof names[0] ? names[u] : "?";
}

float mx_step(int index) {
    if (index < -36) index = -36;
    if (index > 54) index = 54;
    float d = 1;
    while (index < 0) { index += 3; d *= 0.1f; }
    while (index >= 3) { index -= 3; d *= 10; }
    return d * (index == 1 ? 2 : index == 2 ? 5 : 1);
}

int mx_ceil(float v) {
    int i = -36;
    while (i < 54 && mx_step(i) < v * 0.999999f) ++i;
    return i;
}

// Neumaier/Kahan-style compensated accumulators on the single-precision FPU.
static inline void add(float *total, float *err, float x) {
    float y = x - *err, t = *total + y;
    *err = (t - *total) - y;
    *total = t;
}

static bool coefficients(struct mx_filter *f, unsigned op, const struct mx_engine *e) {
    if (op < MX_LP || op > MX_N60) return true;
    float fc = op == MX_N50 ? 50 : op == MX_N60 ? 60 : e->p.cutoff;
    if (!(fc < 0.5f * e->rate)) return false;
    // Trapezoidal state-variable filter. Calculating the coefficients in
    // sine/cosine form avoids both tan(pi/2) and cancellation near DC.
    float u = 0.5f * fc / e->rate;
    float s = genwave_sin_turns(u), c = genwave_sin_turns(u + 0.25f);
    float inv_q = op == MX_N50 || op == MX_N60 ? 1.0f / 15 : 1 / e->p.q;
    float d = 1 / (1 + s * c * inv_q);
    f->a = c * c * d;
    f->b = s * c * d;
    f->c = s * s * d;
    f->last = inv_q;
    return true;
}

static void clear_span(struct mx_span *s) { s->lo = 1e30f; s->hi = -1e30f; }

void mx_begin(struct mx_engine *e, const struct mx_formula f[MX_LANES], const struct mx_params *p,
              float rate, unsigned previous, const float dc[2]) {
    memset((char *)e + offsetof(struct mx_engine, power), 0, sizeof *e - offsetof(struct mx_engine, power));
    e->rate = rate;
    e->p = *p;
    e->history = previous;
    for (int k = 0; k < MX_LANES; ++k) {
        e->formula[k] = f[k];
        e->dc[k] = dc ? dc[k] : 0;
        if (!f[k].op) continue;
        struct mx_lane *l = &e->lane[k];
        memset(&l->stats, 0, sizeof *l - offsetof(struct mx_lane, stats));
        l->stats.first = l->stats.last = -1;
        l->stats.unit = (uint8_t)result_unit(f[k]);
        l->col = -1;
        if (!previous || (f[k].op != MX_AVG && f[k].op != MX_ENV))
            for (int i = 0; i < MX_COLS; ++i) clear_span(&l->span[i]);
        if (f[k].op == MX_POWER) e->use_power = true;
        if (!coefficients(l->filter, f[k].op, e) || !coefficients(l->filter + 1, f[k].post, e)) {
            l->blocked = true;
            l->stats.flags |= MX_NYQUIST;
        }
    }
}

static inline float past(const struct mx_filter *f, int n, int taps) {
    int i = (int)f->head - n - 1;
    return f->history[i < 0 ? i + taps : i];
}

static float median(const struct mx_filter *f, int count) {
    float a[MX_TAPS];
    for (int i = 0; i < count; ++i) {
        float v = f->history[i];
        int j = i;
        while (j > 0 && a[j - 1] > v) { a[j] = a[j - 1]; --j; }
        a[j] = v;
    }
    return (count & 1) ? a[count / 2] : (a[count / 2] + a[count / 2 - 1]) * 0.5f;
}

static float moving(struct mx_filter *f, unsigned op, float x, int taps, float rate) {
    if (op == MX_SG || op == MX_SDIFF) taps = 5;
    float old = f->history[f->head];
    bool full = f->filled == taps;
    f->history[f->head] = x;
    if (++f->head == taps) f->head = 0;
    if (!full) ++f->filled;
    if (op == MX_RMS || op == MX_BOX) {
        if (full) add(&f->sum, &f->compensation, -(op == MX_RMS ? old * old : old));
        add(&f->sum, &f->compensation, op == MX_RMS ? x * x : x);
        float mean = f->sum / f->filled;
        return op == MX_RMS ? root(mean > 0 ? mean : 0) : mean;
    }
    if (op == MX_MEDIAN) return median(f, f->filled);
    if (op == MX_PP) {
        float lo = x, hi = x;
        for (int j = 0; j < f->filled; ++j) {
            if (f->history[j] < lo) lo = f->history[j];
            if (f->history[j] > hi) hi = f->history[j];
        }
        return hi - lo;
    }
    // Causal five-point quadratic fit, centred two samples behind the input.
    if (f->filled < 5) return BAD;
    float a = past(f, 4, 5), b = past(f, 3, 5), c = past(f, 2, 5), d = past(f, 1, 5);
    if (op == MX_SDIFF) return ((d - b) + 2 * (x - a)) * (rate * 0.1f);
    return (-3 * (a + x) + 12 * (b + d) + 17 * c) * (1.0f / 35);
}

CODE_PATH(HOT) static float evaluate(struct mx_filter *f, unsigned op, float x, float y, float ref,
                                    const struct mx_engine *e, float dc) {
    const struct mx_params *p = &e->p;
    switch (op) {
    case MX_ADD: return x + y;
    case MX_SUB: return x - y;
    case MX_RSUB: return y - x;
    case MX_MUL: return x * y;
    case MX_DIV: return y == 0 ? BAD : x / y;
    case MX_MIN: return x < y ? x : y;
    case MX_MAX: return x > y ? x : y;
    case MX_MEAN: return (x + y) * 0.5f;
    case MX_INV: return -x;
    case MX_ABS: return ABS(x);
    case MX_SQUARE: return x * x;
    case MX_ROOT: return x >= 0 ? root(x) : BAD;
    case MX_LOG: return x != 0 ? 8.68588964f * genwave_ln(ABS(x) / p->reference) : BAD;
    case MX_GAIN: return p->gain * x + p->bias;
    case MX_MATCH: return x - (p->gain * y + p->bias);
    case MX_REF: return ref;
    case MX_COMPARE: return x - ref;
    case MX_REFDIV: return ref == 0 ? BAD : x / ref;
    case MX_IMPEDANCE: return y == 0 ? BAD : (x / y) * p->ohms;
    case MX_DIFF: {
        float v = f->filled ? (x - f->last) * e->rate : BAD;
        f->last = x;
        f->filled = 1;
        return v;
    }
    case MX_INT: case MX_ACINT:
        if (op == MX_ACINT) x -= dc;
        if (f->filled) add(&f->sum, &f->compensation, (x + f->last) * 0.5f / e->rate);
        f->last = x;
        f->filled = 1;
        return f->sum;
    case MX_RMS: case MX_BOX: case MX_PP: case MX_MEDIAN: case MX_SDIFF: case MX_SG:
        return moving(f, op, x, p->taps, e->rate);
    case MX_EMA:
        if (!f->filled) f->state = x;
        else f->state += (x - f->state) * (2.0f / (p->taps + 1));
        f->filled = 1;
        return f->state;
    case MX_LP: case MX_HP: case MX_BP: case MX_NOTCH: case MX_N50: case MX_N60: {
        if (!f->filled) { f->filled = 1; f->z = x; }
        float v = x - f->z, bp = f->a * f->state + f->b * v;
        float lp = f->z + f->b * f->state + f->c * v;
        f->state = 2 * bp - f->state;
        f->z = 2 * lp - f->z;
        float notch = x - f->last * bp;
        return op == MX_LP ? lp : op == MX_HP ? notch - lp : op == MX_BP ? bp * f->last : notch;
    }
    case MX_POWER: return x * (y / p->ohms);
    default: return x;
    }
}

// Hysteresis qualifies each crossing, but its timestamp uses the unshifted
// mid-level, interpolated between the original samples.
static void edges(struct mx_edges *r, float x, unsigned i) {
    if (!r->have) {
        r->low = r->high = r->prev = x;
        r->have = true;
        return;
    }
    if (x > r->high) r->high = x;
    if (x < r->low) r->low = x;
    float m = (r->low + r->high) * 0.5f, h = (r->high - r->low) * 0.1f;
    if (x < m - h) { r->armed = true; r->pending = false; }
    if (r->armed && x >= m && r->prev < m) {
        r->candidate = (float)i - (x - m) / (x - r->prev);
        r->pending = true;
    }
    if (r->pending && x > m + h) {
        if (r->n) {
            float period = r->candidate - r->last;
            if (r->n == 1 || period < r->shortest) r->shortest = period;
            if (period > r->longest) r->longest = period;
        }
        r->last = r->candidate;
        if (r->n < 1) r->first = r->last;
        r->n++;
        r->armed = r->pending = false;
    }
    r->prev = x;
}

static inline float mx_edge_frequency(const struct mx_edges *r, float rate) {
    // Reject competing edge trains, e.g. a difference of unrelated inputs.
    // The first crossing can be biased while the hysteresis range settles.
    if (r->n < 2 || r->shortest < 2 || r->longest > 1.20f * r->shortest + 0.5f) return BAD;
    return rate * (float)(r->n - 1) / (r->last - r->first);
}

static inline void finish_column(struct mx_lane *l, unsigned op, unsigned history) {
    if (l->col < 0) return;
    struct mx_span *d = l->span + l->col, c = l->column;
    if (history && d->lo <= d->hi && c.lo <= c.hi) {
        if (op == MX_ENV) {
            if (d->lo < c.lo) c.lo = d->lo;
            if (d->hi > c.hi) c.hi = d->hi;
        } else if (op == MX_AVG) {
            float a = 1.0f / (history >= 15 ? 16 : history + 1);
            c.lo = d->lo + a * (c.lo - d->lo);
            c.hi = d->hi + a * (c.hi - d->hi);
        }
    }
    *d = c;
}

// A missing operand breaks the time series. The next valid interval must
// not differentiate, integrate or smooth across that gap. Keep biquad
// coefficients (including inv_q in last), discard only active history.
static inline void discontinuity(struct mx_filter *f) {
    if (!f->filled) return;
    f->head = f->filled = 0;
    f->sum = f->compensation = f->state = f->z = 0;
}

static inline float pipeline(struct mx_filter *state, const struct mx_engine *e,
                             struct mx_formula f, float x, float y, float ref, bool missing) {
    if (missing) {
        discontinuity(state);
        if (f.post) discontinuity(state + 1);
        return BAD;
    }
    float v = evaluate(state, f.op, x, y, ref, e, e->dc[f.source]);
    if (f.post) {
        if (!OK(v)) {
            discontinuity(state + 1);
            return BAD;
        }
        v = evaluate(state + 1, f.post, v, 0, 0, e, 0);
    }
    return OK(v) && ABS(v) <= 1e16f ? v : BAD;
}

void mx_replay_begin(struct mx_engine *e) {
    for (int k = 0; k < MX_LANES; ++k) {
        struct mx_filter *bank = e->lane[k].filter;
        memset(bank, 0, sizeof e->lane[k].filter);
        coefficients(bank, e->formula[k].op, e);
        coefficients(bank + 1, e->formula[k].post, e);
    }
}

float mx_replay_value(struct mx_engine *e, int k,
                      float ch1, float ch2, float aligned, float ref) {
    struct mx_formula f = e->formula[k];
    if (!f.op || e->lane[k].blocked) return BAD;
    if (mx_binary(f.op)) ch2 = aligned;
    float x = f.source ? ch2 : ch1, y = f.source ? ch1 : ch2;
    bool missing = (f.op != MX_REF && !OK(x)) || (mx_binary(f.op) && !OK(y));
    return pipeline(e->lane[k].filter, e, f, x, y, ref, missing);
}

void mx_feed(struct mx_engine *e, int col, float ch1, float ch2, float ref, unsigned clipped) {
    mx_feed_pair(e, col, ch1, ch2, ch2, ref, clipped | ((clipped & 2) << 1));
}

CODE_PATH(HOT) void mx_feed_pair(struct mx_engine *e, int col, float ch1, float ch2, float aligned, float ref,
                                 unsigned clipped) {
    unsigned i = e->index++;
    if ((unsigned)col >= MX_COLS) return;
    for (unsigned k = 0; k < MX_LANES; ++k) {
        struct mx_formula f = e->formula[k];
        if (f.op <= MX_FFT) continue;
        struct mx_lane *l = &e->lane[k];
        if (l->blocked) continue;
        struct mx_stats *s = &l->stats;
        bool binary = mx_binary(f.op);
        float b = binary ? aligned : ch2;
        float x = f.source ? b : ch1, y = f.source ? ch1 : b;
        if (l->col != col) {
            finish_column(l, f.op, e->history);
            clear_span(&l->column);
            l->col = col;
        }
        if (f.op != MX_REF && (clipped & (binary ? 5U : 1U << f.source))) s->flags |= MX_CLIP;
        bool missing = (f.op != MX_REF && !OK(x)) || (binary && !OK(y));
        if (f.op == MX_POWER && !missing && (k == 0 || e->formula[0].op != MX_POWER)) {
            float a = y / e->p.ohms;
            add(&e->v2, &e->v_err, x * x);
            add(&e->i2, &e->i_err, a * a);
            add(&e->vi, &e->p_err, x * a);
            e->power_n++;
            edges(&e->volts, x, i);
            edges(&e->current, a, i);
        }
        float v = pipeline(l->filter, e, f, x, y, ref, missing);
        if (!OK(v)) {
            // A derivative or polynomial fit has a short invalid prefix.
            bool warm = f.op == MX_DIFF || f.op == MX_SDIFF || f.op == MX_SG ||
                        (l->filter[1].filled && (f.post == MX_DIFF || f.post == MX_SDIFF || f.post == MX_SG));
            if (missing) s->flags |= MX_GAP;
            else if (!warm || s->n) s->flags |= MX_DOMAIN;
            s->invalid++;
            l->have = false;
            l->edge = (struct mx_edges){0};
            continue;
        }
        if (v < l->column.lo) l->column.lo = v;
        if (v > l->column.hi) l->column.hi = v;
        if (!s->n || v < s->min) s->min = v;
        if (!s->n || v > s->max) s->max = v;
        add(&l->total, &l->sum_err, v);
        add(&l->squares, &l->sq_err, v * v);
        ++s->n;
        edges(&l->edge, v, i);
        float t = e->p.threshold;
        bool hit = e->p.event == MX_RISE ? l->have && l->prev < t && v >= t :
                   e->p.event == MX_FALL ? l->have && l->prev > t && v <= t :
                   e->p.event == MX_ABOVE ? v > t && (!l->have || l->prev <= t) :
                                            v < t && (!l->have || l->prev >= t);
        if (hit) {
            if (!s->events++) s->first = (int16_t)col;
            s->last = (int16_t)col;
            l->hits[col / 8] |= (uint8_t)(1U << (col % 8));
        }
        l->prev = v;
        l->have = true;
    }
}

void mx_end(struct mx_engine *e) {
    for (int k = 0; k < MX_LANES; ++k) {
        struct mx_lane *l = &e->lane[k];
        if (e->formula[k].op <= MX_FFT) continue;
        finish_column(l, e->formula[k].op, e->history);
        struct mx_stats *s = &l->stats;
        if (!s->n) s->flags |= MX_EMPTY;
        s->mean = s->n ? l->total / s->n : BAD;
        s->rms = s->n ? root(l->squares / s->n) : BAD;
        s->hz = mx_edge_frequency(&l->edge, e->rate);
    }
    if (!e->power_n) return;
    struct mx_power *p = &e->power;
    p->vrms = root(e->v2 / e->power_n);
    p->irms = root(e->i2 / e->power_n);
    p->watts = e->vi / e->power_n;
    p->va = p->vrms * p->irms;
    p->pf = p->va > 0 ? p->watts / p->va : BAD;
    if (p->pf > 1) p->pf = 1;
    if (p->pf < -1) p->pf = -1;
    p->energy = e->vi / e->rate;
    float hz = mx_edge_frequency(&e->volts, e->rate), other = mx_edge_frequency(&e->current, e->rate);
    p->cycle_energy = OK(hz) ? p->watts / hz : BAD;
    p->phase = p->delay = BAD;
    if (OK(hz) && OK(other) && ABS(hz - other) < 0.03f * hz) {
        float cycles = (e->current.last - e->volts.last) * (hz / e->rate);
        cycles -= (int)(cycles + (cycles < 0 ? -0.5f : 0.5f));
        p->phase = 360 * cycles;
        p->delay = cycles / hz;
    }
}

// An unknown trigger phase can put the first sample inside a rising edge.
// Use fixed midlevels from the whole block, with 40/60% hysteresis. Pair
// edges near the correlation lag so the boundary cannot add an entire period.
static float nearest_rise(const int8_t *p, unsigned n, int lo, int hi, float target) {
    int sum = lo + hi, span = hi - lo;
    if (!span) return BAD;
    int previous = 2 * p[0] - sum;
    bool armed = 5 * previous <= -span;
    float candidate = BAD, best = BAD;
    for (unsigned i = 1; i < n; ++i) {
        int v = 2 * p[i] - sum;
        if (5 * v <= -span) { armed = true; candidate = BAD; }
        if (armed && previous < 0 && v >= 0) candidate = i - (float)v / (v - previous);
        if (armed && 5 * v >= span && OK(candidate)) {
            if (!OK(best) || ABS(candidate - target) < ABS(best - target)) best = candidate;
            if (candidate >= target) break;
            armed = false;
        }
        previous = v;
    }
    return best;
}

// Normalised correlation on identical overlap for each lag. No assumption of
// equal probe gain or DC offset. The caller supplies up to 2048 raw samples.
bool mx_align(const int8_t *a, const int8_t *b, unsigned n, struct mx_alignment *r) {
    if (n < 2 * MX_SKEW + 16 || n > 2048) return false;
    int aa = 0, sa = 0, bb = 0, sb = 0;
    int al = 127, ah = -128, bl = 127, bh = -128;
    const int size = (int)n - 2 * MX_SKEW;
    for (unsigned i = 0; i < n; ++i) {
        if (a[i] < al) al = a[i];
        if (a[i] > ah) ah = a[i];
        if (b[i] < bl) bl = b[i];
        if (b[i] > bh) bh = b[i];
        if (i >= MX_SKEW && i < n - MX_SKEW) { aa += a[i] * a[i]; sa += a[i]; }
        if (i < (unsigned)size) { bb += b[i] * b[i]; sb += b[i]; }
    }
    float count = (float)size, va = (float)aa - (float)sa * sa / count;
    if (va < count * 0.25f) return false;
    int best = 0;
    float score = -2, gain = 0, offset = 0;
    float previous = -2, left = -2, right = -2;
    for (int lag = -MX_SKEW; lag <= MX_SKEW; ++lag) {
        const int8_t *x = a + MX_SKEW, *y = b + (lag + MX_SKEW);
        // Adjacent lags share every B sample except the two end points.
        if (lag > -MX_SKEW) {
            int out = y[-1], in = y[size - 1];
            sb += in - out;
            bb += in * in - out * out;
        }
        int ab = 0, i = 0;
        for (; i + 3 < size; i += 4)
            ab += x[i] * y[i] + x[i+1] * y[i+1] + x[i+2] * y[i+2] + x[i+3] * y[i+3];
        for (; i < size; ++i) ab += x[i] * y[i];
        float vb = (float)bb - (float)sb * sb / count, cov = (float)ab - (float)sa * sb / count;
        float c = vb < count * 0.25f ? -2 : cov / root(va * vb);
        if (c > 1) c = 1;
        if (lag == best + 1) right = c;
        if (c > score + 1e-5f || (ABS(c - score) <= 1e-5f && lag * lag < best * best)) {
            best = lag;
            score = c;
            left = previous;
            gain = cov / vb;
            offset = ((float)sa - gain * sb) / count;
        }
        previous = c;
    }
    if (score < 0.3f) return false;
    float x = (float)best;
    if (best > -MX_SKEW && best < MX_SKEW && left > -2 && right > -2) {
        float d = left + right - 2 * score;
        if (d < -1e-6f && score >= left && score >= right) x += 0.5f * (left - right) / d;
    }
    float ea = nearest_rise(a, n, al, ah, 0.5f * (n - x));
    float eb = OK(ea) ? nearest_rise(b, n, bl, bh, ea + x) : BAD;
    float edge = eb - ea;
    *r = (struct mx_alignment){x, score, gain, offset, ABS(edge) <= MX_SKEW + 0.5f ? edge : BAD};
    return true;
}
