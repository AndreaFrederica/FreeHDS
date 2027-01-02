#include "math_panel.h"
#include "math_fft_ui.h"
#include "math_pins.h"
#include "analysis.h"
#include "scope_workspace.h"
#include "scope_keys.h"
#include "keys.h"
#include "refs_app.h"
#include "res.h"
#include "hot.h"
#include "ui/fonts.h"
#include "ui/menu_scope.h"
#include "ui/language.h"
#include <string.h>

#define DATA scope_work.math
#define DSP DATA.dsp
#define OK(x) __builtin_isfinite(x)
#define COUNT(x) (int)(sizeof(x) / sizeof((x)[0]))
enum edit_mode { EDIT_NONE, EDIT_FUNCTION, EDIT_PARAMETER, EDIT_TOOLS, EDIT_CONFIRM, EDIT_PRESET, EDIT_PINS };
enum parameter {
    SOURCE, POST, FREQUENCY, QUALITY, TAPS, GAIN, BIAS, DB_REF, SENSE, OHMS, DESKEW, SLOT, EVENT, THRESHOLD,
    PARAM_COUNT
};
enum action {
    LAYOUT, SECOND, REFERENCE, COMPARE, SAVE, SAVE_MATH, ALIGN, MATCH, FIND, FULL, RESET, PINS, ACTION_COUNT
};

static struct {
    bool focus, fine, dirty;
    uint8_t lane, page, edit, param, action, cursor, target;
    int16_t x[2], event_x;
    const char *notice;
} ui = {.x = {80, 220}};

static const char *const layouts[] = {"Overlay", "Math only", "CH1 + M", "CH2 + M"};
static const char *const pages[] = {"Trace", "Measure", "Cursors", "Events", "Power", "Delay"};
static const char *const events[] = {"Rising", "Falling", "Above", "Below"};
static const char *const parameters[] = {
    "Source A", "Then", "Cutoff", "Q", "Samples", "Gain", "Offset", "Reference", "Current", "Sensitivity",
    "Shift B", "Reference", "Find", "Threshold"
};
static const char *const actions[] = {
    "Layout", "Second trace", "Reference", "Compare A", "Save source", "Save math", "Align time", "Match gain + time",
    "Find events", "Full screen", "Reset math", "Pin readings"
};
static const char *const slots[] = {"R1", "R2", "R3", "R4"};
static const uint8_t groups[] = {MX_FFT, MX_ADD, MX_RSUB, MX_INV, MX_DIFF, MX_RMS, MX_LP, MX_POWER, MX_REF, MX_IMPEDANCE, MX_COUNT};
static const char *const categories[] = {"Spectrum", "Classic", "Two inputs", "Transform", "Calculus", "Trend", "Filter", "Power / match", "Reference", "Impedance"};

// The two banks name the complete formula before any key is pressed.
// Changing lanes or backing out never applies an intermediate expression.
static const struct {
    const char *name;
    uint8_t op, post;
} presets[2][4] = {
    {{"CH1-CH2", MX_SUB, 0}, {"LPF(1-2)", MX_SUB, MX_LP}, {"RMS(1-2)", MX_SUB, MX_RMS}, {"Power", MX_POWER, 0}},
    {{"Abs(1-2)", MX_SUB, MX_ABS}, {"LPF", MX_LP, 0}, {"Smooth d/dt", MX_SDIFF, 0}, {"AC integral", MX_ACINT, 0}},
};

static int limit(int x, int lo, int hi) { return x < lo ? lo : x > hi ? hi : x; }
static int cycle(int n, int d, int total) { return (n + d + total) % total; }
static int group(int op) {
    int i = 0;
    while (i + 1 < COUNT(categories) && groups[i + 1] <= op) ++i;
    return i;
}
static struct mx_formula *selected(void) { return &math_cfg.expr[ui.lane]; }
static bool fft(void) { return math_cfg.expr[0].op == MX_FFT; }
static bool dual(void) { return !fft() && math_cfg.expr[1].op; }
static const char *source(void) { return selected()->source ? "CH2" : "CH1"; }
static uint8_t colour(int k) { return k ? UI_GREEN : UI_VIOLET; }
static const char *op_name(int op) { return op ? ui_math_modes[op] : "None"; }
static bool can_read(void) { return analysis_math_ready() && !fft(); }
static const char *unit(int k) { return can_read() ? mx_unit_name(DSP.lane[k].stats.unit) : ""; }

bool math_panel_active(void) { return math_cfg.enabled && ui.focus; }
bool math_panel_editing(void) { return ui.edit != EDIT_NONE || (fft() && mf_ui_editing()); }
int math_panel_lane(void) { return ui.lane; }
void math_panel_markers(int *a, int *b) { *a = ui.x[0]; *b = ui.x[1]; }
void math_panel_set_markers(int a, int b) {
    ui.x[0] = (int16_t)limit(a, 0, MX_COLS - 1);
    ui.x[1] = (int16_t)limit(b, 0, MX_COLS - 1);
    ui.dirty = true;
}
bool math_panel_pending(void) { bool dirty = ui.dirty; ui.dirty = false; return dirty; }
void math_panel_leave(void) {
    ui.focus = false;
    mf_ui_reset();
    ui.lane = ui.edit = ui.page = 0;
    ui.notice = NULL;
    ui.dirty = true;
}
void math_panel_focus(int lane) {
    math_panel_leave();
    ui.focus = true;
    ui.lane = lane && dual();
}
void math_panel_page(int page) {
    if ((unsigned)page >= COUNT(pages)) return;
    ui.page = (uint8_t)page;
    if (page == M_PAGE_SEARCH) ui.event_x = -1;
    ui.edit = EDIT_NONE;
    ui.notice = NULL;
    ui.dirty = true;
}
void math_panel_tools(void) {
    ui.target = math_cfg.params.ref;
    ui.edit = EDIT_TOOLS;
    ui.notice = NULL;
    ui.dirty = true;
}

void math_panel_pins(int id) {
    ui.edit = EDIT_PINS;
    ui.target = (uint8_t)id;
    ui.dirty = true;
}

static int pin_start(void) {
    if (fft()) return mf_ui_pin_id();
    if (ui.page == M_PAGE_POWER) return MT_POWER;
    if (ui.page == M_PAGE_ALIGN) return MT_DELAY;
    if (ui.page == M_PAGE_STATS) return ui.lane ? MT_SECOND : MT_FIRST;
    return 0;
}

void math_panel_presets(void) {
    ui.target = 0;
    ui.edit = EDIT_PRESET;
    ui.notice = NULL;
    ui.dirty = true;
}

static void apply_preset(unsigned n) {
    const unsigned op = presets[ui.target][n].op;
    unsigned post = presets[ui.target][n].post;
    math_change_op(ui.lane, op);
    selected()->post = (uint8_t)post;  // also when the first operation was unchanged
    math_cfg.div[ui.lane] = M_AUTO;
    math_cfg.position[ui.lane] = 0;
    if (!ui.lane) math_cfg.legacy = 0;
    math_panel_page(op == MX_POWER ? M_PAGE_POWER : M_PAGE_TRACE);
    analysis_math_restart();
}

static bool has_op(int op) { return selected()->op == op || selected()->post == op; }

static bool offered(int id) {
    unsigned op = selected()->op, post = selected()->post;
    switch (id) {
    case SOURCE: return op != MX_REF && op != MX_ADD && op != MX_SUB && op != MX_RSUB && op != MX_MATCH && op != MX_POWER && op != MX_IMPEDANCE;
    case POST: return op > MX_FFT && op != MX_AVG && op != MX_ENV;
    case FREQUENCY: return (op >= MX_LP && op <= MX_NOTCH) || (post >= MX_LP && post <= MX_NOTCH);
    case QUALITY: return offered(FREQUENCY);
    case TAPS: return (op >= MX_RMS && op <= MX_MEDIAN) || (post >= MX_RMS && post <= MX_MEDIAN);
    case GAIN: case BIAS: return has_op(MX_GAIN) || op == MX_MATCH;
    case DB_REF: return has_op(MX_LOG);
    case SENSE: case OHMS: return op == MX_POWER || op == MX_IMPEDANCE;
    case DESKEW: return mx_binary(op);
    case SLOT: return op == MX_REF || op == MX_COMPARE || op == MX_REFDIV;
    case EVENT: case THRESHOLD: return true;
    default: return false;
    }
}

static void next_param(int d) {
    do ui.param = (uint8_t)cycle(ui.param, d, PARAM_COUNT); while (!offered(ui.param));
}

static void edit_params(void) {
    if (fft()) { ui.edit = EDIT_NONE; mf_ui_setup(); return; }
    ui.edit = EDIT_PARAMETER;
    ui.fine = false;
    ui.param = offered(SENSE) ? SENSE : offered(FREQUENCY) ? FREQUENCY : offered(TAPS) ? TAPS :
        offered(GAIN) ? GAIN : offered(SLOT) ? SLOT : offered(DB_REF) ? DB_REF : offered(SOURCE) ? SOURCE : POST;
}

static float stepped(float v, int d, bool fine, float min, float max) {
    float a = __builtin_fabsf(v);
    if (fine) {
        float step = mx_step(mx_ceil(a > 0 ? a : 1) - 6);
        v += d * step;
    } else if (!v) v = d * 0.001f;
    else {
        int i = mx_ceil(a);
        bool up = v > 0 ? d > 0 : d < 0;
        float x = mx_step(i);
        if (up && x <= a * 1.00001f) x = mx_step(i + 1);
        if (!up) x = mx_step(i - 1);
        if (min < 0 && !up && a <= 1.00001e-6f) x = 0;
        v = v < 0 ? -x : x;
    }
    return v < min ? min : v > max ? max : v;
}

static void change_param(int d) {
    struct mx_formula *f = selected();
    struct mx_params *p = &math_cfg.params;
    switch (ui.param) {
    case SOURCE: f->source ^= 1; if (fft()) math_cfg.fft_source = f->source; break;
    case POST:
        do f->post = (uint8_t)cycle(f->post, d, MX_COUNT); while (!mx_formula_valid(*f));
        math_cfg.div[ui.lane] = M_AUTO;
        break;
    case FREQUENCY: p->cutoff = stepped(p->cutoff, d, ui.fine, 0.01f, 125e6f); break;
    case QUALITY: p->q = stepped(p->q, d, ui.fine, 0.1f, 100); break;
    case TAPS: p->taps = (uint8_t)limit(p->taps + 2 * d, 3, MX_TAPS); break;
    case GAIN: p->gain = stepped(p->gain, d, ui.fine, -1e5f, 1e5f); break;
    case BIAS: p->bias = stepped(p->bias, d, ui.fine, -1e6f, 1e6f); break;
    case DB_REF: p->reference = stepped(p->reference, d, ui.fine, 1e-9f, 1e6f); break;
    case SENSE: p->current_probe ^= 1; break;
    case OHMS: p->ohms = stepped(p->ohms, d, ui.fine, 1e-6f, 1e6f); break;
    case DESKEW:
        p->skew += d * (ui.fine ? 0.05f : 1.0f);
        if (p->skew > MX_SKEW) p->skew = MX_SKEW;
        if (p->skew < -MX_SKEW) p->skew = -MX_SKEW;
        break;
    case SLOT: p->ref = (uint8_t)cycle(p->ref, d, 4); break;
    case EVENT: p->event = (uint8_t)cycle(p->event, d, 4); break;
    case THRESHOLD:
        p->threshold += d * (ui.fine ? 0.04f : 0.2f) * (can_read() ? math_division(ui.lane) : 1);
        if (__builtin_fabsf(p->threshold) > 1e18f) p->threshold = d * 1e18f;
        break;
    }
    analysis_math_restart();
}

static int missing_channel(void) {
    if (fft()) return 0;
    struct scope_channel a;
    for (int k = 0; k < 2; ++k) {
        struct mx_formula f = math_cfg.expr[k];
        if (!f.op || f.op == MX_REF) continue;
        for (int ch = 1; ch <= 2; ++ch) {
            if (!mx_binary(f.op) && ch != f.source + 1) continue;
            scope_channel(ch, &a);
            if (!a.on) return ch;
        }
    }
    return 0;
}

static void change_op(int d, bool category) {
    int op = selected()->op;
    if (category) {
        int g = cycle(group(op), d, COUNT(categories));
        if (ui.lane && !g) g = cycle(g, d, COUNT(categories));
        op = groups[g];
    } else {
        int start = ui.lane ? MX_ADD : MX_FFT;
        op = start + cycle(op - start, d, MX_COUNT - start);
    }
    math_change_op(ui.lane, (unsigned)op);
    ui.page = M_PAGE_TRACE;
    analysis_math_restart();
}

static bool hit_at(const struct mx_lane *l, int x) {
    return x >= 0 && x < MX_COLS && (l->hits[x / 8] & (1U << (x % 8)));
}

static int current_event(const struct mx_lane *l) {
    return hit_at(l, ui.event_x) ? ui.event_x : l->stats.first;
}

static void go_event(int d) {
    if (!can_read()) return;
    const struct mx_lane *l = &DSP.lane[ui.lane];
    int x = current_event(l);
    if (x < 0) return;
    for (int i = 0; i < MX_COLS; ++i) {
        x = cycle(x, d, MX_COLS);
        if (hit_at(l, x)) { ui.event_x = (int16_t)x; return; }
    }
}

static void execute(bool full) {
    ui.edit = EDIT_NONE;
    switch (ui.action) {
    case LAYOUT:
        math_cfg.hide = (uint8_t)cycle(math_cfg.hide, 1, 4);
        analysis_math_restart();
        break;
    case SECOND:
        if (fft()) { ui.notice = "M2 needs time domain"; return; }
        if (dual()) { math_change_op(1, MX_OFF); ui.lane = 0; }
        else {
            math_change_op(1, MX_ABS);
            ui.lane = 1;
            ui.edit = EDIT_FUNCTION;
        }
        analysis_math_restart();
        break;
    case REFERENCE: case COMPARE:
        math_change_op(ui.lane, ui.action == REFERENCE ? MX_REF : MX_COMPARE);
        edit_params();
        analysis_math_restart();
        break;
    case SAVE: case SAVE_MATH:
        ui.edit = EDIT_CONFIRM;
        break;
    case ALIGN: case MATCH:
        if (!can_read() || !math_auto_align(ui.action == MATCH)) { ui.notice = "Stop with two similar inputs"; return; }
        if (ui.action == MATCH) math_change_op(ui.lane, MX_MATCH);
        ui.page = M_PAGE_ALIGN;
        analysis_math_restart();
        break;
    case FIND: ui.page = M_PAGE_SEARCH; ui.event_x = -1; break;
    case PINS: math_panel_pins(ui.lane ? MT_SECOND : MT_FIRST); break;
    case FULL:
        if (full) analysis_key(KEY_BACK);
        else analysis_math_open();
        break;
    case RESET:
        math_defaults();
        math_cfg.enabled = 1;
        math_panel_focus(0);
        analysis_math_restart();
        break;
    }
}

static bool editor_key(int key, bool full, int d) {
    if (!ui.edit) return false;
    if (ui.edit == EDIT_PINS) {
        if (key == KEY_BACK) {
            ui.edit = EDIT_NONE;
            ui.page = M_PAGE_TRACE;
            if (fft()) mf_ui_page(MF_PEAK);
        } else if (key >= KEY_UP && key <= KEY_RIGHT) {
            ui.target = (uint8_t)math_pin_step(fft(), ui.target, d, key == KEY_UP || key == KEY_DOWN);
        } else if (key >= KEY_F1 && key <= KEY_F4) {
            math_pin_assign(fft(), ui.target, key - KEY_F1);
        } else return key != KEY_PLAY;
        return true;
    }
    if (key == KEY_BACK) { ui.edit = EDIT_NONE; return true; }
    bool arrow = key >= KEY_UP && key <= KEY_RIGHT;
    bool horiz = key == KEY_LEFT || key == KEY_RIGHT;
    if (ui.edit == EDIT_PRESET) {
        if (arrow) ui.target ^= 1;
        else if (key >= KEY_F1 && key <= KEY_F4) apply_preset((unsigned)(key - KEY_F1));
    } else if (ui.edit == EDIT_CONFIRM) {
        if (key == KEY_F4) {
            if (ui.action == SAVE_MATH) {
                ui.notice = math_save_reference(ui.target, ui.lane);
                if (!ui.notice) ui.notice = "Reference saved";
            } else {
                enum ref_result r = res_record_may_read() ? refs_app_save(ui.target, selected()->source + 1) : REF_BUSY;
                ui.notice = r == REF_OK ? "Reference saved" : r == REF_BUSY ? "Busy - retry" : "Save failed";
            }
            ui.edit = EDIT_NONE;
        } else if (key == KEY_F1) ui.edit = EDIT_NONE;
        else if (arrow) ui.target = (uint8_t)cycle(ui.target, d, 4);
    } else if (ui.edit == EDIT_FUNCTION) {
        if (arrow) change_op(d, horiz);
        else if (key == KEY_F1 || key == KEY_F2) change_op(key == KEY_F1 ? -1 : 1, true);
        else if (key == KEY_F3) math_panel_presets();
        else if (key == KEY_F4) ui.edit = EDIT_NONE;
    } else if (ui.edit == EDIT_PARAMETER) {
        if (horiz) change_param(d);
        else if (arrow) next_param(d);
        else if (key == KEY_F1 || key == KEY_F2) next_param(key == KEY_F1 ? -1 : 1);
        else if (key == KEY_F3) ui.fine = !ui.fine;
        else if (key == KEY_F4) ui.edit = EDIT_NONE;
    } else {
        if (arrow || key == KEY_F1 || key == KEY_F2)
            ui.action = (uint8_t)cycle(ui.action, arrow ? d : key == KEY_F1 ? -1 : 1, ACTION_COUNT);
        else if (key == KEY_F3) ui.edit = EDIT_NONE;
        else if (key == KEY_F4) execute(full);
    }
    return arrow || (key >= KEY_F1 && key <= KEY_F4);
}

SLOW bool math_panel_key(int key, unsigned repeat, bool full) {
    int d = key == KEY_LEFT || key == KEY_UP ? -1 : 1;
    int step = (int)sk_step(repeat);
    ui.notice = NULL;
    ui.dirty = true;
    if (editor_key(key, full, d)) return true;
    if (key == KEY_F4) {
        int id = pin_start();
        if (id) { math_panel_pins(id); return true; }
    }
    if (fft()) {
        if (key == KEY_F4 && !mf_ui_editing()) { ui.edit = EDIT_FUNCTION; return true; }
        return mf_ui_key(key, repeat, full);
    }
    if (key == KEY_CH12 && full && dual()) { math_panel_focus(!ui.lane); return true; }
    if (key == KEY_BACK) {
        if (ui.page) ui.page = M_PAGE_TRACE;
        else math_panel_leave();
        return true;
    }
    if (key == KEY_F1) { ui.edit = EDIT_FUNCTION; return true; }
    if (key == KEY_F2) {
        int missing = missing_channel();
        if (missing) {
            if (!scope_set_display(missing, true)) ui.notice = "Run to enable input";
            else analysis_math_restart();
        } else edit_params();
        return true;
    }
    if (key == KEY_F3 || key == KEY_MEASURE) {
        if (ui.page == M_PAGE_ALIGN) { ui.page = M_PAGE_TRACE; return true; }
        int count = selected()->op == MX_POWER ? 6 : mx_binary(selected()->op) ? 5 : 4;
        ui.page = (uint8_t)cycle(ui.page, 1, count);
        if (ui.page == M_PAGE_POWER && selected()->op != MX_POWER) ui.page = M_PAGE_ALIGN;
        if (ui.page == M_PAGE_SEARCH) ui.event_x = -1;
        return true;
    }
    if (key == KEY_F4) { math_panel_tools(); return true; }
    if (key == KEY_AUTO) {
        if (can_read()) math_autoscale(ui.lane);
        else math_cfg.div[ui.lane] = M_AUTO;
        return true;
    }
    if (key == KEY_PLAY && full) {
        struct scope_info si;
        scope_info(&si);
        scope_run(!si.running);
        analysis_math_restart();
        return true;
    }
    if (key < KEY_UP || key > KEY_RIGHT) return false;
    bool horizontal = key == KEY_LEFT || key == KEY_RIGHT;
    if (ui.page == M_PAGE_CURSORS) {
        if (!horizontal) ui.cursor ^= 1;
        else ui.x[ui.cursor] = (int16_t)limit(ui.x[ui.cursor] + d * step, 0, MX_COLS - 1);
    } else if (ui.page == M_PAGE_SEARCH) {
        if (horizontal) go_event(d);
        else { ui.param = THRESHOLD; ui.fine = false; change_param(-d); }
    } else if (horizontal) {
        if (!repeat || repeat % 3 == 0) {
            int i = can_read() ? mx_ceil(math_division(ui.lane)) : 0;
            math_cfg.div[ui.lane] = (int8_t)limit(i + d, -36, 54);
        }
    } else {
        int8_t *pos = &math_cfg.position[ui.lane];
        *pos = (int8_t)limit(*pos - d * step, -100, 100);
    }
    return true;
}

static void card_labels(ui_key_t k[4], bool full) {
    unsigned c = colour(ui.lane);
    if (ui.edit == EDIT_PRESET) {
        for (int i = 0; i < 4; ++i) {
            const char *title = mx_binary(presets[ui.target][i].op) ? "CH1, CH2" : source();
            k[i] = (ui_key_t){title, presets[ui.target][i].name, c, true};
        }
        return;
    }
    if (ui.edit) {
        bool mode = ui.edit == EDIT_FUNCTION, tools = ui.edit == EDIT_TOOLS;
        k[0] = (ui_key_t){mode ? "Group" : "Item", "Previous", c, true};
        k[1] = (ui_key_t){mode ? "Group" : "Item", "Next", c, true};
        k[2] = (ui_key_t){mode ? "Edit" : tools ? "Tools" : "Step",
            mode ? "Preset" : tools ? "Cancel" : ui.fine ? "Fine" : "Coarse", UI_TEXT, true};
        k[3] = (ui_key_t){tools ? "Action" : "Trace", tools ? "Apply" : "Done", UI_GREEN, true};
        if (ui.edit == EDIT_CONFIRM) {
            k[0] = (ui_key_t){"Back", "Cancel", UI_TEXT, true};
            k[1] = ui.action == SAVE_MATH ? (ui_key_t){"Trace", ui.lane ? "M2" : "M1", c, true} :
                (ui_key_t){"Input", source(), selected()->source ? UI_CH2 : UI_CH1, true};
            k[2] = (ui_key_t){"To", slots[ui.target], c, true};
            k[3] = (ui_key_t){"Confirm", "Save", refs_valid(ui.target) ? UI_RED : UI_GREEN, true};
        }
        return;
    }
    if (fft()) { mf_ui_keys(k); return; }
    int ch = full ? 0 : missing_channel();
    k[0] = (ui_key_t){ui.lane ? "M2 Func" : dual() ? "M1 Func" : "M Func", op_name(selected()->op), c, true};
    k[1] = (ui_key_t){ch ? "Enable" : "Edit", ch ? (ch == 1 ? "CH1" : "CH2") : "Params", ch ? UI_ACCENT : c, true};
    k[2] = (ui_key_t){"View", pages[ui.page], c, true};
    k[3] = (ui_key_t){"Tools", "More", UI_TEXT, true};
}

static int keys(ui_key_t k[4], bool full) {
    int selection = 0;
    if (ui.edit == EDIT_PINS) selection = math_pin_cards(fft(), ui.target, k);
    else {
        card_labels(k, full);
        if (!ui.edit && pin_start()) k[3] = (ui_key_t){"Scope", "Pin readings", UI_GREEN, true};
        if (!full && ui.edit != EDIT_PRESET) {
            if (fft() && !ui.edit) selection = mf_ui_selection();
            else if (ui.edit == EDIT_TOOLS || ui.edit == EDIT_CONFIRM) selection = 4;
            else if (ui.edit == EDIT_PARAMETER) selection = 2;
            else selection = ui.page && !ui.edit ? 3 : 1;
        }
    }
    for (int i = 0; i < 4; ++i) {
        k[i].title = ui_math_tr(k[i].title);
        k[i].value = ui_math_tr(k[i].value);
    }
    return selection;
}

void math_panel_cards(ui_scope_view_t *v) {
    ui_key_t k[4];
    v->key_sel = (uint8_t)keys(k, false);
    v->cards = true;
    for (int i = 0; i < 4; ++i) {
        v->key_title[i] = k[i].title;
        size_t n = strlen(k[i].value);
        if (n >= sizeof v->key_value[i]) n = sizeof v->key_value[i] - 1;
        memcpy(v->key_value[i], k[i].value, n);
        v->key_value[i][n] = 0;
        v->key_colour[i] = k[i].colour;
    }
    v->readouts = v->cursors = false;
    v->meter.mode = NULL;
}

const char *math_readout(char *out, float v, const char *u) {
    if (!OK(v)) return "--";
    float a = __builtin_fabsf(v);
    // A fractional PF, correlation or effective bit count reads as a
    // decimal. Engineering prefixes would turn 0.92 into a misleading 920m.
    bool scalar = !*u || *u == '%' || *u == 'x' || *u == 'd' || *u == 'b' || *u == 'S';
    if (!scalar && (!a || (a >= 1e-12f && a < 9.9995e11f))) return ui_fmt_si_short(out, v, u);
    int power = 0;
    if (a && (a < 0.0001f || a >= 1e7f)) {
        while (a && a < 1) { a *= 10; --power; }
        while (a >= 10) { a *= 0.1f; ++power; }
    }
    int decimals = a < 1 ? 4 : a < 10 ? 3 : a < 100 ? 2 : a < 1000 ? 1 : 0;
    static const int factors[] = {1, 10, 100, 1000, 10000};
    int n = (int)(a * factors[decimals] + 0.5f);
    while (decimals && n % 10 == 0) { n /= 10; --decimals; }
    ui_fmt_fixed(out, v < 0 ? -n : n, (uint8_t)decimals);
    if (power) {
        strcat(out, "e");
        ui_fmt_fixed(out + strlen(out), power, 0);
    }
    return strcat(out, u);
}

static const char *parameter_value(char *s) {
    const struct mx_params *p = &math_cfg.params;
    switch (ui.param) {
    case SOURCE: return source();
    case POST: return op_name(selected()->post);
    case FREQUENCY: return ui_fmt_si_short(s, p->cutoff, "Hz");
    case QUALITY: return math_readout(s, p->q, "");
    case TAPS: return ui_fmt_fixed(s, p->taps, 0);
    case GAIN: return math_readout(s, p->gain, "x");
    case BIAS: return ui_fmt_si_short(s, p->bias, "V");
    case DB_REF: return ui_fmt_si_short(s, p->reference, "V");
    case SENSE: return p->current_probe ? "Probe" : "Shunt";
    case OHMS: return ui_fmt_si_short(s, p->ohms, p->current_probe ? "V/A" : "ohm");
    case DESKEW: return ui_fmt_fixed(s, (int)(p->skew * 100 + (p->skew < 0 ? -0.5f : 0.5f)), 2);
    case SLOT: return slots[p->ref];
    case EVENT: return events[p->event];
    case THRESHOLD: return math_readout(s, p->threshold, unit(ui.lane));
    default: return "";
    }
}

int math_overlay_text(int x, int y, const char *s, uint8_t colour) {
    const char *label = ui_math_tr(s);
    if (gfx_rows_visible(y - 1, UI_STRIP_H))
        gfx_fill(x - 1, y - 1, gfx_text_width(label, &font_small) + 3, UI_STRIP_H, UI_BLACK);
    return gfx_text(x, y, label, &font_small, colour);
}

static int tell(int x, int y, const char *s, int c) { return math_overlay_text(x, y, s, c) + 4; }

static void edit_strip(void) {
    char text[28];
    int y = UI_KEYS_Y - 18;
    const char *name = NULL, *value = NULL, *hint = NULL;
    if (ui.notice) { name = ui.notice; value = hint = ""; }
    else if (ui.edit == EDIT_PRESET) {
        name = ui.lane ? "M2" : "M1";
        value = ui.target ? "Preset 2/2" : "Preset 1/2";
        hint = "< / > change";
    }
    else if (ui.edit == EDIT_FUNCTION) {
        name = categories[group(selected()->op)];
        value = op_name(selected()->op);
        hint = "Up/Dn select";
    } else if (ui.edit == EDIT_PARAMETER) {
        name = parameters[ui.param]; value = parameter_value(text);
        hint = ui.param == DESKEW ? "samples" : "< / > change";
    } else if (ui.edit == EDIT_TOOLS) {
        name = actions[ui.action];
        value = ui.action == LAYOUT ? layouts[cycle(math_cfg.hide, 1, 4)] :
                ui.action == SECOND ? (dual() ? "Remove M2" : "Add M2") :
                ui.action == COMPARE || ui.action == REFERENCE ? slots[math_cfg.params.ref] :
                ui.action == SAVE || ui.action == SAVE_MATH ? slots[ui.target] : "";
        hint = "Up/Dn select";
    } else if (ui.edit == EDIT_CONFIRM) {
        bool used = refs_valid(ui.target);
        name = used ? "Overwrite reference?" : actions[ui.action];
        value = slots[ui.target];
        if (used) {
            strcpy(text, value);
            strcat(text, "  ");
            strcat(text, refs_app_origin(ui.target));
            value = text;
        }
        hint = "< / > slot";
    }
    if (!name) return;
    gfx_fill(5, y, 310, 18, UI_PANEL);
    gfx_fill(5, y, 3, 18, colour(ui.lane));
    if (ui.notice) {
        gfx_text_box(13, y + 1, 294, 16, ui_math_tr(name), &font_small, UI_ACCENT, GFX_LEFT);
        return;
    }
    const char *title = ui_math_tr(name);
    int edge = limit(19 + gfx_text_width(title, &font_small), 108, 161);
    gfx_text_box(13, y + 1, edge - 15, 16, title, &font_small, UI_TEXT, GFX_LEFT);
    gfx_text_box(edge, y + 1, 222 - edge, 16, ui_math_tr(value), &font_small, colour(ui.lane), GFX_CENTRE);
    gfx_text_box(222, y + 1, 88, 16, ui_math_tr(hint), &font_small, UI_MUTED, GFX_RIGHT);
}

static int pixel(float v, int y0, float gain) {
    float offset = v * gain;
    return y0 - (offset > 500 ? 500 : offset < -500 ? -500 : (int)(offset + (offset < 0 ? -0.5f : 0.5f)));
}

enum curve_style { CURVE_NORMAL, CURVE_SINGLE, CURVE_CROWDED, CURVE_FULL };

static void curve(int k, bool physical, int center, int scale, enum curve_style style) {
    bool have = false;
    int last_top = 0, last_bottom = 0, pos = physical ? 0 : math_cfg.position[k];
    float gain = physical ? (float)scale / 25 : scale / math_division(k);
    int y0 = center - pos, ink = physical ? k ? UI_CH2 : UI_CH1 : colour(k);
    // Only stock needs a colour-run budget. Make the same decision for
    // all five bands and keep extrema at their original x positions.
    int traces = 1 + dual() + (math_cfg.hide >= M_ONLY1);
    bool pinned = !ui.focus && math_pin_height(false);
    int budget = (style == CURVE_CROWDED ? 600 : style == CURVE_SINGLE ? 1300 : ui.page == M_PAGE_POWER ? 1250 :
                  pinned ? 1050 : ui.page ? 1650 : 2250) / traces;
    float cost = (physical ? (float)DATA.physical_cost : DATA.draw_cost[k]) * gain;
    bool dense = style != CURVE_FULL && cost > budget;
    int group = style == CURVE_CROWDED ? 4 * traces : pinned ? 2 * traces :
                traces == 3 && ui.page ? 3 : traces > 1 || ui.page ? 2 : 1;
    int min_x = 0, max_x = 0;
    float minimum = 0, maximum = 0;
    for (int i = 0; i < MX_COLS; ++i) {
        float lo, hi;
        if (physical) {
            lo = DATA.channels[k][i].low;
            hi = DATA.channels[k][i].high;
        } else {
            lo = DSP.lane[k].span[i].lo;
            hi = DSP.lane[k].span[i].hi;
        }
        int x = UI_TRACE_X0 + i;
        if (dense && style != CURVE_SINGLE) {
            if (hi >= lo) {
                if (!have || lo < minimum) { minimum = lo; min_x = x; }
                if (!have || hi > maximum) { maximum = hi; max_x = x; }
                have = true;
            }
            if (have && ((i + 1) % group == 0 || i + 1 == MX_COLS)) {
                gfx_pixel(min_x, pixel(minimum, y0, gain), ink);
                gfx_pixel(max_x, pixel(maximum, y0, gain), ink);
                have = false;
            }
            continue;
        }
        if (hi < lo) { have = false; continue; }
        int top = pixel(hi, y0, gain), bottom = pixel(lo, y0, gain);
        int from = top, to = bottom;
        if (have) {
            if (last_bottom < top) from = last_bottom + 1;
            else if (last_top > bottom) to = last_top - 1;
        }
        // On a lone math overlay keep every column at the original x.
        // Spend up to four pixels per column on steep traces, preserving
        // both extrema, instead of reducing a smooth period to sparse dots.
        if (dense && to - from >= 4) {
            gfx_pixel(x, top, ink);
            gfx_pixel(x, bottom, ink);
            if (to - from <= 24) {
                gfx_pixel(x, from + (to - from) / 3, ink);
                gfx_pixel(x, to - (to - from) / 3, ink);
            }
        } else gfx_vline(x, from, to - from + 1, ink);
        last_top = top;
        last_bottom = bottom;
        have = true;
    }
}

static void cell(int x, int y, const char *label, float value, const char *u) {
    char text[28];
    ui_scope_readout(x, y - 1, ui_math_readout_label(label), math_readout(text, value, u), colour(ui.lane));
}

static void markers(int k) {
    int left = ui.x[0], right = ui.x[1];
    const char *u = unit(k);
    struct mx_lane *l = &DSP.lane[k];
    int y = UI_KEYS_Y - 31;
    int guide = dual() ? 51 : 36;
    if (ui.page == M_PAGE_TRACE || ui.edit || ui.notice) return;
    if (ui.page == M_PAGE_CURSORS || ui.page == M_PAGE_SEARCH) {
        bool search = ui.page == M_PAGE_SEARCH;
        if (search) left = current_event(l);
        int count = search ? (left >= 0) : 2;
        bool together = count == 2 && __builtin_abs(left - right) < 21;
        for (int i = 0; i < count; ++i) {
            int x = UI_TRACE_X0 + (i ? right : left), c = i == ui.cursor || count == 1 ? UI_PINK : UI_TEXT;
            if (i && left == right) continue;
            if (together && left == right) c = UI_PINK;
            for (int row = guide + 15; row < y - 2; row += 3) gfx_pixel(x, row, c);
        }
        int at = limit(UI_TRACE_X0 + (left + right) / 2 - 14, 10, 280);
        for (int i = 0; i < count; ++i) {
            int x = together ? at + 15 * (i ^ (left > right)) : limit(UI_TRACE_X0 + (i ? right : left) - 6, 10, 295);
            ui_tag(x, guide + 3, 13, i ? "B" : "A", &font_small, i == ui.cursor || search ? UI_PINK : UI_TEXT, UI_BLACK);
        }
    }
    if (ui.page == M_PAGE_CURSORS) {
        float t = (float)(right - left) * DATA.seconds;
        cell(13, y, "dT", t, "s");
        cell(164, y, "1/dT", t != 0 ? 1 / __builtin_fabsf(t) : __builtin_nanf(""), "Hz");
        cell(13, y + 15, "dY", math_value(k, right) - math_value(k, left), u);
        cell(164, y + 15, ui.cursor ? "B" : "A", math_value(k, ui.x[ui.cursor]), u);
    } else if (ui.page == M_PAGE_SEARCH) {
        cell(13, y, events[math_cfg.params.event], math_cfg.params.threshold, u);
        cell(164, y, "Matches", (float)l->stats.events, "");
        if (left < 0) tell(13, y + 15, "No match in view", UI_ACCENT);
        else {
            cell(13, y + 15, "At", DATA.origin + DATA.seconds * left, "s");
            tell(164, y + 15, "< Prev    Next >", UI_MUTED);
        }
        for (int x = 0; x < MX_COLS; ++x)
            if (l->hits[x / 8] & (1U << (x % 8))) gfx_vline(UI_TRACE_X0 + x, guide, 3, UI_ACCENT);
    } else if (ui.page == M_PAGE_POWER) {
        struct mx_power *p = &DSP.power;
        cell(13, y, "P", p->watts, "W"); cell(164, y, "S", p->va, "VA");
        cell(13, y + 15, "PF", p->pf, ""); cell(164, y + 15, "Energy", p->energy, "J");
        cell(13, y - 45, "E/cyc", p->cycle_energy, "J");
        cell(13, y - 30, "Vrms", p->vrms, "V"); cell(164, y - 30, "Irms", p->irms, "A");
        cell(13, y - 15, "Phase", p->phase, "deg"); cell(164, y - 15, "Delay", p->delay, "s");
    } else if (ui.page == M_PAGE_ALIGN) {
        if (!DATA.aligned) { tell(13, y + 7, "Stop with two similar inputs", UI_ACCENT); return; }
        cell(13, y, "Lag", DATA.align.samples / DATA.rate, "s"); cell(164, y, "Corr", DATA.align.correlation, "");
        cell(13, y + 15, "Edge", DATA.align.edge / DATA.rate, "s"); cell(164, y + 15, "Shift", math_cfg.params.skew, "Sa");
    } else {
        struct mx_stats *s = &l->stats;
        if (selected()->op == MX_AVG || selected()->op == MX_ENV) {
            tell(13, y - 15, "Latest acquisition", UI_MUTED);
        }
        cell(13, y, "Pk-Pk", s->n ? s->max - s->min : __builtin_nanf(""), u); cell(164, y, "RMS", s->rms, u);
        cell(13, y + 15, "Mean", __builtin_fabsf(s->mean) < s->rms * 1e-6f ? 0 : s->mean, u); cell(164, y + 15, "Freq", s->hz, "Hz");
    }
}

static void legend(int k, int y, bool ready, const char *error, bool compact) {
    const struct mx_formula f = math_cfg.expr[k];
    const struct mx_stats *s = &DSP.lane[k].stats;
    uint8_t c = colour(k);
    if (dual() && ui.focus && ui.lane == k) {
        gfx_fill(3, y + 4, 3, 7, c);
        gfx_fill(6, y + 5, 2, 5, c);
        gfx_vline(8, y + 6, 3, c);
    }
    int x = ui_tag(12, y + 1, 14, k ? "M2" : dual() ? "M1" : "M", &font_small, c, UI_BLACK) + 3;
    if (f.post) {
        x = tell(x, y + 2, op_name(f.post), c);
        x = tell(x - 3, y + 2, "(", UI_MUTED);
    }
    x = tell(x, y + 2, op_name(f.op), c);
    if (f.op == MX_REF || f.op == MX_COMPARE || f.op == MX_REFDIV) {
        x = tell(x, y + 2, slots[math_cfg.params.ref], UI_TEXT);
        if (f.op != MX_REF) x = tell(x, y + 2, f.source ? "CH2" : "CH1", f.source ? UI_CH2 : UI_CH1);
    }
    else if (f.op != MX_ADD && f.op != MX_SUB && f.op != MX_RSUB && f.op != MX_POWER && f.op != MX_IMPEDANCE && f.op != MX_MATCH)
        x = tell(x, y + 2, f.source ? "CH2" : "CH1", f.source ? UI_CH2 : UI_CH1);
    if (f.post) x = tell(x - 3, y + 2, ")", UI_MUTED);
    if (!ready || error) { tell(x, y + 2, error ? error : "Waiting", UI_ACCENT); return; }
    if (s->flags & MX_NYQUIST) { tell(x, y + 2, "Cutoff >= Fs/2", UI_ACCENT); return; }
    if (s->flags & MX_EMPTY) { tell(x, y + 2, "No valid samples", UI_ACCENT); return; }
    char text[28];
    x = tell(x + 2, y + 2, math_readout(text, math_division(k), unit(k)), UI_TEXT);
    x = tell(x - 3, y + 2, "/div", UI_MUTED);
    if (s->flags & MX_CLIP) tell(x, y + 2, "CLIP", UI_RED);
    else if (s->flags & (MX_DOMAIN | MX_GAP)) tell(x, y + 2, "GAP", UI_ACCENT);
    else if (f.op == MX_COMPARE || f.op == MX_REFDIV || f.op == MX_REF) tell(x, y + 2, "~ column", UI_MUTED);
    else if (f.op == MX_POWER || f.op == MX_IMPEDANCE)
        tell(x, y + 2, compact ? "Common GND" : "CH1 V  CH2 I  Common GND", UI_ACCENT);
    else if ((f.op >= MX_LP && f.op <= MX_NOTCH) || (f.post >= MX_LP && f.post <= MX_NOTCH))
        tell(x, y + 2, ui_fmt_si_short(text, math_cfg.params.cutoff, "Hz"), c);
    else if (ui.focus && ui.lane == k && !ui.edit && !ui.page) tell(x, y + 2, "< Scale >", UI_MUTED);
}

static void draw_time(const char *error, bool ready, bool full, int count, int bottom, bool cursors, bool pixel_frame);

void math_panel_draw(const char *error, bool ready, bool full, int bottom, bool cursors, bool pixel_frame) {
    int count = dual() ? 2 : 1;
    bool pins = ui.edit == EDIT_PINS;
    if (fft()) {
        mf_ui_draw(error, ready, full, ui.edit != EDIT_NONE, pins ? UI_KEYS_Y - 34 : bottom, cursors, pixel_frame);
        if (ui.edit && !pins) edit_strip();
    } else {
        draw_time(error, ready, full, count, bottom, cursors, pixel_frame);
    }
    if (pins) math_pin_preview(fft(), ui.target, ready && !error);
    if (full) {
        gfx_text(10, 3, "MATH", &font_small, UI_VIOLET);
        gfx_text(168, 3, ui_math_tr("Back to scope"), &font_small, UI_MUTED);
        ui_key_t k[4];
        int selection = keys(k, true);
        ui_softkeys(k, UI_KEYS_Y, UI_KEYS_H, selection - 1);
    }
}

static void draw_time(const char *error, bool ready, bool full, int count, int bottom, bool cursors, bool pixel_frame) {
    // Fit the entire eight-division trace above the readout. In an
    // overlay the grid and the two physical traces belong to the FPGA.
    int center = UI_SCOPE_CY, scale = 25;
    bool separate = full || math_cfg.hide;
    bool show_pins = !ui.page && !ui.edit && !ui.notice && ready && !error && math_pin_height(false);
    if (separate && (ui.focus || full || show_pins)) {
        int top = UI_GRID_Y + 15 * count;
        int end = bottom - (show_pins ? math_pin_height(false) : ui.edit == EDIT_PINS ? 34 :
                            ui.edit || ui.notice ? 18 : ui.page == M_PAGE_POWER ? 78 : ui.page ? 33 : 0);
        if (!ui.edit && ui.page == M_PAGE_STATS && (selected()->op == MX_AVG || selected()->op == MX_ENV)) end -= 15;
        scale = (end - top - 2) / 8;
        center = (top + end) / 2;
    }
    if (separate) {
        gfx_fill(0, UI_GRID_Y, GFX_W, UI_GRID_H, UI_BLACK);
        // On stock keep just the ticks and bounds. A complete pixel store
        // can also show the divisions throughout the rescaled math pane.
        if (pixel_frame) {
            for (int i = -3; i <= 3; ++i) gfx_hdots(10, center + i * scale, 301, 5, UI_FRAME);
            for (int x = 10; x <= 310; x += 25)
                for (int j = -8; j <= 8; ++j) gfx_pixel(x, center + j * scale / 2, UI_FRAME);
        }
        for (int x = 10; x <= 310; x += 25) gfx_vline(x, center - 3, 7, UI_FRAME);
        for (int i = -4; i <= 4; ++i) gfx_hline(157, center + i * scale, 7, UI_FRAME);
        for (int side = -1; side <= 1; side += 2) {
            int edge = center + side * 4 * scale;
            gfx_hline(10, edge, 301, UI_FRAME);
            gfx_vline(10, edge - (side > 0 ? 5 : 0), 6, UI_FRAME);
            gfx_vline(310, edge - (side > 0 ? 5 : 0), 6, UI_FRAME);
        }
    }
    if (!error && ready) {
        gfx_rect_t was = gfx_clip_get();
        gfx_clip(0, UI_GRID_Y, GFX_W, UI_GRID_H);
        // A meter or channel row below a pair of cursors leaves stock less
        // room for line segments. Never thin a validated full pixel frame.
        enum curve_style style = CURVE_NORMAL;
        if (pixel_frame) style = CURVE_FULL;
        else if (show_pins && cursors && bottom < UI_KEYS_Y - 1 - 2 * UI_STRIP_H) style = CURVE_CROWDED;
        else if (show_pins && !separate && count == 1 && !cursors && bottom >= UI_KEYS_Y - 1 - UI_STRIP_H)
            style = CURVE_SINGLE;
        for (int k = 0; k < 2; ++k) if (DATA.show[k]) {
            curve(k, true, center, scale, style);
            int zero = pixel(DATA.ground, center, (float)scale / 25);
            ui_tag(0, zero - 6, 13, k ? "2" : "1", &font_small, k ? UI_CH2 : UI_CH1, UI_BLACK);
        }
        for (int k = 0; k < count; ++k) curve(k, false, center, scale, style);
        // One tab at a shared ground. Keep the selected lane identifiable
        // without shifting a marker away from its actual zero.
        int x = math_cfg.hide >= M_ONLY1 ? 14 : full || math_cfg.hide == M_SOLO ? 0 : 10;
        for (int k = 0; k < count; ++k) {
            bool close = count == 2 && __builtin_abs(math_cfg.position[0] - math_cfg.position[1]) < 14;
            if (close && k != ui.lane) continue;
            const char *tag = count == 1 ? "M" : close && !ui.focus ? "M1+2" : k ? "M2" : "M1";
            ui_tag(x, center - math_cfg.position[k] - 6, 13, tag, &font_small, colour(k), UI_BLACK);
        }
        gfx_clip_set(was);
    }
    for (int k = 0; k < count; ++k) legend(k, UI_GRID_Y + k * 15, ready, error, cursors && !pixel_frame);
    if (show_pins) math_pin_draw(false, bottom);
    if (ui.focus || full) {
        if (ready && !error) markers(ui.lane);
        edit_strip();
    }
}
