#include "math_fft_ui.h"
#include "math_panel.h"
#include "math_pins.h"
#include "analysis.h"
#include "scope_workspace.h"
#include "scope_keys.h"
#include "keys.h"
#include "genwave.h"
#include <stddef.h>
#include "hot.h"
#include "ui/fonts.h"
#include "ui/menu_scope.h"
#include "ui/language.h"

#define W scope_work.spectrum
#define R W.result
#define CFG math_cfg
#define OK(v) __builtin_isfinite(v)
#define NUM(a) ((int)(sizeof(a) / sizeof((a)[0])))
enum option { LENGTH, WINDOW, SOURCE, UNIT, MODE, LAYOUT, SHIFT, SCALE, TRACK, REFERENCE, CLEAR, LABELS, PINS, OPTIONS };
static const char *const options[] = {
    "FFT points", "Window", "Source", "Unit", "Average / hold", "Layout", "Time offset",
    "Y range", "Track peak", "Reference", "History", "Peak labels", "Pin readings"
};
static const char *const labels[] = {"Auto", "All", "Off"};
static const char *const inputs[] = {"CH1", "CH2", "CH1-CH2"};
static const char *const units[] = {"dBFS", "dBV", "Vrms", "Vpk"};
static const char *const modes[] = {"Live", "Avg 4", "Avg 16", "Max hold", "Min hold"};
static const char *const layouts[] = {"Overlay", "Split", "Full"};
static const char *const pages[] = {"Peak", "Markers", "Peaks", "Harmonic", "THD+N", "Waterfall"};
static const char *const lengths[] = {"512", "1024", "2048", "4096"};
static const int range_db[] = {100, 80, 60, 40, 20};
static struct {
    bool setup, span, fine;
    uint8_t page, option, marker, select;
} controls;

static int clamp(int x, int a, int b) { return x < a ? a : x > b ? b : x; }
static int cycle(int n, int d, int count) { return (n + count + d) % count; }
static float hz(float bin) { return bin * (W.rate / W.n); }
static float level(int bin) { return W.db[bin] / 128.0f; }
static int center_bin(int a, int b) { return (a + b) / 2; }
static void range(int *a, int *b) { mf_range(&W, CFG.fft_zoom, CFG.fft_center, a, b); }

// Use the same fitted fundamental as the main readout. P2..P5 are local
// maxima measured at a bin, not harmonics of the strongest tone.
bool mf_tone(int index, float *freq, float *amp) {
    if ((unsigned)index >= NUM(R.peaks)) return false;
    int bin = R.peaks[index];
    if (!bin || bin >= W.n / 2 || W.db[bin] <= MF_FLOOR) return false;
    *freq = hz(index ? (float)bin : R.peak_bin);
    *amp = mf_amplitude(&W, index ? level(bin) : R.peak_db, CFG.fft_unit);
    return true;
}

int mf_ui_pin_id(void) {
    if (controls.setup) return 0;
    if (controls.page == MF_LIST) return MF_FIRST + 2 * controls.select;
    if (controls.page == MF_DISTORTION) return MF_THD;
    if (controls.page == MF_HARMONIC) return controls.select ? MF_H2 + controls.select - 1 : MF_FIRST;
    return 0;
}

static void reveal_selection(void) {
    if (controls.page != MF_LIST && controls.page != MF_HARMONIC) return;
    if (CFG.expr[0].op != MX_FFT || !analysis_math_ready()) return;
    int bin = controls.page == MF_LIST ? R.peaks[controls.select] : (int)(R.peak_bin * (controls.select + 1) + 0.5f);
    int a, b;
    range(&a, &b);
    if (bin > 0 && bin < W.n / 2 && (bin < a || bin >= b)) {
        CFG.fft_center = (uint16_t)bin;
        mf_ui_range_changed();
    }
}

void mf_ui_page(unsigned page) {
    if (page >= MF_PAGES) return;
    controls.page = (uint8_t)page;
    controls.select = controls.marker = 0;
    controls.setup = false;
    reveal_selection();
}

void mf_ui_reset(void) {
    mf_ui_page(MF_PEAK);
    controls.span = controls.fine = false;
    controls.option = LENGTH;
}

void mf_ui_setup(void) { controls.setup = true; controls.fine = false; }
bool mf_ui_editing(void) { return controls.setup; }
int mf_ui_selection(void) { return controls.setup ? 2 : controls.page ? 3 : 1; }

void mf_ui_keys(ui_key_t k[4]) {
    if (controls.setup) {
        k[0] = (ui_key_t){"Item", "Previous", UI_VIOLET, true};
        k[1] = (ui_key_t){"Item", "Next", UI_VIOLET, true};
        k[2] = (ui_key_t){"Step", controls.fine ? "Fine" : "Coarse", UI_TEXT, true};
        k[3] = (ui_key_t){"FFT", controls.option == PINS ? "Pin readings" : "Done", UI_GREEN, true};
        return;
    }
    k[0] = (ui_key_t){"Axis", controls.span ? "Span" : "Center", UI_VIOLET, true};
    k[1] = (ui_key_t){"Setup", lengths[CFG.fft_len], UI_VIOLET, true};
    k[2] = (ui_key_t){"View", pages[controls.page], UI_VIOLET, true};
    k[3] = (ui_key_t){"M Func", "Change", UI_TEXT, true};
}

void mf_ui_range_changed(void) {
    if (!analysis_math_ready() || CFG.expr[0].op != MX_FFT) return;
    int a, b;
    range(&a, &b);
    W.rows = W.head = 0;
    mf_waterfall(&W, a, b);
    if (CFG.fft_track && R.peaks[0]) W.marker[0] = (uint16_t)mf_peak(&W, a, b);
    for (int i = 0; i < 2; ++i)
        W.marker[i] = (uint16_t)clamp(W.marker[i], a, b - 1);
}

static void input(int d) {
    CFG.fft_source = (uint8_t)cycle(CFG.fft_source, d, 3);
    CFG.expr[0].source = CFG.fft_source == 1;
    analysis_math_restart();
}

static void change(int d, int step) {
    switch (controls.option) {
    case SOURCE: input(d); return;
    case LENGTH:
        CFG.fft_len = (uint8_t)cycle(CFG.fft_len, d, 4);
        CFG.fft_zoom = 0; CFG.fft_center = 0;
        break;
    case WINDOW: CFG.window = (uint8_t)cycle(CFG.window, d, 5); break;
    case UNIT: CFG.fft_unit = (uint8_t)cycle(CFG.fft_unit, d, 4); return;
    case MODE: CFG.fft_run = (uint8_t)cycle(CFG.fft_run, d, 5); break;
    case LAYOUT: CFG.fft_layout = (uint8_t)cycle(CFG.fft_layout, d, 3); return;
    case SHIFT: {
        int n = 512 << CFG.fft_len;
        int offset = CFG.fft_shift;
        if (analysis_math_ready()) offset = (int)(W.origin * W.rate) + n / 2;
        CFG.fft_shift = (int16_t)clamp(offset + d * step * (controls.fine ? 1 : n / 16), -32768, 32767);
        if (CFG.fft_layout == MF_OVERLAY) CFG.fft_layout = MF_SPLIT;
        break;
    }
    case SCALE: CFG.fft_scale = (uint8_t)cycle(CFG.fft_scale, d, NUM(range_db)); return;
    case TRACK: CFG.fft_track ^= 1; mf_ui_range_changed(); return;
    case LABELS: math_pins.labels = (uint8_t)cycle(math_pins.labels, d, NUM(labels)); return;
    case PINS:
        controls.setup = false;
        math_panel_pins(MF_FIRST);
        return;
    case REFERENCE:
        if (analysis_math_ready()) {
            int a, b;
            range(&a, &b);
            if (d > 0) mf_reference(&W, a, b);
            else W.compare = false;
        }
        return;
    case CLEAR: break;
    }
    analysis_math_restart();
}

void mf_ui_auto(void) {
    CFG.fft_track = 1;
    CFG.fft_scale = 0;
    CFG.position[0] = 0;
    if (analysis_math_ready()) {
        CFG.fft_center = R.peaks[0];
        CFG.fft_zoom = 0;
        while (CFG.fft_zoom < 7 && R.peaks[0] && (W.n >> (CFG.fft_zoom + 1)) > 6 * R.peaks[0] &&
               (W.n >> (CFG.fft_zoom + 1)) > 64) ++CFG.fft_zoom;
    }
    mf_ui_page(MF_PEAK);
    mf_ui_range_changed();
}

SLOW bool mf_ui_key(int key, unsigned repeat, bool full) {
    int d = key == KEY_LEFT || key == KEY_UP ? -1 : 1;
    int step = (int)sk_step(repeat);
    bool side = key == KEY_LEFT || key == KEY_RIGHT;
    bool vert = key == KEY_UP || key == KEY_DOWN;
    if (controls.setup) {
        if (side) change(d, step);
        else if (vert || key == KEY_F1 || key == KEY_F2) {
            controls.option = (uint8_t)cycle(controls.option, vert ? d : key == KEY_F1 ? -1 : 1, OPTIONS);
        } else if (key == KEY_F4 && controls.option == PINS) change(1, 1);
        else if (key == KEY_F3) controls.fine = !controls.fine;
        else if (key == KEY_BACK || key == KEY_F4) controls.setup = false;
        else if (key != KEY_PLAY) return false;
        if (key != KEY_PLAY) return true;
    }
    switch (key) {
    case KEY_PLAY: {
        if (!full) return false;
        struct scope_info si;
        scope_info(&si);
        scope_run(!si.running);
        return true;
    }
    case KEY_BACK:
        if (controls.page) mf_ui_page(MF_PEAK);
        else { CFG.fft_layout = MF_OVERLAY; math_panel_leave(); }
        return true;
    case KEY_F1: case KEY_HOR:
        if (controls.page == MF_CURSORS || controls.page == MF_LIST || controls.page == MF_HARMONIC)
            mf_ui_page(MF_PEAK);
        controls.span = !controls.span;
        return true;
    case KEY_F2: mf_ui_setup(); return true;
    case KEY_F3: case KEY_MEASURE: mf_ui_page((controls.page + 1) % MF_PAGES); return true;
    case KEY_CH12: input(1); return true;
    case KEY_AUTO: mf_ui_auto(); return true;
    }
    if (!side && !vert) return false;
    if (!analysis_math_ready()) return true;
    int a, b;
    range(&a, &b);
    if (controls.page == MF_CURSORS) {
        if (vert) controls.marker ^= 1;
        else {
            uint16_t *m = &W.marker[controls.marker];
            *m = (uint16_t)clamp(*m + d * step, a, b - 1);
            if (!controls.marker) CFG.fft_track = 0;
        }
    } else if (controls.page == MF_LIST || controls.page == MF_HARMONIC) {
        int count = controls.page == MF_LIST ? 5 : MF_HARMONICS;
        if (controls.page == MF_LIST) while (count > 1 && !R.peaks[count - 1]) --count;
        controls.select = (uint8_t)cycle(controls.select, d, count);
        reveal_selection();
    } else if ((side && controls.span) || (vert && !controls.span)) {
        if (repeat % 3) return true;
        CFG.fft_zoom = (uint8_t)clamp(CFG.fft_zoom + (side ? d : -d), 0, 7);
        if (!CFG.fft_center) CFG.fft_center = CFG.fft_track ? R.peaks[0] : (uint16_t)center_bin(a, b);
        mf_ui_range_changed();
    } else {
        if (!CFG.fft_zoom) { CFG.fft_zoom = 1; range(&a, &b); }
        int delta = (b - a) / 32;
        CFG.fft_center = (uint16_t)clamp(center_bin(a, b) + d * step * (delta ? delta : 1), 1, W.n / 2);
        mf_ui_range_changed();
    }
    return true;
}

static int text(int x, int y, const char *s, int colour) {
    return math_overlay_text(x, y, s, colour) + 5;
}

static const char *format(char *s, float v, const char *unit) {
    return math_readout(s, v, unit);
}

static void cell(int x, int y, const char *title, float v, const char *unit) {
    char s[32];
    ui_scope_readout(x, y - 1, ui_math_readout_label(title), format(s, v, unit), UI_VIOLET);
}

static const char *setting(char *s, bool ready) {
    switch (controls.option) {
    case LENGTH: return lengths[CFG.fft_len];
    case WINDOW: return ui_math_windows[CFG.window];
    case SOURCE: return inputs[CFG.fft_source];
    case UNIT: return units[CFG.fft_unit];
    case MODE: return modes[CFG.fft_run];
    case LAYOUT: return layouts[CFG.fft_layout];
    case SHIFT: return ready ? format(s, W.origin, "s") : ui_fmt_fixed(s, CFG.fft_shift, 0);
    case SCALE: return CFG.fft_unit < M_FFT_RMS ? format(s, (float)range_db[CFG.fft_scale], "dB") :
                       format(s, (float)(1U << CFG.fft_scale), "x");
    case TRACK: return CFG.fft_track ? "On" : "Off";
    case LABELS: return labels[math_pins.labels];
    case PINS: return "F4";
    case REFERENCE: return ready && W.compare ? "Saved" : "Off";
    case CLEAR: return "Clear";
    default: return "";
    }
}

static void window_edges(void) {
    gfx_vline(12 + W.start_x, 35, 42, UI_VIOLET);
    gfx_vline(12 + W.end_x, 35, 42, UI_VIOLET);
}

static void draw_overview(bool pixel_frame) {
    if (!gfx_rows_visible(34, 46)) return;
    gfx_fill(10, 34, 302, 46, UI_BLACK);
    gfx_fill(12 + W.start_x, 35, W.end_x - W.start_x + 1, 42, UI_PANEL);
    gfx_hline(12, 56, 300, UI_FRAME);
    // The window edges are guides. Keep the overview trace on top.
    if (pixel_frame) window_edges();
    int end = 0, start = 0;
    int ink = CFG.fft_source == 2 ? UI_VIOLET : CFG.fft_source == 1 ? UI_CH2 : UI_CH1;
    // In the busiest split views each overview pixel pair shares its
    // extrema. The selected FFT still reads the original samples.
    int pitch = !pixel_frame && (controls.page == MF_WATERFALL || W.compare || math_pin_height(true)) ? 2 : 1;
    for (int i = 0; i < MF_COLS; i += pitch) {
        struct span s = W.waveform[i];
        if (pitch == 2) {
            struct span next = W.waveform[i + 1];
            if (next.low < s.low) s.low = next.low;
            if (next.high > s.high) s.high = next.high;
        }
        int a = 56 - s.high / 6, b = 56 - s.low / 6;
        int lo = a, hi = b;
        if (i && a > end) lo = end;
        if (i && b < start) hi = start;
        if (pixel_frame || hi - lo < 3) gfx_fill(12 + i, lo, pitch, hi - lo + 1, ink);
        else { gfx_hline(12 + i, a, pitch, ink); gfx_hline(12 + i, b, pitch, ink); }
        start = a; end = b;
    }
    if (!pixel_frame) window_edges();
}

static void waterfall(int y, bool pixel_frame) {
    if (!gfx_rows_visible(y, MF_ROWS)) return;
    static const uint8_t palette[] = {UI_BLACK, UI_BG, UI_BG, UI_PANEL, UI_PANEL, UI_SELECT, UI_SELECT, UI_CH2,
                                      UI_CH2, UI_GREEN, UI_GREEN, UI_ACCENT, UI_ACCENT, UI_RED, UI_PINK, UI_WHITE};
    gfx_fill(10, y, 302, MF_ROWS, UI_BLACK);
    for (int row = 0; row < W.rows; ++row) {
        if (!gfx_rows_visible(y + row, 1)) continue;
        const uint8_t *data = W.history[(W.head + MF_ROWS - 1 - row) % MF_ROWS];
        int pitch = !pixel_frame && W.compare && CFG.fft_layout == MF_SPLIT ? 2 : 1;
        for (int x = 0; x < MF_WIDTH; x += pitch) {
            int v = (data[x / 2] >> ((x & 1) * 4)) & 15;
            if (pitch == 2 && (data[x / 2] >> 4) > v) v = data[x / 2] >> 4;
            int a = x * 300 / MF_WIDTH, b = (x + pitch) * 300 / MF_WIDTH;
            gfx_hline(12 + a, y + row, b - a, palette[v]);
        }
    }
}

static int trace_y(float db, int top, int bottom) {
    float v = CFG.fft_unit < M_FFT_RMS ? 1 + db / range_db[CFG.fft_scale] :
              genwave_exp(0.11512925465f * db) * (1U << CFG.fft_scale);
    float pos = bottom - (bottom - top) * v - CFG.position[0];
    return pos <= top ? top : pos >= bottom ? bottom : (int)(pos + 0.5f);
}

static void graph(int a, int b, int top, int bottom, bool overlay, bool compact, bool pixel_frame) {
    if (!gfx_rows_visible(top, bottom - top + 1)) return;
    bool ref = W.compare && W.ref_first == a && W.ref_end == b;
    int limit = controls.page == MF_WATERFALL || compact ? 2 : ref ? 3 : 5;
    int previous = 0;
    int peak_x = R.peaks[0] && R.peaks[0] >= a && R.peaks[0] < b ? mf_x(R.peaks[0], a, b) : -1000;
    // At high zoom each bin spans several columns. Reserve enough vertical
    // runs to join the two slopes of the main lobe even on a noisy floor.
    int radius = b - a < MF_COLS ? (2 * MF_COLS + b - a - 1) / (b - a) : 0;
    int extra = 2 * (bottom - top);
    if (!overlay) {
        for (int i = 1; i < 5; ++i)
            gfx_hdots(12, top + (bottom - top) * i / 5, 300, !pixel_frame && (ref || controls.page == MF_WATERFALL) ? 25 : 12, UI_FRAME);
        for (int i = 1; i < 6; ++i) gfx_vline(12 + i * 50, bottom - 2, 3, UI_MUTED);
    }
    // Draw a complete reference behind the live curve on FreeHDS. Paint
    // it first so even intersecting slopes leave the current trace visible.
    if (pixel_frame && ref) {
        int last = 0;
        for (int i = 0; i < MF_COLS; i++) {
            int y = trace_y(W.reference[i] / 128.0f, top, bottom);
            if (!i) last = y;
            gfx_vline(12 + i, last < y ? last : y, __builtin_abs(last - y) + 1, UI_MUTED);
            last = y;
        }
    }
    for (int i = 0; i < MF_COLS; ++i) {
        int x = 12 + i;
        int y = trace_y(mf_project(&W, a, b, i) / 128.0f, top, bottom);
        bool peak = i == peak_x;
        if (!pixel_frame && ref && ((!compact && controls.page != MF_WATERFALL) ||
                    W.reference[i] > W.reference[i ^ 1] || (!(i & 1) && W.reference[i] == W.reference[i + 1])))
            gfx_pixel(x, trace_y(W.reference[i] / 128.0f, top, bottom), UI_MUTED);
        int lo = previous < y ? previous : y, hi = previous > y ? previous : y;
        // Connect short changes and the strongest peak. Isolated columns
        // stay visible on a noisy floor without exceeding the LCD run limit.
        bool slope = radius && __builtin_abs(i - peak_x) <= radius && hi - lo <= extra;
        if (i && (pixel_frame || hi - lo < limit || slope || (peak && lo < top + 12))) {
            if (hi - lo >= limit) extra -= hi - lo;
            gfx_vline(x, lo, hi - lo + 1, UI_VIOLET);
        } else gfx_pixel(x, y, UI_VIOLET);
        if (!pixel_frame && peak && b - a >= MF_COLS)
            gfx_vline(x, y, bottom - y + 1, UI_VIOLET);
        previous = y;
    }
}

static void scale_labels(int top, int bottom, int base, bool pixel_frame) {
    if (pixel_frame ? !gfx_rows_visible(base, UI_STRIP_H) : !gfx_rows_visible(top, bottom - top + 1)) return;
    char s[32];
    float max = mf_amplitude(&W, 0, CFG.fft_unit);
    if (CFG.fft_unit >= M_FFT_RMS) max /= 1U << CFG.fft_scale;
    float min = CFG.fft_unit < M_FFT_RMS ? max - range_db[CFG.fft_scale] : 0;
    for (int i = 0; i < 2; ++i) {
        const char *label = format(s, i ? min : max, "");
        int width = gfx_text_width(label, &font_small) + 3;
        if (pixel_frame) {
            // Use the two gaps between frequency ticks. The previous black
            // boxes in the right corners could erase a long, quiet tail.
            int x = (i ? 102 : 218) - (width + 6) / 2;
            x = gfx_text(x, base + 1, i ? UI_ARROW_DOWN : UI_ARROW_UP, &font_small, UI_MUTED);
            gfx_text(x + 1, base + 1, label, &font_small, UI_MUTED);
        } else {
            int y = i ? bottom - 12 : top + 1;
            gfx_fill(309 - width, y, width, 12, UI_BLACK);
            gfx_text_box(309 - width, y, width, 12, label, &font_small, UI_MUTED, GFX_RIGHT);
        }
    }
}

static void marker(int bin, int a, int b, int top, int bottom, const char *name, int ink, bool line, bool separate) {
    if (bin < a || bin >= b) return;
    int x = 12 + mf_x(bin, a, b);
    int y = trace_y(level(bin), top, bottom);
    if (separate) {
        // The caller has reserved a tag row above the graph. Draw pointers
        // before the spectrum so crossings cannot remove a sample column.
        gfx_vline(x, top - 1, (line ? bottom : y) - top + 2, name ? ink : UI_MUTED);
        if (!name) return;
        top -= UI_STRIP_H;
    } else if (line) gfx_vline(x, top + 14, bottom - top - 13, ink);
    else {
        gfx_vline(x, y, 1, ink);
        if (y > top + 16) top = y - 16;
    }
    if (name) {
        int width = name[1] ? 20 : 13;
        int left = x - width / 2;
        if (line && W.marker[0] >= a && W.marker[0] < b && W.marker[1] >= a && W.marker[1] < b) {
            int xa = 12 + mf_x(W.marker[0], a, b), xb = 12 + mf_x(W.marker[1], a, b);
            if (__builtin_abs(xa - xb) < 21) {
                int origin = clamp((xa + xb) / 2 - 14, 11, 280);
                left = origin + 15 * ((name[0] == 'B') ^ (xa > xb));
            }
        }
        ui_tag(clamp(left, 11, 310 - width), top, width, name, &font_small, ink, UI_BLACK);
    } else gfx_vline(x, y - 3, 3, UI_MUTED);
}

static void axis(int a, int b, int y, bool cursors) {
    if (!gfx_rows_visible(y, 15)) return;
    char s[32];
    text(12, y + 1, format(s, hz((float)a), "Hz"), UI_MUTED);
    if (!cursors) {
        const char *mid = format(s, hz((a + b) * 0.5f), "Hz");
        text(160 - gfx_text_width(mid, &font_small) / 2, y + 1, mid, UI_VIOLET);
    }
    const char *end = format(s, hz((float)b), "Hz");
    text(310 - gfx_text_width(end, &font_small), y + 1, end, UI_MUTED);
}

// Decide every box from bin coordinates before painting. The LCD sends
// five independent bands, so placement cannot depend on earlier pixels.
enum { TAG_H = 26, TAG_PAD = 24 };
struct tip { int16_t x, y; };
struct peak_box { int16_t x, y, width; uint8_t rank, colour; };

static bool locate(struct peak_box *p, int n, const struct tip *tips, int top, int bottom, bool axis_text, bool pixel_frame) {
    struct peak_box *q = &p[n];
    int px = tips[q->rank].x, py = tips[q->rank].y;
    if (bottom - top < TAG_H) return false;
    int best = 1000;
    for (int side = 0; side < 3; side++) {
        int left = side == 0 ? px + 7 : side == 1 ? px - q->width - 7 : px - q->width / 2;
        int x = clamp(left, 12, 311 - q->width);
        // Near a scale label use the closest free row. If even that
        // won't fit, slide left of the scale instead of losing the peak.
        int inset = axis_text && x + q->width > 262 ? 14 : 0;
        if (bottom - top < TAG_H + 2 * inset) {
            x = 262 - q->width;
            inset = 0;
        }
        static const int8_t offset[] = {-TAG_H - 6, -TAG_H / 2, 7, -2 * TAG_H - 8, TAG_H + 9};
        // When all five labels are allowed, a free row often starts
        // exactly where another label ends, especially near the edges.
        int rows = NUM(offset) + (pixel_frame ? 2 * n + 2 : 0);
        for (int row = 0; row < rows; row++) {
            int extra = row - NUM(offset);
            int y = extra < 0 ? py + offset[row] : extra < 2 ? (extra ? bottom - TAG_H : top) :
                    p[(extra - 2) / 2].y + ((extra & 1) ? TAG_H + 2 : -TAG_H - 2);
            y = clamp(y, top + inset, bottom - TAG_H - inset);
            int cost = __builtin_abs(x - left) + __builtin_abs(y + TAG_H + 6 - py) + (side == 2 ? 5 : 0);
            if (cost >= best) continue;
            // Avoid the other tips too, including peaks whose labels will
            // be placed later. Never cover our own tip or a previous box.
            for (int j = 0; j < NUM(R.peaks); ++j) {
                if (tips[j].x >= x - 3 && tips[j].x < x + q->width + 3 && tips[j].y >= y - 3 && tips[j].y < y + TAG_H + 3)
                    cost += j == q->rank ? 1000 : 150;
            }
            if (cost >= best) continue;
            bool ok = true;
            for (int j = 0; j < n; j++) {
                if (x < p[j].x + p[j].width + 3 && p[j].x < x + q->width + 3 &&
                    y < p[j].y + TAG_H + 2 && p[j].y < y + TAG_H + 2) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                best = cost;
                q->x = (int16_t)x;
                q->y = (int16_t)y;
            }
        }
    }
    return best < 1000;
}

static bool pinned_peak(int rank) {
    for (unsigned i = 0; i < M_PIN_SLOTS; i++) {
        int id = math_pins.item[1][i];
        if (id && id < MF_THD && (id - MF_FIRST) / 2 == rank) return true;
    }
    return false;
}

// In a dedicated Map 1 pane there is room for a two-line legend outside
// the live graph. Order the visible peaks by frequency while keeping P1..P5
// tied to their amplitude ranks, including when the view is zoomed.
static int peak_strip(int a, int b, int top, int bottom, bool list) {
    int ranks[NUM(R.peaks)], count = 0;
    for (int i = 0; i < NUM(R.peaks); ++i) {
        int k = R.peaks[i];
        if (!k || k < a || k >= b || W.db[k] <= MF_FLOOR) continue;
        if (!list && math_pins.labels == M_LABEL_AUTO && !pinned_peak(i) &&
            (count >= 3 || (count && W.db[k] < W.db[R.peaks[0]] - 40 * 128))) continue;
        int j = count++;
        while (j && R.peaks[ranks[j - 1]] > k) {
            ranks[j] = ranks[j - 1];
            --j;
        }
        ranks[j] = i;
    }
    if (!count) return top;
    int start = top + TAG_H + 2;
    if (!gfx_rows_visible(top, bottom - top + 1)) return start;
    int width = MF_COLS / count, margin = MF_COLS / NUM(R.peaks) / 2 - 1;
    for (int j = 0; j < count; ++j) {
        int i = ranks[j], bin = R.peaks[i];
        int ink = list && controls.select == i ? UI_PINK : !i || pinned_peak(i) ? UI_ACCENT : UI_TEXT;
        int x = 12 + mf_x(bin, a, b), y = trace_y(level(bin), start, bottom);
        int left = 12 + j * width, right = left + width - 2;
        int centre = clamp(x, left + margin, right - margin);
        gfx_line(centre, start - 2, x, y, ink);
        if (!gfx_rows_visible(top, TAG_H)) continue;
        char rank[] = {'P', (char)('1' + i), 0}, s[28];
        float f, amp;
        if (!mf_tone(i, &f, &amp)) continue;
        // Tight columns share the unit with the axis or header. A wide
        // SI prefix (e.g. MHz) must not run into the next rank's badge.
        int prefix = gfx_text_width(rank, &font_small) + 8;
        const char *freq = format(s, f, "Hz");
        int fw = gfx_text_width(freq, &font_small);
        if (fw + prefix > right - left) {
            freq = ui_fmt_si_short(s, f, "");
            fw = gfx_text_width(freq, &font_small);
            if (fw + prefix > right - left) {
                freq = ui_fmt_si3(s, f, "");
                fw = gfx_text_width(freq, &font_small);
            }
        }
        int label = clamp(centre - (fw + prefix) / 2, left, right - fw - prefix);
        int end = ui_tag(label, top, 12, rank, &font_small, ink, UI_BLACK);
        gfx_text(end + 2, top, freq, &font_small, ink);
        const char *value = format(s, amp, units[CFG.fft_unit]);
        int aw = gfx_text_width(value, &font_small);
        if (aw > width - 2) {
            value = CFG.fft_unit < M_FFT_RMS ? format(s, amp, "") : ui_fmt_si_short(s, amp, "");
            aw = gfx_text_width(value, &font_small);
        }
        gfx_text(clamp(centre - aw / 2, left, right - aw), top + 13, value, &font_small, UI_TEXT);
    }
    return start;
}

static void peak_labels(int a, int b, int top, int bottom, bool axis_text, bool list, int limit, bool pixel_frame) {
    if (!gfx_rows_visible(top, bottom - top + 1)) return;
    struct peak_box p[NUM(R.peaks)];
    struct tip tips[NUM(R.peaks)] = {0};
    for (int i = 0; i < NUM(R.peaks); ++i) {
        int bin = R.peaks[i];
        if (bin && bin >= a && bin < b)
            tips[i] = (struct tip){(int16_t)(12 + mf_x(bin, a, b)), (int16_t)trace_y(level(bin), top, bottom)};
    }
    int n = 0;
    // Place the selected peak first, then pinned peaks, then the strongest
    // remaining tones. A nearby label may yield, its measurement never does.
    for (int order = 0; order < 3; order++) {
        for (int i = 0; i < NUM(R.peaks) && n < limit; i++) {
            int bin = R.peaks[i];
            if (!tips[i].x) continue;
            int priority = list && controls.select == i ? 0 : pinned_peak(i) ? 1 : 2;
            if (priority != order) continue;
            if (!list && priority == 2 && math_pins.labels == M_LABEL_AUTO &&
                (n >= 3 || (n && W.db[bin] < W.db[R.peaks[0]] - 40 * 128))) continue;
            float f, amp;
            if (!mf_tone(i, &f, &amp)) continue;
            char s[28];
            int fw = gfx_text_width(format(s, f, "Hz"), &font_small);
            int aw = gfx_text_width(format(s, amp, units[CFG.fft_unit]), &font_small);
            p[n] = (struct peak_box){.width = (int16_t)(TAG_PAD + 4 + (fw > aw ? fw : aw)),
                .rank = (uint8_t)i, .colour = !priority ? UI_PINK : i == 0 || priority == 1 ? UI_ACCENT : UI_TEXT};
            if (locate(p, n, tips, top, bottom, axis_text, pixel_frame)) ++n;
        }
    }
    // Keep secondary ranks discoverable when there is room only for the
    // focused peak's full readout. Don't squeeze a number over another tip.
    if (list || math_pins.labels == M_LABEL_ALL) {
        for (int i = 0; i < NUM(R.peaks); ++i) {
            struct tip t = tips[i];
            if (!t.x) continue;
            bool room = true;
            int x = clamp(t.x - 4, 12, 302), y = t.y >= top + 15 ? t.y - 14 : t.y + 3;
            if (axis_text && x + 10 > 262 && (y < top + 14 || y + 12 > bottom - 14)) continue;
            for (int j = 0; j < n; j++) {
                if (p[j].rank == i || (x < p[j].x + p[j].width + 2 && x + 11 > p[j].x &&
                    y < p[j].y + TAG_H + 2 && y + 13 > p[j].y)) room = false;
            }
            for (int j = 0; j < NUM(R.peaks); ++j)
                if (j != i && tips[j].x && __builtin_abs(t.x - tips[j].x) < 12) room = false;
            if (!room) continue;
            char digit[] = {(char)('1' + i), 0};
            gfx_fill(x, y, 10, 12, UI_BLACK);
            gfx_text_box(x, y, 10, 12, digit, &font_small, UI_TEXT, GFX_CENTRE);
            gfx_hline(t.x - 1, t.y, 3, UI_VIOLET);
        }
    }
    // Draw all leaders under all the text and the focused box last.
    for (int i = n - 1; i >= 0; i--) {
        const struct peak_box *q = p + i;
        struct tip t = tips[q->rank];
        int x = clamp(t.x, q->x, q->x + q->width - 1), y = clamp(t.y, q->y, q->y + TAG_H - 1);
        gfx_line(t.x, t.y, x, y, q->colour);
        gfx_fill(t.x - 1, clamp(t.y - 1, top, bottom - 2), 3, 3, q->colour);
    }
    for (int i = n - 1; i >= 0; i--) {
        const struct peak_box *q = p + i;
        if (!gfx_rows_visible(q->y, TAG_H)) continue;
        float f, amp;
        if (!mf_tone(q->rank, &f, &amp)) continue;
        char rank[] = {'P', (char)('1' + q->rank), 0}, s[28];
        gfx_fill(q->x, q->y, q->width, 13, UI_BLACK);
        ui_tag(q->x + 1, q->y + 1, 12, rank, &font_small, q->colour, UI_BLACK);
        gfx_text_box(q->x + TAG_PAD, q->y, q->width - TAG_PAD - 3, 13, format(s, f, "Hz"), &font_small, q->colour, GFX_RIGHT);
        const char *value = format(s, amp, units[CFG.fft_unit]);
        int w = gfx_text_width(value, &font_small) + 6;
        gfx_fill(q->x + q->width - w, q->y + 13, w, 13, UI_BLACK);
        gfx_text_box(q->x + 2, q->y + 12, q->width - 5, 13, value, &font_small, UI_TEXT, GFX_RIGHT);
    }
}

static void readings(int a, int b, int top, int bottom, bool separate) {
    int y = UI_KEYS_Y - 31;
    int unit = CFG.fft_unit;
    int page = controls.page;
    int k = R.peaks[0];
    if (controls.setup) {
        char s[32];
        cell(13, y, "Bin", hz(1), "Hz");
        cell(164, y, "Span", hz((float)(b - a)), "Hz");
        gfx_fill(6, y + 13, 308, 18, UI_PANEL);
        gfx_text(12, y + 16, ui_math_tr(options[controls.option]), &font_small, UI_TEXT);
        gfx_text_box(110, y + 14, 102, 16, ui_math_tr(setting(s, true)), &font_small, UI_VIOLET, GFX_CENTRE);
        gfx_text_box(214, y + 14, 95, 16, ui_math_tr(controls.option == REFERENCE ? "< Off   Save >" : "< / > change"),
                     &font_small, UI_MUTED, GFX_RIGHT);
    } else if (page == MF_CURSORS) {
        int u = W.marker[0], v = W.marker[1], m = W.marker[controls.marker];
        // Paint the active line last, including when two bins share one column.
        marker(W.marker[!controls.marker], a, b, top, bottom, controls.marker ? "A" : "B", UI_TEXT, true, separate);
        marker(m, a, b, top, bottom, controls.marker ? "B" : "A", UI_PINK, true, separate);
        cell(13, y, controls.marker ? "B" : "A", hz((float)m), "Hz");
        cell(164, y, "Amp", mf_amplitude(&W, level(m), unit), units[unit]);
        cell(13, y + 15, "dF", hz((float)(v - u)), "Hz");
        cell(164, y + 15, "dB", W.db[u] == MF_FLOOR || W.db[v] == MF_FLOOR ?
             __builtin_nanf("") : level(v) - level(u), "dB");
    } else if (page == MF_DISTORTION) {
        cell(13, y - 15, "THD", R.thd, "%");
        cell(164, y - 15, "THD+N", R.thdn, "%");
        cell(13, y, "SNR", R.snr, "dB");
        cell(164, y, "SINAD", R.sinad, "dB");
        cell(13, y + 15, "ENOB", R.enob, "bit");
        text(164, y + 15, R.clipped ? "CLIP" : CFG.fft_run >= M_FFT_HOLD ? "Held spectrum" :
             !OK(R.thdn) ? CFG.window == MF_RECT || CFG.window == MF_HAMMING ? "Try Hann" : "Too few cycles" : "Estimate", UI_ACCENT);
    } else if (page == MF_HARMONIC || page == MF_LIST) {
        bool harmonics = page == MF_HARMONIC;
        int c = controls.select;
        int count = harmonics ? MF_HARMONICS : 5;
        // Keep the selected label readable even when ten harmonics fall in just a few pixels.
        int used[MF_HARMONICS], shown = 0;
        for (int j = 0; j < count && (harmonics || math_pins.labels == M_LABEL_OFF); ++j) {
            int i = (c + j) % count;
            int bin = harmonics ? (int)(R.peak_bin * (i + 1) + 0.5f) : R.peaks[i];
            if (!bin || bin < a || bin >= b) continue;
            bool room = true;
            for (int q = 0; q < shown; ++q)
                if (__builtin_abs(bin - used[q]) * MF_COLS < 21 * (b - a)) room = false;
            if (room) used[shown++] = bin;
            char label[8];
            ui_fmt_fixed(label, i + 1, 0);
            marker(bin, a, b, top, bottom, room ? label : NULL, i == c ? UI_PINK : UI_TEXT, false, separate);
        }
        char label[6] = {harmonics ? 'H' : 'P'};
        ui_fmt_fixed(label + 1, c + 1, 0);
        float f = hz(R.peak_bin * (c + 1)), v = R.harmonic[c];
        bool valid = harmonics ? f > 0 && f < W.rate / 2 : mf_tone(c, &f, &v);
        cell(13, y, label, valid ? f : __builtin_nanf(""), "Hz");
        cell(164, y, "Amp", valid ? v : __builtin_nanf(""), harmonics ? "dBc" : units[unit]);
        text(13, y + 15, "< Previous     Next >", UI_MUTED);
        cell(164, y + 15, "THD", R.thd, "%");
    } else {
        bool global = k && k >= a && k < b;
        if (!global) k = mf_peak(&W, a, b);
        if (!separate && W.db[k] > MF_FLOOR && (math_pins.labels == M_LABEL_OFF || controls.page != MF_PEAK || !global))
            marker(k, a, b, top, bottom, "P", UI_ACCENT, false, false);
        float f = global ? R.peak_bin : (float)k;
        float db = global ? R.peak_db : level(k);
        cell(13, y, "Peak", W.db[k] <= MF_FLOOR ? __builtin_nanf("") : hz(f), "Hz");
        cell(164, y, "Amp", W.db[k] <= MF_FLOOR ? __builtin_nanf("") : mf_amplitude(&W, db, unit), units[unit]);
        cell(13, y + 15, "Bin", hz(1), "Hz");
        cell(164, y + 15, "Span", hz((float)(b - a)), "Hz");
    }
}

void mf_ui_draw(const char *error, bool ready, bool full, bool chooser, int floor, bool cursors, bool pixel_frame) {
    int layout = CFG.fft_layout;
    if (full && layout == MF_OVERLAY) layout = MF_FULL;
    if (layout != MF_OVERLAY) gfx_fill(0, UI_GRID_Y, GFX_W, UI_GRID_H, UI_BLACK);
    int y = UI_GRID_Y + 2;
    int x = ui_tag(12, y - 1, 14, "FFT", &font_small, UI_VIOLET, UI_BLACK) + 4;
    x = text(x, y, inputs[CFG.fft_source], CFG.fft_source == 2 ? UI_VIOLET : CFG.fft_source == 1 ? UI_CH2 : UI_CH1);
    if (!cursors || pixel_frame) {
        x = text(x, y, lengths[CFG.fft_len], UI_TEXT);
        x = text(x, y, ui_math_windows[CFG.window], UI_MUTED);
    }
    if (!cursors || pixel_frame || CFG.fft_run) x = text(x, y, modes[CFG.fft_run], UI_TEXT);
    x = text(x, y, units[CFG.fft_unit], UI_VIOLET);
    if (!ready || error) {
        text(14, 75, error ? error : "Waiting for record", UI_ACCENT);
        if (controls.setup) {
            char s[32];
            gfx_fill(10, UI_KEYS_Y - 18, 302, 18, UI_PANEL);
            gfx_text(13, UI_KEYS_Y - 15, ui_math_tr(options[controls.option]), &font_small, UI_TEXT);
            gfx_text(125, UI_KEYS_Y - 15, ui_math_tr(setting(s, false)), &font_small, UI_VIOLET);
        }
        return;
    }
    int a, b;
    range(&a, &b);
    if (R.clipped) text(x, y, "CLIP", UI_RED);
    else if (W.compare) text(x, y, W.ref_first == a && W.ref_end == b ? "REF" : "REF?", UI_MUTED);
    else if (CFG.fft_track) text(x, y, "Track", UI_GREEN);
    if (layout == MF_SPLIT) draw_overview(pixel_frame);
    bool focus = (full || math_panel_active()) && !chooser;
    int top = layout == MF_SPLIT ? 81 : 36;
    bool plain = !chooser && !controls.setup && controls.page == MF_PEAK;
    int pins = plain ? math_pin_height(true) : 0;
    // The user-selected readouts replace the default two rows. The peak
    // is already on the plot and Bin / Span are themselves pinnable.
    int base = (focus ? UI_KEYS_Y : floor) - (focus && !pins ? 49 : 19) - pins;
    if (focus && !controls.setup && controls.page == MF_DISTORTION) base -= 15;
    bool water = focus && !controls.setup && controls.page == MF_WATERFALL;
    if (base < top + 15) { top = 36; gfx_fill(10, 34, 302, 46, UI_BLACK); }
    int bottom = base - 1 - (water ? MF_ROWS : 0);
    bool compact = !focus && !chooser && floor < UI_KEYS_Y - 1;
    bool list = focus && !controls.setup && controls.page == MF_LIST;
    bool labels_on = !cursors && math_pins.labels != M_LABEL_OFF && (plain || list);
    bool separate = pixel_frame && layout != MF_OVERLAY;
    if (separate) {
        // Always paint the live curve last inside the plot. Every band must
        // use the same graph bounds even if it cannot see the legend.
        if (labels_on && bottom - top >= TAG_H + 18) top = peak_strip(a, b, top, bottom, list);
        else if (focus && !controls.setup && (controls.page == MF_CURSORS || controls.page == MF_HARMONIC || list))
            top += UI_STRIP_H;
        if (focus && !pins) readings(a, b, top, bottom, true);
    }
    graph(a, b, top, bottom, layout == MF_OVERLAY, compact, pixel_frame);
    if (water) waterfall(bottom + 1, pixel_frame);
    axis(a, b, base, cursors && !pixel_frame);
    if (layout != MF_OVERLAY && !CFG.position[0]) scale_labels(top, bottom, base, pixel_frame);
    if (!separate && focus && !pins) readings(a, b, top, bottom, false);
    if (!separate && labels_on) {
        // Each two-line label can take several hundred of the stock LCD's
        // 8192 colour runs. Reserve room for the reference and readout rows.
        int limit = NUM(R.peaks);
        if (!pixel_frame) {
            if ((compact && (pins || floor <= UI_KEYS_Y - 1 - 2 * UI_STRIP_H)) || (pins && (focus || W.compare))) limit = 1;
            else if (pins || W.compare || layout == MF_SPLIT) limit = 2;
            else if (focus || floor != UI_KEYS_Y - 1) limit = 3;
        }
        peak_labels(a, b, top, bottom, layout != MF_OVERLAY && !CFG.position[0], list, limit, pixel_frame);
    }
    if (pins) math_pin_draw(true, focus ? UI_KEYS_Y : floor);
}
