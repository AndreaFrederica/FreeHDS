#ifndef SCOPE_WORKSPACE_H
#define SCOPE_WORKSPACE_H
#include "analysis.h"
#include "deepread.h"
#include "math_channel.h"
#include "math_fft.h"
#include "scope.h"
#include "wav_calc.h"

// Decoders use thresholded bits only during a capture. Their retained rows
// live separately, so a host can still read them while a plot is open.
struct waveform {
    struct span trace[SCOPE_SCREEN_POINTS / 2];
    union {
        struct span learned[SCOPE_SCREEN_POINTS / 2];
        struct { int16_t low, high; } mean[SCOPE_SCREEN_POINTS / 2];
    };
    int low, high, shortest, longest;
    struct pulse_event { uint16_t start, width, kind; } events[ANALYSIS_N / 2];
    unsigned counts[4];
};
enum { SWEEP_CAP = 513 };
union scope_workspace {
    uint8_t bits[65536 / 8];
    struct {
        float power[ANALYSIS_BINS], average[ANALYSIS_BINS];
        struct span trace[ANALYSIS_COLS];
        uint8_t tops[ANALYSIS_COLS];
    } fft;
    struct { int8_t x[ANALYSIS_N], y[ANALYSIS_N]; } xy;
    struct waveform wave;
    struct math_record math;
    struct mf_workspace spectrum;
    struct {
        struct wav_meas channel[2];
        bool on[2];
        float edge[2], delay, phase;
        struct metric_history { float min, max, mean, last, previous; unsigned n; } history[2][5];
    } record;
    struct {
        struct analysis_transfer sweep[SWEEP_CAP];
        float hz[SWEEP_CAP];
        int16_t ticks[SWEEP_CAP];
        // A zoom writes only slots 0..50. Save just the overwritten global prefix.
        struct analysis_transfer prefix[51];
        float prefix_hz[51];
        int16_t prefix_ticks[51];
    } bode;
};
_Static_assert(sizeof(union scope_workspace) == 8192, "scope workspace exceeds decoder budget");
extern union scope_workspace scope_work;
extern bool scope_work_in_analysis;
#endif
