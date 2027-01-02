#include "math_dsp.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { if (failures++ < 15) fprintf(stderr, "line %d: %s\n", __LINE__, #x); } } while (0)
#define NEAR(a,b,t) CHECK(fabsf((a)-(b)) < (t))
static struct mx_engine e;
static struct mx_params p;
static struct mx_formula f[2];
static const float tau = 6.28318530718f;
static void begin(int op, int post, int second, float rate) {
    f[0] = (struct mx_formula){op, post, 0, 0};
    f[1] = (struct mx_formula){second, 0, 0, 0};
    CHECK(mx_formula_valid(f[0]) && mx_formula_valid(f[1]));
    mx_begin(&e, f, &p, rate, 0, NULL);
}

static void arithmetic(void) {
    static const struct { int op; float value; const char *unit; } cases[] = {
        {MX_ADD, 6, "V"}, {MX_SUB, 2, "V"}, {MX_RSUB, -2, "V"}, {MX_MUL, 8, "V^2"}, {MX_DIV, 2, ""},
        {MX_INV, -4, "V"}, {MX_ABS, 4, "V"}, {MX_SQUARE, 16, "V^2"}, {MX_ROOT, 2, "sqrtV"},
        {MX_MIN, 2, "V"}, {MX_MAX, 4, "V"}, {MX_MEAN, 3, "V"}, {MX_GAIN, 7, "V"},
        {MX_LOG, 6.0206f, "dB"}, {MX_MATCH, 1, "V"}, {MX_REF, 3, "V"}, {MX_COMPARE, 1, "V"},
        {MX_REFDIV, 4.0f / 3, ""}, {MX_IMPEDANCE, 2, "ohm"}
    };
    p = mx_defaults();
    p.gain = 2; p.bias = -1; p.reference = 2;
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; ++i) {
        begin(cases[i].op, 0, 0, 100);
        mx_feed(&e, 77, 4, 2, 3, 0);
        mx_end(&e);
        struct mx_stats s = e.lane[0].stats;
        NEAR(s.mean, cases[i].value, 1e-4f);
        NEAR(s.rms, fabsf(cases[i].value), 1e-4f);
        CHECK(!strcmp(mx_unit_name(s.unit), cases[i].unit));
        CHECK(s.n == 1 && !s.flags);
    }
    begin(MX_SUB, MX_ABS, MX_ADD, 8000);
    for (int i = 0; i < 7500; ++i) {
        float x = i & 1 ? 17 : -13;
        mx_feed(&e, i / 25, x, x, 0, 0);
    }
    mx_end(&e);
    for (int x = 0; x < MX_COLS; ++x) {
        CHECK(e.lane[0].span[x].lo == 0 && e.lane[0].span[x].hi == 0);
        CHECK(e.lane[1].span[x].lo == -26 && e.lane[1].span[x].hi == 34);
    }
    begin(MX_DIV, 0, MX_ROOT, 100);
    mx_feed(&e, 0, 1, 2, 0, 2);
    mx_feed(&e, 1, -1, 0, 0, 0);
    mx_feed(&e, 2, 9, 3, 0, 0);
    mx_end(&e);
    CHECK(e.lane[0].stats.flags == (MX_DOMAIN | MX_CLIP) && e.lane[1].stats.flags == MX_DOMAIN);
    CHECK(e.lane[0].span[1].lo > e.lane[0].span[1].hi && e.lane[1].stats.n == 2);
    begin(MX_AVG, 0, MX_ENV, 100);
    for (int k = 0; k < 3; ++k) {
        mx_begin(&e, f, &p, 100, k, NULL);
        mx_feed(&e, 0, k - 1.0f, 0, 0, 0);
        mx_end(&e);
    }
    CHECK(e.lane[0].span[0].hi == 0 && e.lane[1].span[0].lo == -1 && e.lane[1].span[0].hi == 1);
}

static float response(int op, float fc, float hz) {
    p.cutoff = fc;
    p.q = 2;
    begin(op, 0, 0, 2000);
    for (int i = 0; i < 12000; ++i) mx_feed(&e, i / 40, sinf(tau * hz * (float)i / 2000), 0, 0, 0);
    mx_end(&e);
    float peak = 0;
    for (int i = 200; i < 300; ++i) if (e.lane[0].span[i].hi > peak) peak = e.lane[0].span[i].hi;
    return peak;
}

static void dsp(void) {
    p = mx_defaults(); p.taps = 5;
    begin(MX_DIFF, 0, MX_SDIFF, 100);
    for (int i = 0; i < 100; ++i) mx_feed(&e, i, (float)i, 0, 0, 0);
    mx_end(&e);
    NEAR(e.lane[0].stats.mean, 100, 1e-5f);
    NEAR(e.lane[1].stats.mean, 100, 1e-5f);
    CHECK(e.lane[1].stats.n == 96 && !e.lane[1].stats.flags);
    begin(MX_INT, 0, MX_ACINT, 100);
    mx_begin(&e, f, &p, 100, 0, (float[]){3, 0});
    for (int i = 0; i <= 100; ++i) mx_feed(&e, i, 3, 1, 0, 0);
    mx_end(&e);
    NEAR(e.lane[0].span[100].hi, 3, 1e-6f);
    CHECK(e.lane[1].stats.rms == 0);
    begin(MX_BOX, 0, MX_RMS, 100);
    for (int i = 0; i < 30; ++i) mx_feed(&e, i, (float)i, 0, 0, 0);
    mx_end(&e);
    NEAR(e.lane[0].span[29].hi, 27, 1e-6f);
    NEAR(e.lane[1].span[29].hi, sqrtf(731), 1e-5f);
    begin(MX_MEDIAN, 0, MX_PP, 100);
    for (int i = 0; i < 5; ++i) mx_feed(&e, i, i == 3 ? 98 : 3, 0, 0, 0);
    mx_end(&e);
    CHECK(e.lane[0].span[4].lo == 3 && e.lane[1].span[4].lo == 95);
    begin(MX_SG, 0, MX_EMA, 100);
    for (int i = 0; i < 8; ++i) mx_feed(&e, i, (float)(i * i), 0, 0, 0);
    mx_end(&e);
    NEAR(e.lane[0].span[7].hi, 25, 1e-5f);
    NEAR(e.lane[1].span[1].hi, 1.0f / 3, 1e-6f);
    CHECK(response(MX_LP, 100, 10) > 0.97f && response(MX_LP, 100, 500) < 0.05f);
    CHECK(response(MX_HP, 100, 10) < 0.05f && response(MX_HP, 100, 500) > 0.9f);
    CHECK(response(MX_BP, 100, 100) > 0.95f && response(MX_BP, 100, 5) < 0.1f);
    CHECK(response(MX_NOTCH, 100, 100) < 0.002f && response(MX_NOTCH, 100, 10) > 0.97f);
    CHECK(response(MX_N50, 200, 50) < 0.002f && response(MX_N60, 200, 60) < 0.002f);
    p.cutoff = 100;
    begin(MX_MUL, MX_LP, MX_HP, 200);
    mx_feed(&e, 10, 4, 5, 0, 0);
    mx_end(&e);
    CHECK(e.lane[0].stats.flags == (MX_EMPTY | MX_NYQUIST));
    CHECK(e.lane[1].stats.flags == (MX_EMPTY | MX_NYQUIST));
    begin(MX_SUB, MX_RMS, MX_MATCH, 1000);
    for (int i = 0; i < 200; ++i) mx_feed(&e, i, 1, 3, 0, 0);
    mx_end(&e);
    NEAR(e.lane[0].stats.mean, 2, 1e-6f);
}

static void power(void) {
    p = mx_defaults();
    p.ohms = 0.1f;
    begin(MX_POWER, 0, MX_PASS, 10000);
    for (int i = 0; i < 5000; ++i) {
        float t = tau * (float)(i % 100) / 100;
        mx_feed(&e, i / 20, 10 * sinf(t), 0.2f * sinf(t - tau / 6), 0, 0);
    }
    mx_end(&e);
    NEAR(e.power.vrms, sqrtf(50), 1e-4f);
    NEAR(e.power.irms, sqrtf(2), 1e-4f);
    NEAR(e.power.watts, 5, 0.001f);
    NEAR(e.power.va, 10, 0.001f);
    NEAR(e.power.pf, 0.5f, 1e-4f);
    NEAR(e.power.phase, 60, 0.3f);
    NEAR(e.power.energy, 2.5f, 0.001f);
    NEAR(e.power.cycle_energy, 0.05f, 1e-5f);
    NEAR(e.lane[1].stats.hz, 100, 0.02f);
    CHECK(e.lane[1].stats.events == 49 && e.lane[1].stats.first == 5);
    begin(MX_SUB, 0, MX_REFDIV, 10000);
    for (int i = 0; i < 5000; ++i)
        mx_feed(&e, i / 20, sinf(tau * (float)(i % 100) / 100), (i % 137) < 69 ? 0.75f : -0.75f, 0, 0);
    mx_end(&e);
    CHECK(isnan(e.lane[0].stats.hz));
    CHECK(e.lane[1].stats.flags == (MX_DOMAIN | MX_EMPTY));
    int8_t a[1024], b[1024];
    for (int i = 0; i < 1024; ++i) {
        a[i] = (int8_t)(40 * sinf(tau * i / 93));
        b[i] = i < 6 ? 0 : (int8_t)(a[i - 6] * 2 + 11);
    }
    struct mx_alignment r;
    CHECK(mx_align(a, b, 1024, &r));
    NEAR(r.samples, 6, 0.01f);
    NEAR(r.correlation, 1, 0.001f);
    NEAR(r.gain, 0.5f, 1e-6f);
    NEAR(r.bias, -5.5f, 1e-6f);
    NEAR(r.edge, 6, 0.01f);
    // Cross the edges of the acquisition at different phases and exercise
    // every lag, all four unroll tails and both ends of the search.
    for (int lag = -MX_SKEW; lag <= MX_SKEW; ++lag) {
        for (int phase = 0; phase < 4; ++phase) {
            int count = 1024 - phase;
            for (int i = 0; i < count; ++i) {
                int t = i + phase * 17;
                a[i] = (int8_t)(48 * sinf(tau * t / 101) + 9);
                b[i] = (int8_t)(48 * sinf(tau * (t - lag) / 101) + 9);
            }
            CHECK(mx_align(a, b, (unsigned)count, &r));
            NEAR(r.samples, lag, 0.02f);
            NEAR(r.edge, lag, 0.01f);
            NEAR(r.correlation, 1, 1e-5f);
        }
    }
    for (int i = 0; i < 1024; ++i) {
        a[i] = (int8_t)lroundf(25 * sinf(tau * (i + 4) / 100) + 50);
        b[i] = (int8_t)lroundf(20 * sinf(tau * (i + 4 - 6.25f) / 100) - 50);
    }
    CHECK(mx_align(a, b, 1024, &r));
    NEAR(r.samples, 6.25f, .25f);
    NEAR(r.edge, 6.25f, .7f);
    memset(b, 7, sizeof b);
    CHECK(!mx_align(a, b, 1024, &r));
}

static void broken_series(void) {
    p = mx_defaults();
    p.cutoff = 10;
    // A gap across two replay chunks must behave like the same gap in the
    // display pipeline. A large jump either side is not a very fast edge.
    static const int methods[] = {MX_DIFF, MX_SDIFF, MX_SG, MX_BOX, MX_RMS, MX_EMA, MX_MEDIAN, MX_LP, MX_INT};
    for (unsigned i = 0; i < sizeof methods / sizeof *methods; ++i) {
        int post = methods[i];
        begin(MX_DIV, post, MX_PASS, 100);
        for (int j = 0; j < 12; ++j) mx_feed(&e, j, j < 6 ? 1 : 40, j == 5 ? 0 : 1, 0, 0);
        mx_end(&e);
        CHECK(e.lane[0].stats.flags == MX_DOMAIN);
        CHECK(e.lane[1].stats.n == 12 && !e.lane[1].stats.flags);
        mx_replay_begin(&e);
        for (int j = 0; j < 12; ++j) {
            float v = mx_replay_value(&e, 0, j < 6 ? 1 : 40, 1, j == 5 ? 0 : 1, 0);
            struct mx_span s = e.lane[0].span[j];
            CHECK(isnan(v) ? s.hi < s.lo : s.lo == v && s.hi == v);
            if (j < 5) continue;
            int warm = post == MX_DIFF ? 1 : post == MX_SDIFF || post == MX_SG ? 4 : 0;
            if (j < 6 + warm) CHECK(isnan(v));
            else if (post == MX_DIFF || post == MX_SDIFF) CHECK(v == 0);
            else if (post == MX_INT) NEAR(v, (j - 6) * 0.4f, 1e-5f);
            else NEAR(v, 40, 1e-5f);
        }
    }
    begin(MX_DIV, MX_DIFF, MX_DIFF, 100);
    mx_feed(&e, 0, 1, 0, 0, 0);
    mx_end(&e);
    CHECK(e.lane[0].stats.flags == (MX_DOMAIN | MX_EMPTY));
    CHECK(e.lane[1].stats.flags == MX_EMPTY);
    begin(MX_DIFF, MX_BOX, MX_PASS, 100);
    mx_feed(&e, 0, 1, 0, 0, 0);
    mx_feed(&e, 1, 2, 0, 0, 0);
    mx_feed(&e, 2, NAN, 0, 0, 0);
    mx_feed(&e, 3, 40, 0, 0, 0);
    mx_feed(&e, 4, 39, 0, 0, 0);
    mx_end(&e);
    CHECK(e.lane[0].stats.n == 2 && e.lane[0].span[4].lo == -100);
}

static void independent_skew(void) {
    // Binary maths uses the aligned CH2. CH2 alone uses the original
    // samples, original clip flag and has no artificial gap at either end.
    p = mx_defaults();
    p.skew = 1;
    f[0] = (struct mx_formula){.op = MX_SUB};
    f[1] = (struct mx_formula){.op = MX_PASS, .source = 1};
    mx_begin(&e, f, &p, 100, 0, NULL);
    mx_feed_pair(&e, 0, 5, 1, 3, 0, 2);
    mx_feed_pair(&e, 1, 5, 3, NAN, 0, 0);
    mx_end(&e);
    CHECK(e.lane[0].stats.n == 1 && e.lane[0].stats.mean == 2);
    CHECK(e.lane[0].stats.flags == MX_GAP);
    CHECK(e.lane[1].stats.n == 2 && e.lane[1].stats.mean == 2);
    CHECK(e.lane[1].stats.flags == MX_CLIP);
    mx_replay_begin(&e);
    CHECK(mx_replay_value(&e, 0, 5, 1, 3, 0) == 2);
    CHECK(mx_replay_value(&e, 1, 5, 1, 3, 0) == 1);
}

int main(void) {
    arithmetic(); dsp(); power(); independent_skew(); broken_series();
    for (int i = -36; i <= 54; ++i) CHECK(mx_ceil(mx_step(i)) == i);
    CHECK(mx_params_valid(&p));
    p.cutoff = NAN;
    CHECK(!mx_params_valid(&p));
    CHECK(!mx_formula_valid((struct mx_formula){.op = MX_POWER, .post = MX_LOG}));
    CHECK(!mx_formula_valid((struct mx_formula){.op = MX_SUB, .post = MX_ADD}));
    CHECK(sizeof e <= 8192);
    printf("%d checks, %d failures, shared workspace %zu bytes\n", checks, failures, sizeof e);
    return failures != 0;
}
