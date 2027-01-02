// Streaming maths for a coherent record. All values are SI, including the
// offsets and gains. Only projection to display columns loses time resolution.
#ifndef FREEHDS_MATH_DSP_H
#define FREEHDS_MATH_DSP_H
#include <stdbool.h>
#include <stdint.h>

// Keep the six original menu and ACQ:CONT indices stable.
#define MX_OPERATIONS(X) \
    X(OFF, "OFF") X(FFT, "FFT") X(ADD, "CH1 + CH2") X(SUB, "CH1 - CH2") X(AVG, "Average") X(ENV, "Envelope") \
    X(RSUB, "CH2 - CH1") X(MUL, "A x B") X(DIV, "A / B") X(MIN, "Min(A,B)") X(MAX, "Max(A,B)") \
    X(MEAN, "(A+B)/2") X(INV, "-A") X(ABS, "Abs") X(SQUARE, "Square") X(ROOT, "Sqrt") X(GAIN, "kA + b") \
    X(LOG, "dB re V") X(DIFF, "d/dt") X(SDIFF, "Smooth d/dt") X(INT, "Integral") X(ACINT, "AC integral") \
    X(RMS, "RMS") X(BOX, "Moving avg") X(PP, "Vpp trend") X(EMA, "Exponential") X(MEDIAN, "Median") \
    X(SG, "Savitzky") X(LP, "LPF") X(HP, "HPF") X(BP, "BPF") X(NOTCH, "Notch") X(N50, "Notch 50Hz") \
    X(N60, "Notch 60Hz") X(POWER, "Power") X(MATCH, "A-(kB+b)") X(REF, "REF") X(COMPARE, "A - REF") X(PASS, "Input") \
    X(REFDIV, "A / REF") X(IMPEDANCE, "V / I")
#define MX_ENUM(k, s) MX_##k,
enum mx_op { MX_OPERATIONS(MX_ENUM) MX_COUNT };
#undef MX_ENUM

enum { MX_COLS = 300, MX_TAPS = 31, MX_LANES = 2, MX_SKEW = 32 };
enum mx_flag { MX_CLIP = 1, MX_DOMAIN = 2, MX_NYQUIST = 4, MX_EMPTY = 8, MX_GAP = 16 };
enum mx_unit { MX_V, MX_V2, MX_RATIO, MX_ROOT_V, MX_DB, MX_VPS, MX_VS, MX_W, MX_WPS, MX_WS, MX_V2PS, MX_V2S, MX_HZ, MX_SEC, MX_OHM };
enum mx_event { MX_RISE, MX_FALL, MX_ABOVE, MX_BELOW };
struct mx_formula { uint8_t op, post, source, _reserved; };
struct mx_params {
    float gain, bias, reference, cutoff, q, ohms, skew, threshold;
    uint8_t taps, event, ref, current_probe;
};
struct mx_span { float lo, hi; };
struct mx_stats {
    float min, max, mean, rms, hz;
    uint32_t n, invalid, events;
    int16_t first, last;
    uint8_t flags, unit;
};
struct mx_power { float vrms, irms, watts, va, pf, energy, phase, delay, cycle_energy; };
struct mx_edges {
    float low, high, prev, first, last, candidate, shortest, longest;
    unsigned n;
    bool armed, pending, have;
};
struct mx_filter {
    float history[MX_TAPS], sum, compensation, last, state, z, a, b, c;
    uint8_t head, filled;
};
struct mx_lane {
    struct mx_span span[MX_COLS];
    struct mx_stats stats;
    struct mx_edges edge;
    struct mx_filter filter[2];
    struct mx_span column;
    int col;
    float total, squares, prev, sum_err, sq_err;
    bool have, blocked;
    uint8_t hits[(MX_COLS + 7) / 8];
};
struct mx_engine {
    struct mx_lane lane[MX_LANES];
    struct mx_power power;
    struct mx_edges volts, current;
    float rate, dc[2], v2, i2, vi, v_err, i_err, p_err;
    unsigned power_n, history, index;
    struct mx_params p;
    struct mx_formula formula[MX_LANES];
    bool use_power;
};

bool mx_binary(unsigned op);
bool mx_post(unsigned op);
bool mx_formula_valid(struct mx_formula f);
bool mx_params_valid(const struct mx_params *p);
struct mx_params mx_defaults(void);
const char *mx_unit_name(unsigned unit);
float mx_step(int index);              // 1, 2, 5 per decade, 0 = 1
int mx_ceil(float v);
void mx_begin(struct mx_engine *e, const struct mx_formula f[MX_LANES], const struct mx_params *p,
              float rate, unsigned previous, const float dc[2]);
void mx_feed(struct mx_engine *e, int col, float ch1, float ch2, float ref, unsigned clipped);
void mx_feed_pair(struct mx_engine *e, int col, float ch1, float ch2, float aligned, float ref, unsigned clipped);
void mx_end(struct mx_engine *e);
// A lossless replay uses a fresh filter bank without changing the display or running statistics.
struct mx_replay { struct mx_filter state[2][2]; };
void mx_replay_begin(struct mx_replay *s, const struct mx_engine *e);
float mx_replay_value(struct mx_replay *s, const struct mx_engine *e, int lane,
                      float ch1, float ch2, float aligned, float ref);
// Offset in samples of b relative to a. Positive means b arrives later.
struct mx_alignment { float samples, correlation, gain, bias, edge; };
bool mx_align(const int8_t *a, const int8_t *b, unsigned n, struct mx_alignment *r);
#endif
