#include "math_fft_ui.h"
#include "math_panel.h"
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
enum option { LENGTH, WINDOW, SOURCE, UNIT, MODE, LAYOUT, SHIFT, SCALE, TRACK, REFERENCE, CLEAR, OPTIONS };
static const char *const options[] = {
    "FFT points", "Window", "Source", "Unit", "Average / hold", "Layout", "Time offset",
    "Y range", "Track peak", "Reference", "History"
};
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

void mf_ui_page(unsigned page) {
    if (page >= MF_PAGES) return;
    controls.page = (uint8_t)page;
    controls.select = controls.marker = 0;
    controls.setup = false;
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
        k[3] = (ui_key_t){"FFT", "Done", UI_GREEN, true};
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
        } else if (key == KEY_F3) controls.fine = !controls.fine;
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
        controls.select = (uint8_t)cycle(controls.select, d, count);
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
    return gfx_text(x, y, ui_math_tr(s), &font_small, colour) + 5;
}

static const char *format(char *s, float v, const char *unit) {
    return OK(v) ? ui_fmt_si_short(s, v, unit) : "--";
}

static void cell(int x, int y, const char *title, float v, const char *unit) {
    char s[32];
    int start = text(x, y, title, UI_MUTED);
    gfx_text_box(start, y - 1, 146 + x - start, 14, format(s, v, unit), &font_small, UI_TEXT, GFX_LEFT);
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
    case REFERENCE: return ready && W.compare ? "Saved" : "Off";
    case CLEAR: return "Clear";
    default: return "";
    }
}

static void draw_overview(void) {
    if (!gfx_rows_visible(34, 46)) return;
    gfx_fill(10, 34, 302, 46, UI_BLACK);
    gfx_fill(12 + W.start_x, 35, W.end_x - W.start_x + 1, 42, UI_PANEL);
    gfx_hline(12, 56, 300, UI_FRAME);
    int end = 0, start = 0;
    int ink = CFG.fft_source == 2 ? UI_VIOLET : CFG.fft_source == 1 ? UI_CH2 : UI_CH1;
    // In the busiest split views each overview pixel pair shares its
    // extrema. The selected FFT still reads the original samples.
    int pitch = controls.page == MF_WATERFALL || W.compare ? 2 : 1;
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
        if (hi - lo < 3) gfx_fill(12 + i, lo, pitch, hi - lo + 1, ink);
        else { gfx_hline(12 + i, a, pitch, ink); gfx_hline(12 + i, b, pitch, ink); }
        start = a; end = b;
    }
    gfx_vline(12 + W.start_x, 35, 42, UI_VIOLET);
    gfx_vline(12 + W.end_x, 35, 42, UI_VIOLET);
}

static void waterfall(int y) {
    if (!gfx_rows_visible(y, MF_ROWS)) return;
    static const uint8_t palette[] = {UI_BLACK, UI_BG, UI_BG, UI_PANEL, UI_PANEL, UI_SELECT, UI_SELECT, UI_CH2,
                                      UI_CH2, UI_GREEN, UI_GREEN, UI_ACCENT, UI_ACCENT, UI_RED, UI_PINK, UI_WHITE};
    gfx_fill(10, y, 302, MF_ROWS, UI_BLACK);
    for (int row = 0; row < W.rows; ++row) {
        if (!gfx_rows_visible(y + row, 1)) continue;
        const uint8_t *data = W.history[(W.head + MF_ROWS - 1 - row) % MF_ROWS];
        int pitch = W.compare && CFG.fft_layout == MF_SPLIT ? 2 : 1;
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

static void graph(int a, int b, int top, int bottom, bool overlay) {
    if (!gfx_rows_visible(top, bottom - top + 1)) return;
    bool ref = W.compare && W.ref_first == a && W.ref_end == b;
    int limit = controls.page == MF_WATERFALL ? 2 : ref ? 3 : 5;
    int previous = 0;
    int peak_x = R.peaks[0] && R.peaks[0] >= a && R.peaks[0] < b ? mf_x(R.peaks[0], a, b) : -1000;
    // At high zoom each bin spans several columns. Reserve enough vertical
    // runs to join the two slopes of the main lobe even on a noisy floor.
    int radius = b - a < MF_COLS ? (2 * MF_COLS + b - a - 1) / (b - a) : 0;
    int extra = 2 * (bottom - top);
    if (!overlay) {
        for (int i = 1; i < 5; ++i)
            gfx_hdots(12, top + (bottom - top) * i / 5, 300, ref || controls.page == MF_WATERFALL ? 25 : 12, UI_FRAME);
        for (int i = 1; i < 6; ++i) gfx_vline(12 + i * 50, bottom - 2, 3, UI_MUTED);
    }
    for (int i = 0; i < MF_COLS; ++i) {
        int x = 12 + i;
        int y = trace_y(mf_project(&W, a, b, i) / 128.0f, top, bottom);
        bool peak = i == peak_x;
        if (ref && (controls.page != MF_WATERFALL ||
                    W.reference[i] > W.reference[i ^ 1] || (!(i & 1) && W.reference[i] == W.reference[i + 1])))
            gfx_pixel(x, trace_y(W.reference[i] / 128.0f, top, bottom), UI_MUTED);
        int lo = previous < y ? previous : y, hi = previous > y ? previous : y;
        // Connect short changes and the strongest peak. Isolated columns
        // stay visible on a noisy floor without exceeding the LCD run limit.
        bool slope = radius && __builtin_abs(i - peak_x) <= radius && hi - lo <= extra;
        if (i && (hi - lo < limit || slope || (peak && lo < top + 12))) {
            if (hi - lo >= limit) extra -= hi - lo;
            gfx_vline(x, lo, hi - lo + 1, UI_VIOLET);
        } else gfx_pixel(x, y, UI_VIOLET);
        if (peak && b - a >= MF_COLS)
            gfx_vline(x, y, bottom - y + 1, UI_VIOLET);
        previous = y;
    }
    if (!overlay && !CFG.position[0]) {
        char s[32];
        float max = mf_amplitude(&W, 0, CFG.fft_unit);
        if (CFG.fft_unit >= M_FFT_RMS) max /= 1U << CFG.fft_scale;
        float min = CFG.fft_unit < M_FFT_RMS ? max - range_db[CFG.fft_scale] : 0;
        for (int i = 0; i < 2; ++i) {
            int y = i ? bottom - 12 : top + 1;
            const char *label = format(s, i ? min : max, "");
            int width = gfx_text_width(label, &font_small) + 3;
            gfx_fill(309 - width, y, width, 12, UI_BLACK);
            gfx_text_box(309 - width, y, width, 12, label, &font_small, UI_MUTED, GFX_RIGHT);
        }
    }
}

static void marker(int bin, int a, int b, int top, int bottom, const char *name, int ink, bool line) {
    if (bin < a || bin >= b) return;
    int x = 12 + mf_x(bin, a, b);
    int y = trace_y(level(bin), top, bottom);
    if (line) gfx_vline(x, top + 14, bottom - top - 13, ink);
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

static void axis(int a, int b, int y) {
    char s[32];
    gfx_fill(0, y, GFX_W, 15, UI_BG);
    text(12, y + 1, format(s, hz((float)a), "Hz"), UI_MUTED);
    gfx_text_box(100, y, 120, 15, format(s, hz((a + b) * 0.5f), "Hz"), &font_small, UI_VIOLET, GFX_CENTRE);
    gfx_text_box(220, y, 90, 15, format(s, hz((float)b), "Hz"), &font_small, UI_MUTED, GFX_RIGHT);
}

static void readings(int a, int b, int top, int bottom) {
    int y = UI_KEYS_Y - 31;
    int unit = CFG.fft_unit;
    int page = controls.page;
    gfx_fill(0, y - 2, GFX_W, 33, UI_BG);
    int k = R.peaks[0];
    if (controls.setup) {
        char s[32];
        cell(13, y, "Bin", hz(1), "Hz");
        cell(164, y, "Span", hz((float)(b - a)), "Hz");
        gfx_fill(6, y + 13, 308, 18, UI_PANEL);
        text(12, y + 16, options[controls.option], UI_TEXT);
        gfx_text_box(110, y + 14, 102, 16, ui_math_tr(setting(s, true)), &font_small, UI_VIOLET, GFX_CENTRE);
        gfx_text_box(214, y + 14, 95, 16, ui_math_tr(controls.option == REFERENCE ? "< Off   Save >" : "< / > change"),
                     &font_small, UI_MUTED, GFX_RIGHT);
    } else if (page == MF_CURSORS) {
        int u = W.marker[0], v = W.marker[1], m = W.marker[controls.marker];
        // Paint the active line last, including when two bins share one column.
        marker(W.marker[!controls.marker], a, b, top, bottom, controls.marker ? "A" : "B", UI_TEXT, true);
        marker(m, a, b, top, bottom, controls.marker ? "B" : "A", UI_PINK, true);
        cell(13, y, controls.marker ? "B" : "A", hz((float)m), "Hz");
        cell(164, y, "Amp", mf_amplitude(&W, level(m), unit), units[unit]);
        cell(13, y + 15, "dF", hz((float)(v - u)), "Hz");
        cell(164, y + 15, "dB", W.db[u] == MF_FLOOR || W.db[v] == MF_FLOOR ?
             __builtin_nanf("") : level(v) - level(u), "dB");
    } else if (page == MF_DISTORTION) {
        gfx_fill(10, y - 16, 302, 15, UI_BG);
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
        for (int j = 0; j < count; ++j) {
            int i = (c + j) % count;
            int bin = harmonics ? (int)(R.peak_bin * (i + 1) + 0.5f) : R.peaks[i];
            if (!bin || bin < a || bin >= b) continue;
            bool room = true;
            for (int q = 0; q < shown; ++q)
                if (__builtin_abs(bin - used[q]) * MF_COLS < 21 * (b - a)) room = false;
            if (room) used[shown++] = bin;
            char label[8];
            ui_fmt_fixed(label, i + 1, 0);
            marker(bin, a, b, top, bottom, room ? label : NULL, i == c ? UI_PINK : UI_TEXT, false);
        }
        char label[6] = {harmonics ? 'H' : 'P'};
        ui_fmt_fixed(label + 1, c + 1, 0);
        float f = harmonics ? R.peak_bin * (c + 1) : (float)R.peaks[c];
        float v = harmonics ? R.harmonic[c] : mf_amplitude(&W, level(R.peaks[c]), unit);
        bool valid = f > 0 && f < W.n / 2;
        cell(13, y, label, valid ? hz(f) : __builtin_nanf(""), "Hz");
        cell(164, y, "Amp", valid ? v : __builtin_nanf(""), harmonics ? "dBc" : units[unit]);
        text(13, y + 15, "< Previous     Next >", UI_MUTED);
        cell(164, y + 15, "THD", R.thd, "%");
    } else {
        bool global = k && k >= a && k < b;
        if (!global) k = mf_peak(&W, a, b);
        if (W.db[k] > MF_FLOOR) marker(k, a, b, top, bottom, "P", UI_ACCENT, false);
        float f = global ? R.peak_bin : (float)k;
        float db = global ? R.peak_db : level(k);
        cell(13, y, "Peak", W.db[k] <= MF_FLOOR ? __builtin_nanf("") : hz(f), "Hz");
        cell(164, y, "Amp", W.db[k] <= MF_FLOOR ? __builtin_nanf("") : mf_amplitude(&W, db, unit), units[unit]);
        cell(13, y + 15, "Bin", hz(1), "Hz");
        cell(164, y + 15, "Span", hz((float)(b - a)), "Hz");
    }
}

void mf_ui_draw(const char *error, bool ready, bool full, bool chooser) {
    int layout = CFG.fft_layout;
    if (full && layout == MF_OVERLAY) layout = MF_FULL;
    if (layout != MF_OVERLAY) gfx_fill(0, UI_GRID_Y, GFX_W, UI_GRID_H, UI_BLACK);
    gfx_fill(0, UI_GRID_Y, GFX_W, 15, UI_BG);
    int y = UI_GRID_Y + 2;
    int x = ui_tag(12, y - 1, 14, "FFT", &font_small, UI_VIOLET, UI_BLACK) + 4;
    x = text(x, y, inputs[CFG.fft_source], CFG.fft_source == 2 ? UI_VIOLET : CFG.fft_source == 1 ? UI_CH2 : UI_CH1);
    x = text(x, y, lengths[CFG.fft_len], UI_TEXT);
    x = text(x, y, ui_math_windows[CFG.window], UI_MUTED);
    x = text(x, y, modes[CFG.fft_run], UI_TEXT);
    x = text(x, y, units[CFG.fft_unit], UI_VIOLET);
    if (!ready || error) {
        text(14, 75, error ? error : "Waiting for record", UI_ACCENT);
        if (controls.setup) {
            char s[32];
            gfx_fill(10, UI_KEYS_Y - 18, 302, 18, UI_PANEL);
            text(13, UI_KEYS_Y - 15, options[controls.option], UI_TEXT);
            text(125, UI_KEYS_Y - 15, setting(s, false), UI_VIOLET);
        }
        return;
    }
    int a, b;
    range(&a, &b);
    if (R.clipped) text(x, y, "CLIP", UI_RED);
    else if (W.compare) text(x, y, W.ref_first == a && W.ref_end == b ? "REF" : "REF?", UI_MUTED);
    else if (CFG.fft_track) text(x, y, "Track", UI_GREEN);
    if (layout == MF_SPLIT) draw_overview();
    bool focus = (full || math_panel_active()) && !chooser;
    int top = layout == MF_SPLIT ? 81 : 36;
    int base = UI_KEYS_Y - (focus ? 49 : 19);
    if (focus && !controls.setup && controls.page == MF_DISTORTION) base -= 15;
    bool water = focus && !controls.setup && controls.page == MF_WATERFALL;
    int bottom = base - 1 - (water ? MF_ROWS : 0);
    graph(a, b, top, bottom, layout == MF_OVERLAY);
    if (water) waterfall(bottom + 1);
    axis(a, b, base);
    if (focus) readings(a, b, top, bottom);
}
