#include "math_fft.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static int checks, failures;
static int n, window;
static struct mf_workspace w;
static int8_t buf[DEEP_BUF_LEN];
static const float tau = 6.28318530718f;
#define CHECK(x) do { ++checks; if (!(x)) { if (failures++ < 20) fprintf(stderr, "%d %d win %d: %s\n", __LINE__, n, window, #x); } } while (0)
#define NEAR(a,b,t) CHECK(fabsf((a)-(b)) < (t))

static void wave(float bin, float peak, float harmonic, bool pair) {
    for (int i = 0; i < n; ++i) {
        float phase = (tau * bin * i) / n;
        buf[i] = (int8_t)lroundf(7.0f + peak * (sinf(phase) + harmonic * sinf(2 * phase)));
        if (pair) {
            if ((unsigned)(n + i) < DEEP_BUF_LEN) buf[n + i] = buf[i];
            else w.tail[n + i - DEEP_BUF_LEN] = buf[i];
        }
    }
}

static void check_tones(void) {
    w.vdiv = 0.5f;
    for (n = 512; n <= MF_MAX; n *= 2) {
        for (window = 0; window < 5; ++window) {
            wave(31, 50, 0.1f, false);
            mf_transform(&w, buf, n, 0, window, M_FFT_LIVE, true);
            struct mf_result *r = &w.result;
            CHECK(r->peaks[0] == 31 && !r->clipped);
            NEAR(r->peak_bin, 31, 0.05f);
            NEAR(r->peak_db, -6.0206f, 0.08f);
            NEAR(mf_amplitude(&w, r->peak_db, M_FFT_DBV), -3.0103f, 0.08f);
            NEAR(mf_amplitude(&w, r->peak_db, M_FFT_PEAK), 1, 0.01f);
            NEAR(mf_amplitude(&w, r->peak_db, M_FFT_RMS), 0.70710678f, 0.01f);
            NEAR(r->harmonic[1], -20, 0.5f);
            if (window != MF_RECT) {
                NEAR(r->thd, 10, 0.5f);
                NEAR(r->thdn, 10, 0.5f);
                NEAR(r->sinad, 20, 0.6f);
                NEAR(r->enob, 3.03f, 0.1f);
                CHECK(r->snr > 36 && r->snr < 48);
                wave(32.375f, 83, 0, false);
                mf_transform(&w, buf, n, 0, window, M_FFT_LIVE, true);
                NEAR(r->peak_bin, 32.375f, 0.06f);
                NEAR(r->peak_db, -1.6184f, 0.08f);
            } else CHECK(isnan(r->thd));
            wave(31, 50, 0, true);
            mf_transform(&w, buf, n, 1, window, M_FFT_LIVE, true);
            CHECK(!r->peaks[0] && isnan(r->peak_db));
            for (int i = 0; i < n / 2; ++i) CHECK(w.db[i] == MF_FLOOR);
            wave(31, 80, 0, true);
            mf_transform(&w, buf, n, 0.5f, window, M_FFT_LIVE, true);
            NEAR(r->peak_db, -7.9588f, 0.08f);
        }
    }
}

static void compare_direct(void) {
    n = 4096;
    static int8_t time[MF_MAX];
    unsigned seed = 17;
    for (int i = 0; i < n; ++i) {
        seed = 1664525U * seed + 1013904223U;
        time[i] = buf[i] = (int8_t)((seed >> 24) - 128U);
    }
    mf_transform(&w, buf, n, 0, MF_RECT, M_FFT_LIVE, true);
    for (int k = 1; k < n / 2; k += 7) {
        double re = 0, im = 0;
        for (int i = 0; i < n; ++i) {
            double phi = 6.283185307179586 * k * i / n;
            re += time[i] * cos(phi);
            im -= time[i] * sin(phi);
        }
        float amplitude = (float)(2 * sqrt(re * re + im * im) / (100 * n));
        NEAR(sqrtf(mf_power(w.db[k])), amplitude, 0.00012f);
    }
}

static void compare_modes(void) {
    n = MF_MAX;
    for (int mode = 0; mode <= M_FFT_MIN; ++mode) {
        for (int j = 0; j < 2; ++j) {
            wave(137, j ? 20 : 80, 0, false);
            mf_transform(&w, buf, n, 0, MF_HANN, mode, j == 0);
        }
        float expected = mode == M_FFT_HOLD ? 0.64f : mode == M_FFT_AVG4 || mode == M_FFT_AVG16 ? 0.34f : 0.04f;
        NEAR(mf_power(w.db[137]), expected, 0.003f);
        if (mode >= M_FFT_HOLD) CHECK(isnan(w.result.thd));
    }
    wave(137, 80, 0.05f, false);
    buf[n - 1] = -128;
    mf_transform(&w, buf, n, 0, MF_HANN, M_FFT_LIVE, true);
    CHECK(w.result.clipped && isnan(w.result.thd) && isnan(w.result.snr));
    w.marker[0] = 0;
    w.marker[1] = 0;
    wave(137, 80, 0.05f, false);
    mf_transform(&w, buf, n, 0, MF_HANN, M_FFT_AVG4, false);
    CHECK(!w.result.clipped && w.average == 1 && w.marker[0] == 0 && w.marker[1] == 0);
    int a, b;
    mf_range(&w, 5, 137, &a, &b);
    CHECK(a == 105 && b == 169 && mf_peak(&w, a, b) == 137);
    mf_reference(&w, a, b);
    CHECK(w.compare && w.reference[150] == w.db[137]);
    for (int first = 3; first < 9; ++first) {
        for (int width = 8; width < 300; width += 5) {
            int end = first + width;
            for (int k = first; k < end; ++k) {
                int x = mf_x(k, first, end);
                CHECK(x >= 0 && x < 300 && mf_project(&w, first, end, x) == w.db[k]);
            }
        }
    }
    CHECK(mf_project(&w, a, b, 151) < w.db[137] && mf_project(&w, a, b, 151) > w.db[138]);
    // Every bin must put its marker on the column actually containing it.
    for (int width = MF_COLS; width <= n / 2; width += (width == MF_COLS ? 212 : width)) {
        int start = (n / 2 - width) / 3;
        for (int k = 0; k < width; ++k) {
            int x = mf_x(start + k, start, start + width);
            CHECK(x >= 0 && x < MF_COLS && x * width / MF_COLS <= k && k < (x + 1) * width / MF_COLS);
        }
    }
    for (int i = 0; i < 41; ++i) mf_waterfall(&w, a, b);
    CHECK(w.rows == MF_ROWS && w.head == 41 % MF_ROWS && w.history[0][MF_WIDTH / 4]);
    for (int i = 0; i <= 7; ++i) {
        for (int center = 0; center <= 2048; center += 37) {
            mf_range(&w, i, center, &a, &b);
            CHECK(a >= 0 && b <= n / 2 && b - a == (n / 2 >> i));
            CHECK(mf_column(&w, a, b, 299, 300) < b);
        }
    }
}

int main(void) {
    CHECK(sizeof w <= 8192);
    check_tones();
    compare_direct();
    compare_modes();
    printf("%d checks, %d failures, spectrum workspace %zu bytes\n", checks, failures, sizeof w);
    return failures != 0;
}
