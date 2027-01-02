#include "math_pins.h"
#include "math_panel.h"
#include "math_fft_ui.h"
#include "scope_workspace.h"
#include "ui/language.h"

#define T scope_work.math
#define W scope_work.spectrum
#define BAD __builtin_nanf("")

static const char *const time_names[] = {
    "Clear", "M1 Pk-Pk", "M1 RMS", "M1 Mean", "M1 Freq", "M1 Min", "M1 Max", "M1 Events",
    "M2 Pk-Pk", "M2 RMS", "M2 Mean", "M2 Freq", "M2 Min", "M2 Max", "M2 Events",
    "P avg", "S", "PF", "Phase", "Delay", "Energy", "E/cyc", "Vrms", "Irms", "Lag", "Corr", "Edge"
};
static const char *const fft_names[] = {
    "Clear", "P1 Freq", "P1 Amp", "P2 Freq", "P2 Amp", "P3 Freq", "P3 Amp", "P4 Freq", "P4 Amp", "P5 Freq", "P5 Amp",
    "THD", "THD+N", "SNR", "SINAD", "ENOB", "H2", "H3", "H4", "H5", "H6", "H7", "H8", "H9", "H10", "Bin", "Span"
};
_Static_assert(sizeof time_names / sizeof *time_names == M_PIN_TIME_MAX + 1, "time readout IDs");
_Static_assert(sizeof fft_names / sizeof *fft_names == M_PIN_FFT_MAX + 1, "FFT readout IDs");

static const char *name(bool fft, int id) {
    return fft ? fft_names[id] : time_names[id];
}

static uint8_t ink(bool fft, int id) {
    if (!id) return UI_MUTED;
    if (fft) return id < MF_THD ? UI_ACCENT : UI_VIOLET;
    return id >= MT_POWER ? UI_ACCENT : id >= MT_SECOND ? UI_GREEN : UI_VIOLET;
}

static bool offered(bool fft, int id) {
    if (!id || fft || id < MT_SECOND) return true;
    if (id < MT_POWER) return math_cfg.expr[1].op != MX_OFF;
    if (id < MT_DELAY) return math_cfg.expr[0].op == MX_POWER || math_cfg.expr[1].op == MX_POWER;
    return mx_binary(math_cfg.expr[0].op) || mx_binary(math_cfg.expr[1].op);
}

int math_pin_step(bool fft, int id, int direction, bool group) {
    int count = (fft ? M_PIN_FFT_MAX : M_PIN_TIME_MAX) + 1;
    do {
        id = (id + direction + count) % count;
        bool start = fft ? id == MF_THD || id == MF_H2 || id == MF_BIN :
                           id == MT_SECOND || id == MT_POWER || id == MT_DELAY;
        if ((!group || id <= 1 || start) && offered(fft, id)) return id;
    } while (id);
    return 0;
}

void math_pin_assign(bool fft, int id, int slot) {
    uint8_t *bank = math_pins.item[fft];
    if (bank[slot] == id) id = 0;
    // Moving a pin exchanges positions without silently losing the other one.
    if (id) for (int i = 0; i < M_PIN_SLOTS; i++)
        if (bank[i] == id) bank[i] = bank[slot];
    bank[slot] = (uint8_t)id;
}

int math_pin_cards(bool fft, int id, ui_key_t keys[M_PIN_SLOTS]) {
    static const char *const positions[] = {"Pin 1", "Pin 2", "Pin 3", "Pin 4"};
    int selected = 0;
    for (int i = 0; i < M_PIN_SLOTS; i++) {
        int n = math_pins.item[fft][i];
        keys[i] = (ui_key_t){positions[i], n ? name(fft, n) : "--", ink(fft, n), true};
        if (id && n == id) selected = i + 1;
    }
    return selected;
}

static float time_value(int id, const char **u) {
    if (!offered(false, id)) return BAD;
    if (id < MT_POWER) {
        int k = id >= MT_SECOND;
        const struct mx_stats *s = &T.dsp.lane[k].stats;
        if (!s->n || !T.dsp.formula[k].op) return BAD;
        int field = id - (k ? MT_SECOND : MT_FIRST);
        *u = mx_unit_name(s->unit);
        switch (field) {
        case 0: return s->max - s->min;
        case 1: return s->rms;
        case 2: return __builtin_fabsf(s->mean) < s->rms * 1e-6f ? 0 : s->mean;
        case 3: *u = "Hz"; return s->hz;
        case 4: return s->min;
        case 5: return s->max;
        default: *u = ""; return (float)s->events;
        }
    }
    if (id >= MT_DELAY) {
        if (!T.aligned || T.rate <= 0) return BAD;
        if (id == MT_DELAY + 1) return T.align.correlation;
        *u = "s";
        return (id == MT_DELAY ? T.align.samples : T.align.edge) / T.rate;
    }
    if (!T.dsp.power_n || !T.dsp.use_power) return BAD;
    const struct mx_power *v = &T.dsp.power;
    switch (id - MT_POWER) {
    case 0: *u = "W"; return v->watts;
    case 1: *u = "VA"; return v->va;
    case 2: return v->pf;
    case 3: *u = "deg"; return v->phase;
    case 4: *u = "s"; return v->delay;
    case 5: *u = "J"; return v->energy;
    case 6: *u = "J"; return v->cycle_energy;
    case 7: *u = "V"; return v->vrms;
    default: *u = "A"; return v->irms;
    }
}

static float fft_value(int id, const char **u) {
    const struct mf_result *r = &W.result;
    if (id < MF_THD) {
        float freq, amp;
        if (!mf_tone((id - 1) / 2, &freq, &amp)) return BAD;
        if (id & 1) { *u = "Hz"; return freq; }
        static const char *const units[] = {"dBFS", "dBV", "Vrms", "Vpk"};
        *u = units[math_cfg.fft_unit];
        return amp;
    }
    if (id >= MF_BIN) {
        int a, b;
        mf_range(&W, math_cfg.fft_zoom, math_cfg.fft_center, &a, &b);
        *u = "Hz";
        return W.rate / W.n * (id == MF_BIN ? 1 : b - a);
    }
    if (id >= MF_H2) {
        *u = "dBc";
        return r->harmonic[id - MF_H2 + 1];
    }
    switch (id - MF_THD) {
    case 0: *u = "%"; return r->thd;
    case 1: *u = "%"; return r->thdn;
    case 2: *u = "dB"; return r->snr;
    case 3: *u = "dB"; return r->sinad;
    default: *u = "bit"; return r->enob;
    }
}

static const char *value(char *s, bool fft, int id) {
    const char *u = "";
    float v = fft ? fft_value(id, &u) : time_value(id, &u);
    return math_readout(s, v, u);
}

void math_pin_preview(bool fft, int id, bool ready) {
    int y = UI_KEYS_Y - 34;
    if (!gfx_rows_visible(y, 34)) return;
    char text[28];
    gfx_fill(6, y, 308, 34, UI_PANEL);
    gfx_fill(6, y, 3, 34, ink(fft, id));
    gfx_text_box(13, y, 100, 17, ui_math_tr(name(fft, id)), &font_small, ink(fft, id), GFX_LEFT);
    gfx_text_box(114, y, 104, 17, id && ready ? value(text, fft, id) : "--", &font_small, UI_TEXT, GFX_LEFT);
    gfx_text_box(216, y, 92, 17, ui_math_tr("< / > change"), &font_small, UI_MUTED, GFX_RIGHT);
    gfx_text_box(13, y + 16, 296, 16, ui_math_tr("Up/Dn group   F1-F4 pin/unpin   Back done"), &font_small, UI_TEXT, GFX_CENTRE);
}

// The trace page and the unfocused scope use the same live data. Never cache
// a value across a change of formula, source, capture or workspace owner.
int math_pin_height(bool fft) {
    int n = 0;
    for (int i = 0; i < M_PIN_SLOTS; i++) n += math_pins.item[fft][i] != 0;
    return ((n + 1) / 2) * UI_STRIP_H;
}

void math_pin_draw(bool fft, int bottom) {
    int height = math_pin_height(fft), top = bottom - height;
    if (!height || !gfx_rows_visible(top, height)) return;
    int i = 0;
    for (int slot = 0; slot < M_PIN_SLOTS; slot++) {
        int id = math_pins.item[fft][slot];
        if (!id) continue;
        int x = 14 + (i & 1) * 150, y = top + (i / 2) * UI_STRIP_H;
        i++;
        if (!gfx_rows_visible(y, UI_STRIP_H)) continue;
        char text[28];
        ui_scope_readout(x, y, ui_math_readout_label(name(fft, id)), value(text, fft, id), ink(fft, id));
    }
}
