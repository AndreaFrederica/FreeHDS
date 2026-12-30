#ifndef SCOPE_WORKSPACE_H
#define SCOPE_WORKSPACE_H
#include "analysis.h"
#include "wav_calc.h"

// Decoders use thresholded bits only during a capture. Their retained rows
// live separately, so a host can still read them while a plot is open.
struct span { int8_t low, high; };
struct waveform {
    struct span trace[ANALYSIS_COLS];
    union {
        struct span learned[ANALYSIS_COLS];
        struct { int16_t low, high; } mean[ANALYSIS_COLS];
    };
    int low, high, shortest, longest;
};
enum { SWEEP_CAP = 513 };
union scope_workspace {
    uint8_t bits[65536 / 8];
    struct {
        float power[ANALYSIS_BINS], average[ANALYSIS_BINS];
    } fft;
    struct { int8_t x[ANALYSIS_N], y[ANALYSIS_N]; } xy;
    struct waveform wave;
    struct {
        struct wav_meas channel[2];
        bool on[2];
        float edge[2], delay, phase;
    } record;
    struct {
        struct analysis_transfer sweep[SWEEP_CAP];
        float hz[SWEEP_CAP];
        int16_t ticks[SWEEP_CAP];
    } bode;
};
_Static_assert(sizeof(union scope_workspace) == 8192, "scope workspace exceeds decoder budget");
extern union scope_workspace scope_work;
extern bool scope_work_in_analysis;
#endif
