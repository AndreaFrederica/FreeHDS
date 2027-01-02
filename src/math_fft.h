// Real FFT on the record scratch. The extra 128 bytes and all retained
// analysis live inside the 8 KiB decoder workspace.
#ifndef FREEHDS_MATH_FFT_H
#define FREEHDS_MATH_FFT_H
#include "math_channel.h"

enum { MF_MAX = 4096, MF_COLS = 300, MF_ROWS = 16, MF_WIDTH = 80, MF_HARMONICS = 10 };
enum { MF_OVERLAY, MF_SPLIT, MF_FULL };
enum { MF_HANN, MF_RECT, MF_BLACKMAN, MF_FLATTOP, MF_HAMMING };
enum { MF_PEAK, MF_CURSORS, MF_LIST, MF_HARMONIC, MF_DISTORTION, MF_WATERFALL, MF_PAGES };
enum { MF_FLOOR = -160 * 128 };
struct mf_result {
    float peak_bin, peak_db, snr, sinad, enob, thd, thdn;
    float harmonic[MF_HARMONICS];       // dBc, NaN beyond Nyquist
    uint16_t peaks[5];
    bool clipped;
};
struct mf_workspace {
    union {
        int16_t db[MF_MAX / 2];         // 1/128 dBFS, a 100-count peak sine is 0 dBFS
        // Only a live transform replaces all bins. In that mode an FPGA
        // with RD_SPAN can return four-sample extrema alongside the raw input.
        struct span groups[DEEP_LEN / 4];
    };
    int16_t reference[MF_COLS];
    struct span waveform[MF_COLS];
    uint8_t history[MF_ROWS][MF_WIDTH / 2];
    int8_t tail[2 * MF_MAX - DEEP_BUF_LEN];
    struct mf_result result;
    float rate, vdiv, origin, ratio;
    uint32_t first, len;
    int16_t start_x, end_x;
    uint16_t n, average, marker[2], ref_first, ref_end;
    uint8_t rows, head;
    bool compare;
};
// buf[0..n) is raw input A. For ratio != 0, buf[n..2n) is B with the
// last 128 bytes in tail if n == 4096. Both planes become scratch.
void mf_transform(struct mf_workspace *w, int8_t *buf, int n, float ratio, unsigned window,
                  unsigned mode, bool reset);
float mf_amplitude(const struct mf_workspace *w, float dbfs, unsigned units);
float mf_power(int db);
int mf_peak(const struct mf_workspace *w, int first, int end);
void mf_range(const struct mf_workspace *w, int zoom, int center, int *first, int *end);
int mf_column(const struct mf_workspace *w, int first, int end, int x, int width);
// Interpolate between actual bin locations only when horizontally magnified.
int16_t mf_project(const struct mf_workspace *w, int first, int end, int x);
int mf_x(int bin, int first, int end);
void mf_reference(struct mf_workspace *w, int first, int end);
void mf_waterfall(struct mf_workspace *w, int first, int end);
const char *mf_read(void);
void mf_process(bool reset);
unsigned mf_export(bool packed);
#endif
