#include "math_fft.h"
#include "genwave.h"
#include "hot.h"
#include <stddef.h>
#include <string.h>

#define BAD __builtin_nanf("")
#define ABS(x) __builtin_fabsf(x)
#define DB_SCALE (4.34294482f * 128)

static float window_at(unsigned win, float t) {
    if (win == MF_RECT) return 1;
    float c = genwave_sin_turns(t + 0.25f);
    if (win == MF_BLACKMAN) return 0.34f - 0.5f * c + 0.16f * c * c;
    if (win == MF_HAMMING) return 0.54f - 0.46f * c;
    if (win == MF_FLATTOP) {
        float c2 = 2 * c * c - 1;
        return 0.21557895f - 0.41663158f * c + 0.277263158f * c2 -
               0.083578947f * c * (2 * c2 - 1) + 0.006947368f * (2 * c2 * c2 - 1);
    }
    return 0.5f - 0.5f * c;
}

struct planes { uint8_t *lo; int8_t *hi, *end; int count; };

static inline int8_t *upper(const struct planes *a, int i) {
    return i < a->count ? &a->hi[i] : &a->end[i - a->count];
}

static inline int sample(const struct planes *a, int i) {
    return a->lo[i] + 256 * (int)*upper(a, i);
}

static inline void put(const struct planes *a, int i, int v) {
    a->lo[i] = (uint8_t)v;
    *upper(a, i) = (int8_t)((uint16_t)v >> 8);
}

static inline int quantize(float x) { return (int)(x + (x < 0 ? -0.5f : 0.5f)); }

static inline void store(const struct planes *a, int i, float value, int *peak) {
    int x = quantize(value);
    put(a, i, x);
    int level = x < 0 ? -x : x;
    if (level > *peak) *peak = level;
}

// Packed even/odd real FFT. Use the M4F for twiddles and products. Scale
// the entire stage from its actual previous peak before rounding to Q15.
// Each butterfly output component is bounded by (1+sqrt(2))*peak.
CODE_PATH(HOT) static float transform(const struct planes *a, int n, int peak) {
    for (int i = 0, rev = 0; i < n; i += 2) {
        if (i < rev) {
            int x = sample(a, i), y = sample(a, i + 1);
            put(a, i, sample(a, rev)); put(a, i + 1, sample(a, rev + 1));
            put(a, rev, x); put(a, rev + 1, y);
        }
        for (int bit = n / 2; bit > 1; bit >>= 1) {
            rev ^= bit;
            if (rev & bit) break;
        }
    }
    float gain = 1;
    for (int half = 2; half < n; half *= 2) {
        float scale = peak ? 13560.0f / peak : 1;
        gain *= scale;
        peak = 0;
        for (int j = 0; j < half; j += 2) {
            float t = (float)j / (2 * half);
            float c = genwave_sin_turns(t + 0.25f) * scale, s = genwave_sin_turns(t) * scale;
            for (int i = j; i < n; i += 2 * half) {
                int k = i + half;
                float x = (float)sample(a, k), y = (float)sample(a, k + 1);
                float r = c * x + s * y, b = c * y - s * x;
                float re = scale * sample(a, i), im = scale * sample(a, i + 1);
                store(a, i, re + r, &peak); store(a, i + 1, im + b, &peak);
                store(a, k, re - r, &peak); store(a, k + 1, im - b, &peak);
            }
        }
    }
    return gain;
}

float mf_power(int db) { return db <= MF_FLOOR ? 0 : genwave_exp((float)db / DB_SCALE); }

static inline int16_t db_of(float power) {
    return power > 1e-16f ? (int16_t)quantize(DB_SCALE * genwave_ln(power)) : MF_FLOOR;
}

float mf_amplitude(const struct mf_workspace *w, float db, unsigned unit) {
    if (unit == M_FFT_DBFS) return db;
    // Full scale in the existing FFT1 wire format is 4 vertical divisions peak.
    float peak = 4 * w->vdiv;
    if (unit == M_FFT_DBV) return db + 8.68588964f * genwave_ln(peak * 0.70710678f);
    if (db <= -160) return 0;
    return genwave_exp(db * 0.11512925465f) * peak * (unit == M_FFT_RMS ? 0.70710678f : 1);
}

int mf_peak(const struct mf_workspace *w, int first, int end) {
    int best = first;
    for (int i = first + 1; i < end; ++i) if (w->db[i] > w->db[best]) best = i;
    return best;
}

void mf_range(const struct mf_workspace *w, int zoom, int center, int *first, int *end) {
    int bins = w->n / 2, width = bins >> zoom;
    if (width < 8) width = 8;
    if (width > bins) width = bins;
    if (!center) center = bins / 2;
    int lo = center - width / 2;
    if (lo < 0) lo = 0;
    if (lo > bins - width) lo = bins - width;
    *first = lo;
    *end = lo + width;
}

int mf_column(const struct mf_workspace *w, int first, int end, int x, int width) {
    int a = first + x * (end - first) / width;
    int b = first + (x + 1) * (end - first) / width;
    return mf_peak(w, a, b);
}

int mf_x(int bin, int first, int end) {
    int width = end - first;
    if (width < MF_COLS) return (bin - first) * MF_COLS / width;
    // Invert the half-open groups in mf_column. The centre of a bin
    // can round to its neighbour for non-integral bins per pixel.
    return ((bin - first + 1) * MF_COLS - 1) / width;
}

int16_t mf_project(const struct mf_workspace *w, int first, int end, int x) {
    int width = end - first;
    if (width >= MF_COLS) return w->db[mf_column(w, first, end, x, MF_COLS)];
    // Screen x belongs to the bin whose left edge rounds down to x or
    // earlier. Hit every measured level exactly, including narrow peaks.
    int k = first + ((x + 1) * width - 1) / MF_COLS;
    if (k + 1 >= end) return w->db[k];
    int lo = mf_x(k, first, end), hi = mf_x(k + 1, first, end);
    return (int16_t)(w->db[k] + (w->db[k + 1] - w->db[k]) * (x - lo) / (hi - lo));
}

void mf_reference(struct mf_workspace *w, int first, int end) {
    w->compare = true;
    w->ref_first = (uint16_t)first;
    w->ref_end = (uint16_t)end;
    for (int x = 0; x < MF_COLS; ++x)
        w->reference[x] = mf_project(w, first, end, x);
}

void mf_waterfall(struct mf_workspace *w, int first, int end) {
    for (int x = 0; x < MF_WIDTH; ++x) {
        int bin = mf_column(w, first, end, x, MF_WIDTH);
        int v = 15 + w->db[bin] / (6 * 128);
        uint8_t level = (uint8_t)(v < 0 ? 0 : v > 15 ? 15 : v);
        uint8_t *p = &w->history[w->head][x / 2];
        if (x & 1) *p |= (uint8_t)(level << 4);
        else *p = level;
    }
    w->head = (uint8_t)((w->head + 1) % MF_ROWS);
    if (w->rows < MF_ROWS) ++w->rows;
}

static void analyze(struct mf_workspace *w, unsigned window, unsigned mode, bool clipped) {
    struct mf_result *r = &w->result;
    *r = (struct mf_result){.peak_db = BAD, .snr = BAD, .sinad = BAD, .enob = BAD,
                            .thd = BAD, .thdn = BAD, .clipped = clipped};
    for (int i = 0; i < MF_HARMONICS; ++i) r->harmonic[i] = BAD;
    int bins = w->n / 2;
    const int16_t *p = w->db;
    for (int k = 1; k < bins; ++k) {
        if (p[k] <= p[k - 1] || (k + 1 < bins && p[k] < p[k + 1]) || p[k] < -90 * 128) continue;
        for (int i = 0; i < 5; ++i) {
            if (p[k] <= p[r->peaks[i]]) continue;
            for (int j = 4; j > i; --j) r->peaks[j] = r->peaks[j - 1];
            r->peaks[i] = (uint16_t)k;
            break;
        }
    }
    int k = r->peaks[0];
    if (!k) return;
    // Periodic window ENBW in bins. Main-lobe integration avoids scalloping
    // in the reported tone amplitude. Keep the per-bin display calibrated.
    static const float enbw[] = {1.5f, 1, 1.7267574f, 3.7702464f, 1.3628258f};
    static const uint8_t margin[] = {3, 1, 3, 5, 2};
    int width = margin[window];
    float signal = 0, moment = 0;
    for (int i = -width; i <= width; ++i) {
        if (k + i < 1 || k + i >= bins) continue;
        float v = mf_power(p[k + i]);
        signal += v;
        moment += v * i;
    }
    float fraction = moment / signal;
    if (k <= width || k + width >= bins || window == MF_RECT || ABS(fraction) > 0.6f || mode >= M_FFT_HOLD) fraction = 0;
    r->peak_bin = (float)k + fraction;
    r->peak_db = k <= width || k + width >= bins || mode >= M_FFT_HOLD ?
                 p[k] / 128.0f : 4.34294482f * genwave_ln(signal / enbw[window]);
    r->harmonic[0] = 0;
    if (k <= 2 * width || k + width >= bins) return;
    float noise = 0, harmonics = 0, harmonic = 0;
    int h = 2, center = quantize(2 * r->peak_bin);
    // Count each bin once. Never subtract nearly equal large powers to find noise.
    for (int i = 1; i < bins; ++i) {
        if (i >= k - width && i <= k + width) continue;
        float v = mf_power(p[i]);
        if (h <= MF_HARMONICS && center + width < bins && i >= center - width) {
            harmonic += v;
            if (i == center + width) {
                r->harmonic[h - 1] = harmonic > 0 ? 4.34294482f * genwave_ln(harmonic / signal) : -160;
                harmonics += harmonic;
                harmonic = 0;
                center = quantize((float)++h * r->peak_bin);
            }
        } else noise += v;
    }
    // A held trace mixes different records. Rectangular and off-bin Hamming
    // spectra can have large leakage. Suppress misleading precision.
    if (clipped || mode >= M_FFT_HOLD || window == MF_RECT ||
        (window == MF_HAMMING && ABS(fraction) > 0.05f)) return;
    if (h > 2) r->thd = harmonics > 0 ? 100 * genwave_exp(0.5f * genwave_ln(harmonics / signal)) : 0;
    if (noise > 0) r->snr = -4.34294482f * genwave_ln(noise / signal);
    float residual = noise + harmonics;
    if (residual > 0) {
        float log_ratio = genwave_ln(residual / signal);
        r->thdn = 100 * genwave_exp(0.5f * log_ratio);
        r->sinad = -4.34294482f * log_ratio;
        r->enob = (r->sinad - 1.76f) / 6.02f;
    }
}

void mf_transform(struct mf_workspace *w, int8_t *buf, int n, float ratio, unsigned window,
                  unsigned mode, bool reset) {
    struct planes a = {(uint8_t *)buf, buf + n, w->tail, (int)DEEP_BUF_LEN - n};
    int sa = 0, sb = 0;
    bool clipped = false;
    for (int i = 0; i < n; ++i) {
        int x = buf[i], y = ratio ? *upper(&a, i) : 0;
        clipped |= x == -128 || x == 127 || y == -128 || y == 127;
        sa += x; sb += y;
    }
    float ma = (float)sa / n, mb = (float)sb / n;
    float largest = 0;
    for (int i = 0; i < n; ++i) {
        float value = (buf[i] - ma) - (ratio ? (*upper(&a, i) - mb) * ratio : 0);
        if (ABS(value) > largest) largest = ABS(value);
    }
    float scale = largest > 0 ? 32000 / largest : 1, weight = 0;
    int peak = 0;
    for (int i = 0; i < n; ++i) {
        float v = (buf[i] - ma) - (ratio ? (*upper(&a, i) - mb) * ratio : 0);
        float win = window_at(window, (float)i / n);
        store(&a, i, v * scale * win, &peak);
        weight += win;
    }
    float norm = 1 / (100 * weight * scale * transform(&a, n, peak));
    if (w->n != n) reset = true;
    if (reset) {
        w->average = w->rows = w->head = 0;
        w->marker[0] = w->marker[1] = 0;
        w->compare = false;
    }
    w->n = (uint16_t)n;
    unsigned count = mode == M_FFT_AVG4 ? 4 : mode == M_FFT_AVG16 ? 16 : 1;
    if (w->average < count) ++w->average;
    // Never mix a clipped frame into a subsequent clean RMS average.
    // Hold modes retain all earlier extrema until explicitly reset.
    if (!reset && count > 1 && (clipped || w->result.clipped)) w->average = 1;
    if (!reset && mode >= M_FFT_HOLD) clipped |= w->result.clipped;
    w->db[0] = MF_FLOOR;
    for (int k = 1; k < n / 2; ++k) {
        int j = k * 2, m = n - j;
        float c = genwave_sin_turns((float)k / n + 0.25f), s = genwave_sin_turns((float)k / n);
        float re = (float)sample(&a, j), im = (float)sample(&a, j + 1);
        float re2 = (float)sample(&a, m), im2 = (float)sample(&a, m + 1);
        float r = (re + re2 + c * (im + im2) + s * (re2 - re)) * norm;
        float b = (im - im2 + c * (re2 - re) - s * (im + im2)) * norm;
        float power = r * r + b * b;
        if (w->average > 1) power = (power + (w->average - 1) * mf_power(w->db[k])) / w->average;
        int16_t db = db_of(power);
        if (!reset && ((mode == M_FFT_HOLD && db < w->db[k]) || (mode == M_FFT_MIN && db > w->db[k]))) continue;
        w->db[k] = db;
    }
    analyze(w, window, mode, clipped);
    if (reset) w->marker[0] = w->result.peaks[0] ? w->result.peaks[0] : 1;
    if (reset) w->marker[1] = w->result.peaks[1] ? w->result.peaks[1] : (uint16_t)(n / 4);
}
