#include "analysis.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define CHECK(condition) do { if (!(condition)) { puts(#condition); return 1; } } while (0)

int main(void) {
    int8_t a[ANALYSIS_N], b[ANALYSIS_N];
    float scratch[ANALYSIS_N], power[ANALYSIS_BINS];
    struct analysis_tone tone;
    struct analysis_transfer gain;
    for (int off = 0; off < 2; off++) {
        double bin = 29 + 0.3 * off;
        for (int i = 0; i < ANALYSIS_N; i++) {
            double t = 6.283185307179586 * bin * i / ANALYSIS_N;
            a[i] = (int8_t)lround(10 + 80 * sin(t) + 8 * sin(2 * t));
            b[i] = (int8_t)lround(-5 + 40 * (sin(t) - cos(t)));
        }
        for (unsigned window = 0; window < 3; window++) {
            bool clipped = analysis_power(a, window, scratch, power, 0);
            analysis_peaks(power, window, clipped, &tone);
            CHECK(tone.peaks[0] == 29);
            if (!off) CHECK(fabs(tone.db + 1.9382) < 0.05);
            if (window != 1) {
                CHECK(fabs(tone.bin - bin) < 0.04);
                CHECK(fabs(tone.thd - 10) < 0.3);
                CHECK(fabs(tone.thdn - 10) < 0.4);
                CHECK(fabs(tone.sinad - 20) < 0.4 && fabs(tone.enob - 3.03) < 0.1);
            }
        }
        CHECK(analysis_gain(a, b, 1, tone.bin, &gain));
        CHECK(fabs(gain.gain_db + 3.0103) < 0.05 && fabs(gain.phase_deg + 45) < 0.5);
        CHECK(analysis_gain(a, a, 1, tone.bin, &gain));
        CHECK(fabs(gain.gain_db) < 0.01 && fabs(gain.phase_deg) < 0.01);
        CHECK(!analysis_power_pair(a, a, 1, 0, scratch, power, 0));
        analysis_peaks(power, 0, false, &tone);
        CHECK(tone.thdn < 0 && !tone.peaks[0]);
        a[0] = 127;
        bool clipped = analysis_power(a, 0, scratch, power, 0);
        analysis_peaks(power, 0, clipped, &tone);
        CHECK(tone.thd < 0 && !analysis_gain(a, b, 1, tone.bin, &gain));
    }
    memset(a, 13, sizeof a);
    float first = power[29];
    analysis_power(a, 0, scratch, power, 1);
    CHECK(fabsf(power[29] - first / 2) < 0.00001f);
    analysis_power(a, 0, scratch, power, 0);
    analysis_peaks(power, 0, false, &tone);
    CHECK(!tone.peaks[0] && !analysis_gain(a, b, 1, 29, &gain));
    return 0;
}
