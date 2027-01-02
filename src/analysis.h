// Offline analysis of one coherent pair around the trigger. Only the displayed
// result survives a capture. The shared record buffer is free between updates.
#ifndef FREEHDS_ANALYSIS_H
#define FREEHDS_ANALYSIS_H
#include <stdbool.h>
#include <stdint.h>
#include "ui/full_ui.h"

enum analysis_mode {
    ANALYSIS_FFT, ANALYSIS_GAIN, ANALYSIS_ADD, ANALYSIS_SUB, ANALYSIS_XY,
    ANALYSIS_AVG, ANALYSIS_ENV, ANALYSIS_MASK, ANALYSIS_PULSE, ANALYSIS_BODE,
#ifdef FREEHDS_HAS_RECORD
    ANALYSIS_RECORD,
#endif
    ANALYSIS_COUNT
};
enum { ANALYSIS_N = 1024, ANALYSIS_COLS = 256, ANALYSIS_BINS = ANALYSIS_N / 2 };
struct analysis_tone {
    float bin, db, thd, thdn, sinad, enob;
    int peaks[5];
};
struct analysis_transfer { float gain_db, phase_deg; };
bool analysis_power_pair(const int8_t *a, const int8_t *b, float ratio, unsigned window, float *scratch,
                         float *powers, unsigned previous);
bool analysis_power(const int8_t *samples, unsigned window, float *scratch, float *powers, unsigned previous);
void analysis_peaks(const float *powers, unsigned window, bool clipped, struct analysis_tone *tone);
bool analysis_gain(const int8_t *a, const int8_t *b, float ratio, float bin, struct analysis_transfer *result);
void analysis_open(enum analysis_mode mode, int channel);
void analysis_close(void);
#ifdef FREEHDS_NO_ANALYSIS
static inline bool analysis_active(void) { return false; }
#else
bool analysis_active(void);
#endif
uint32_t analysis_saved_uv(int ch, uint32_t uv);
void analysis_saved_window(uint16_t *tb, int32_t *offset);
void analysis_key(int key);
bool analysis_update(uint32_t now);
void analysis_draw(void);
int analysis_math_get(unsigned id);
void analysis_math_set(unsigned id, int value);
void analysis_math_open(void);
void analysis_math_restart(void);
bool analysis_math_ready(void);
bool analysis_math_visible(void);
const char *analysis_math_error(void);
bool analysis_math_poll(uint32_t now, bool suspend);
void analysis_math_draw(int bottom, bool cursors, bool pixel_frame);
unsigned analysis_export(void);
unsigned analysis_math_export(void);
// Bode state for desktop clients. points is the number of completed frequency points.
const char *analysis_bode_status(unsigned *points, unsigned *total);
#endif
