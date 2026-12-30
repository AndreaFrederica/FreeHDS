// Packed even/odd real FFT. Reuse the generator's range-reduced maths on M4F.
#include "analysis.h"
#include "genwave.h"
#include <stddef.h>
#include "hot.h"

CODE_PATH(HOT) static float window_at(unsigned window, int i) {
    if (window == 1) return 1;
    float c = genwave_sin_turns((float)i / ANALYSIS_N + 0.25f);
    if (window == 2) return 0.34f - 0.5f * c + 0.16f * c * c;
    return 0.5f - 0.5f * c;
}

CODE_PATH(HOT) static float mean(const int8_t *samples) {
    int sum = 0;
    for (int i = 0; i < ANALYSIS_N; i++) sum += samples[i];
    return (float)sum / ANALYSIS_N;
}

CODE_PATH(HOT) static void transform(float *re, float *im) {
    for (int half = 1; half < ANALYSIS_BINS; half *= 2) {
        for (int j = 0; j < half; j++) {
            float turns = (float)j / (float)(2 * half);
            float c = genwave_sin_turns(turns + 0.25f), s = genwave_sin_turns(turns);
            for (int i = j; i < ANALYSIS_BINS; i += 2 * half) {
                int k = i + half;
                float r = c * re[k] + s * im[k], t = c * im[k] - s * re[k];
                re[k] = re[i] - r;
                im[k] = im[i] - t;
                re[i] += r;
                im[i] += t;
            }
        }
    }
}

static float energy(const float *p, int k, int width) {
    float sum = 0;
    for (int i = k - width; i <= k + width; i++) sum += p[i];
    return sum;
}

CODE_PATH(HOT) bool analysis_power(const int8_t *samples, unsigned window, float *scratch, float *p, unsigned previous) {
    return analysis_power_pair(samples, NULL, 0, window, scratch, p, previous);
}

CODE_PATH(HOT) bool analysis_power_pair(const int8_t *samples, const int8_t *other, float ratio, unsigned window,
                         float *scratch, float *p, unsigned previous) {
    float *re = scratch, *im = scratch + ANALYSIS_BINS;
    float dc = mean(samples), weight = 0;
    float reference = other ? mean(other) : 0;
    bool clipped = false;
    for (int i = 0, rev = 0; i < ANALYSIS_BINS; i++) {
        float a = window_at(window, 2 * i), b = window_at(window, 2 * i + 1);
        float even = samples[2 * i] - dc, odd = samples[2 * i + 1] - dc;
        if (other) {
            even -= (other[2 * i] - reference) * ratio;
            odd -= (other[2 * i + 1] - reference) * ratio;
        }
        re[rev] = even * a;
        im[rev] = odd * b;
        weight += a + b;
        for (int bit = ANALYSIS_BINS / 2; bit; bit >>= 1) {
            rev ^= bit;
            if (rev & bit) break;
        }
    }
    for (int i = 0; i < ANALYSIS_N; i++) {
        clipped |= samples[i] == 127 || samples[i] == -128;
        if (other) clipped |= other[i] == 127 || other[i] == -128;
    }
    transform(re, im);
    p[0] = 0;
    for (int k = 1; k < ANALYSIS_BINS; k++) {
        int m = ANALYSIS_BINS - k;
        float c = genwave_sin_turns((float)k / ANALYSIS_N + 0.25f);
        float s = genwave_sin_turns((float)k / ANALYSIS_N);
        float odd_r = im[k] + im[m], odd_i = re[m] - re[k];
        float r = re[k] + re[m] + c * odd_r + s * odd_i;
        float t = im[k] - im[m] + c * odd_i - s * odd_r;
        // Full scale is a sine with peak 100 ADC counts (four divisions).
        float power = (r * r + t * t) / (10000 * weight * weight);
        if (previous) p[k] += (power - p[k]) / (float)(previous + 1);
        else p[k] = power;
    }
    return clipped;
}

CODE_PATH(HOT) void analysis_peaks(const float *p, unsigned window, bool clipped, struct analysis_tone *tone) {
    *tone = (struct analysis_tone){.thd = -1, .thdn = -1};
    int width = window == 2 ? 3 : window == 1 ? 1 : 2;
    for (int k = 1; k < ANALYSIS_BINS; k++) {
        if (p[k] <= p[k - 1] || (k + 1 < ANALYSIS_BINS && p[k] < p[k + 1]) || p[k] < 1e-8f) continue;
        for (int i = 0; i < 5; i++) {
            if (p[k] <= p[tone->peaks[i]]) continue;
            for (int j = 4; j > i; j--) tone->peaks[j] = tone->peaks[j - 1];
            tone->peaks[i] = k;
            break;
        }
    }
    int k = tone->peaks[0];
    if (!k) return;
    float delta = 0;
    if (window != 1 && k + 1 < ANALYSIS_BINS && p[k - 1] > 0 && p[k + 1] > 0) {
        float l = genwave_ln(p[k - 1]), r = genwave_ln(p[k + 1]);
        float curvature = l + r - 2 * genwave_ln(p[k]);
        if (curvature < -1e-6f) delta = 0.5f * (l - r) / curvature;
    }
    tone->bin = (float)k + delta;
    tone->db = 4.34294482f * genwave_ln(p[k]);
    if (clipped || window == 1 || k <= 2 * width || k + width >= ANALYSIS_BINS) return;
    // Exclude DC and the fundamental's main lobe. Add the residual directly
    // to avoid losing small noise powers by subtracting nearly equal sums.
    float signal = energy(p, k, width), residual = 0;
    for (int i = 1; i < ANALYSIS_BINS; i++) {
        if (i < k - width || i > k + width) residual += p[i];
    }
    if (residual > 0) {
        float log_ratio = genwave_ln(residual / signal);
        tone->thdn = 100 * genwave_exp(0.5f * log_ratio);
        tone->sinad = -4.34294482f * log_ratio;
        tone->enob = (tone->sinad - 1.76f) / 6.02f;
    }
    if (2 * tone->bin + (float)width >= ANALYSIS_BINS - 0.5f) return;
    float harmonics = 0;
    for (int h = 2; h <= 9; h++) {
        int bin = (int)(tone->bin * (float)h + 0.5f);
        if (bin + width >= ANALYSIS_BINS) break;
        harmonics += energy(p, bin, width);
    }
    tone->thd = harmonics > 0 ? 100 * genwave_exp(0.5f * genwave_ln(harmonics / signal)) : 0;
}

// Phase of the cross spectrum in degrees, using atan on the smaller ratio.
static float angle(float x, float y) {
    float ax = __builtin_fabsf(x), ay = __builtin_fabsf(y);
    float z = ax > ay ? ay / ax : ax / ay;
    float a = z * (45 + 15.642f * (1 - z));
    if (ay > ax) a = 90 - a;
    if (x < 0) a = 180 - a;
    return y < 0 ? -a : a;
}

CODE_PATH(HOT) bool analysis_gain(const int8_t *a, const int8_t *b, float ratio, float bin, struct analysis_transfer *result) {
    if (bin < 3 || bin > ANALYSIS_BINS - 3 || ratio <= 0) return false;
    float da = mean(a), db = mean(b), ar = 0, ai = 0, br = 0, bi = 0;
    for (int i = 0; i < ANALYSIS_N; i++) {
        if (a[i] == 127 || a[i] == -128 || b[i] == 127 || b[i] == -128) return false;
        float t = bin * (float)i / ANALYSIS_N, w = window_at(0, i);
        float c = w * genwave_sin_turns(t + 0.25f), s = w * genwave_sin_turns(t);
        ar += (a[i] - da) * c;
        ai -= (a[i] - da) * s;
        br += (b[i] - db) * c;
        bi -= (b[i] - db) * s;
    }
    float pa = ar * ar + ai * ai, pb = br * br + bi * bi;
    if (pa < 512 * 512 || pb < 512 * 512) return false;
    result->gain_db = 4.34294482f * genwave_ln(pb / pa * ratio * ratio);
    result->phase_deg = angle(ar * br + ai * bi, ar * bi - ai * br);
    return true;
}
