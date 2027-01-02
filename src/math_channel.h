#ifndef FREEHDS_MATH_CHANNEL_H
#define FREEHDS_MATH_CHANNEL_H
#include "math_dsp.h"
#include "deepread.h"

enum { M_AUTO = 100, M_FOLLOW = 101, M_OVERLAY = 0, M_SOLO, M_ONLY1, M_ONLY2 };
enum { M_PAGE_TRACE, M_PAGE_STATS, M_PAGE_CURSORS, M_PAGE_SEARCH, M_PAGE_POWER, M_PAGE_ALIGN };
enum { M_FFT_DBFS, M_FFT_DBV, M_FFT_RMS, M_FFT_PEAK };
enum { M_FFT_LIVE, M_FFT_AVG4, M_FFT_AVG16, M_FFT_HOLD, M_FFT_MIN };
// Separate from math_setup so its V1 on-flash layout never changes.
enum { M_LABEL_AUTO, M_LABEL_ALL, M_LABEL_OFF };
enum { M_PIN_SLOTS = 4, M_PIN_TIME_MAX = 26, M_PIN_FFT_MAX = 26 };
struct math_pins {
    uint8_t item[2][M_PIN_SLOTS];  // time, spectrum. Zero means an empty slot.
    uint8_t labels;
};
extern struct math_pins math_pins;
struct math_setup {
    struct mx_params params;
    struct mx_formula expr[2];
    int8_t position[2], div[2];
    uint8_t enabled, hide, legacy, window;
    uint8_t fft_len, fft_unit, fft_run, fft_zoom;
    uint16_t fft_center;
    int16_t fft_shift;
    uint8_t fft_source, fft_scale, fft_layout, fft_track;
};
struct math_record {
    struct mx_engine dsp;
    struct span channels[2][MX_COLS];
    int8_t reference[2 * MX_COLS];
    struct mx_alignment align;
    float div[2], seconds, origin, rate;
    unsigned first, length, stride, stops, timebase;
    int32_t hoff;
    int64_t start16;
    float ref_scale, trigger;
    int ref_pos;
    int16_t rec_pos[2];
    uint16_t probe[2];
    uint8_t rec_range[2];
    uint8_t segment;
    bool aligned, show[2];
    float draw_cost[2];
    unsigned physical_cost;
    int16_t ground;
};

extern struct math_setup math_cfg;
void math_defaults(void);
bool math_valid(const struct math_setup *s);
void math_change_op(int lane, unsigned op);
bool math_uses_ref(void);
const char *math_capture(unsigned previous);
void math_autoscale(int lane);
float math_division(int lane);
bool math_auto_align(bool match);
float math_value(int lane, int column);
unsigned math_export(void);
bool math_raw_available(void);
// Hold a complete, stopped voltage envelope. NULL means success.
const char *math_save_reference(unsigned slot, unsigned lane);
bool math_raw_chunk(int8_t *scratch, unsigned offset, unsigned count, uint8_t *out);
#endif
