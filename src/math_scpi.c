#include "math_scpi.h"
#include "math_fft_ui.h"
#include "math_panel.h"
#include "modes.h"
#include "res.h"
#include "refs_app.h"
#include "scope_ui.h"
#include "scope_workspace.h"
#include "ui/menu_scope.h"
#include <string.h>

#define T scope_work.math
#define W scope_work.spectrum
#define BAD __builtin_nanf("")
#define OK(x) __builtin_isfinite(x)
enum { RANGE = -222, BUSY = -221, NO_DATA = -230 };

#define MX_TOKEN(k, s) #k,
static const char *const operations[] = { MX_OPERATIONS(MX_TOKEN) NULL };
#undef MX_TOKEN

static bool fft(void) { return math_cfg.expr[0].op == MX_FFT; }
static bool ready(void) {
    return modes_current() == MODE_SCOPE && math_cfg.enabled && analysis_math_ready() && !scope_ui_busy();
}

static void comma(scpi_out_t *out) { scpi_out_str(out, ","); }
static void numbers(scpi_out_t *out, const float *values, unsigned count) {
    for (unsigned i = 0; i < count; ++i) {
        if (i) comma(out);
        scpi_out_sci(out, (double)values[i], 7);
    }
}

static void ints(scpi_out_t *out, const int *values, unsigned count) {
    for (unsigned i = 0; i < count; ++i) {
        if (i) comma(out);
        scpi_out_int(out, values[i]);
    }
}

static bool token(const char **p, char s[32]) {
    if (!scpi_param_next(p, s, 32) || !*s) return false;
    return true;
}

static bool integer(const char **p, int lo, int hi, int *v) {
    char s[32];
    long n;
    if (!token(p, s) || !scpi_param_long(s, &n) || n < lo || n > hi) return false;
    *v = (int)n;
    return true;
}

static bool read_scalar(const char **p, float *v) {
    char s[32];
    double n;
    if (!token(p, s) || !scpi_param_number(s, &n, NULL) || !__builtin_isfinite(n) ||
        n < -1.001e18 || n > 1.001e18) return false;
    *v = (float)n;
    return true;
}

static bool operation(const char **p, uint8_t *op) {
    char s[32];
    if (!token(p, s)) return false;
    int n = scpi_param_choice(s, operations);
    if (n < 0) return false;
    *op = (uint8_t)n;
    return true;
}

static bool params(const char **p, struct mx_params *v) {
    int taps, event, ref, probe;
    if (!read_scalar(p, &v->gain) || !read_scalar(p, &v->bias) || !read_scalar(p, &v->reference) ||
        !read_scalar(p, &v->cutoff) || !read_scalar(p, &v->q) || !read_scalar(p, &v->ohms) ||
        !read_scalar(p, &v->skew) || !read_scalar(p, &v->threshold) ||
        !integer(p, 3, MX_TAPS, &taps) || !integer(p, 0, MX_BELOW, &event) ||
        !integer(p, 1, 4, &ref) || !integer(p, 0, 1, &probe)) return false;
    v->taps = (uint8_t)taps;
    v->event = (uint8_t)event;
    v->ref = (uint8_t)(ref - 1);
    v->current_probe = (uint8_t)probe;
    return true;
}

static bool setup(const char **p, struct math_setup *v) {
    int n, win, src, unit, mode, layout, shift, scale, track;
    if (!integer(p, 512, 4096, &n) || (n & (n - 1)) || !integer(p, 0, 4, &win) ||
        !integer(p, 1, 3, &src) || !integer(p, 0, 3, &unit) || !integer(p, 0, 4, &mode) ||
        !integer(p, 0, 2, &layout) || !integer(p, -32768, 32767, &shift) ||
        !integer(p, 0, 4, &scale) || !integer(p, 0, 1, &track)) return false;
    if (n != (512 << v->fft_len)) { v->fft_zoom = 0; v->fft_center = 0; }
    v->fft_len = (uint8_t)(n == 512 ? 0 : n == 1024 ? 1 : n == 2048 ? 2 : 3);
    v->window = (uint8_t)win;
    v->fft_source = (uint8_t)(src - 1);
    v->fft_unit = (uint8_t)unit;
    v->fft_run = (uint8_t)mode;
    v->fft_layout = (uint8_t)layout;
    v->fft_shift = (int16_t)shift;
    v->fft_scale = (uint8_t)scale;
    v->fft_track = (uint8_t)track;
    if (v->expr[0].op == MX_FFT) v->expr[0].source = src == 2;
    return true;
}

static int set_range(const char *p) {
    float center, span;
    if (!read_scalar(&p, &center) || !read_scalar(&p, &span) || *p) return RANGE;
    if (!ready() || !fft()) return NO_DATA;
    if (center < 0 || center > W.rate * 0.5f || span <= 0 || span > W.rate * 0.5f) return RANGE;
    int zoom = 0;
    float width = W.rate * 0.5f;
    while (zoom < 7 && width * 0.75f > span && (W.n >> (zoom + 1)) > 8) { ++zoom; width *= 0.5f; }
    math_cfg.fft_zoom = (uint8_t)zoom;
    int bin = (int)(center * W.n / W.rate + 0.5f);
    math_cfg.fft_center = (uint16_t)(bin ? bin : 1);
    mf_ui_range_changed();
    scope_ui_redraw();
    return SCPI_OK;
}

static int set_markers(const char *p) {
    if (!ready()) return NO_DATA;
    int a, b, hi = fft() ? W.n / 2 - 1 : MX_COLS - 1;
    if (!integer(&p, 0, hi, &a) || !integer(&p, 0, hi, &b) || *p) return RANGE;
    if (fft()) {
        W.marker[0] = (uint16_t)a;
        W.marker[1] = (uint16_t)b;
        math_cfg.fft_track = 0;
    } else math_panel_set_markers(a, b);
    scope_ui_redraw();
    return SCPI_OK;
}

int math_set(const scpi_req_t *req) {
    if (modes_current() != MODE_SCOPE || scope_ui_busy() || scope_ui_setting(UI_DEC_PROTO) ||
        (analysis_active() && !analysis_math_visible())) return BUSY;
    int k = req->nsuffix ? req->suffix[0] - 1 : 0;
    if ((unsigned)k > 1) return RANGE;
    const char *p = req->params;
    if (*p && (p[strlen(p) - 1] == ',' || strchr(p, '"') || strchr(p, 39))) return SCPI_ERR_DATA_TYPE;
    struct math_setup next = math_cfg;
    bool restart = true;
    int a, b;
    switch ((enum math_request)(uintptr_t)req->ctx) {
    case MQ_EXPR: {
        struct mx_formula f = {0};
        if (!operation(&p, &f.op) || !operation(&p, &f.post) || !integer(&p, 1, 2, &a)) return RANGE;
        f.source = (uint8_t)(a - 1);
        if (!mx_formula_valid(f) || (k && f.op == MX_FFT)) return RANGE;
        if (!k) next.enabled = f.op != MX_OFF;
        if (!k && !f.op) break;
        if (memcmp(&next.expr[k], &f, sizeof f)) {
            next.div[k] = M_AUTO;
            next.position[k] = 0;
        }
        next.expr[k] = f;
        if (f.op == MX_FFT) next.fft_source = f.source;
        break;
    }
    case MQ_VIEW:
        if (!integer(&p, -100, 100, &a) || !integer(&p, -36, M_FOLLOW, &b)) return RANGE;
        next.position[k] = (int8_t)a;
        next.div[k] = (int8_t)b;
        restart = b == M_AUTO || b == M_FOLLOW;
        break;
    case MQ_DISPLAY:
        if (!integer(&p, 0, 1, &a) || !integer(&p, 0, M_ONLY2, &b)) return RANGE;
        next.enabled = (uint8_t)a;
        next.hide = (uint8_t)b;
        break;
    case MQ_PARAM:
        if (!params(&p, &next.params)) return RANGE;
        break;
    case MQ_SETUP:
        if (!setup(&p, &next)) return RANGE;
        restart = next.fft_len != math_cfg.fft_len || next.window != math_cfg.window ||
                  next.fft_source != math_cfg.fft_source || next.fft_run != math_cfg.fft_run ||
                  next.fft_shift != math_cfg.fft_shift;
        break;
    case MQ_PAGE:
        if (!math_cfg.enabled || !integer(&p, 1, 2, &a) || !integer(&p, 0, 5, &b) || *p ||
            (a == 2 && (fft() || !math_cfg.expr[1].op)) ||
            (!fft() && b == M_PAGE_POWER && math_cfg.expr[a - 1].op != MX_POWER)) return RANGE;
        math_panel_focus(a - 1);
        if (fft()) mf_ui_page((unsigned)b);
        else math_panel_page(b);
        scope_ui_redraw();
        return SCPI_OK;
    case MQ_PINS: {
        struct math_pins pins;
        for (unsigned bank = 0; bank < 2; ++bank) {
            unsigned seen = 0;
            for (unsigned slot = 0; slot < M_PIN_SLOTS; ++slot) {
                if (!integer(&p, 0, bank ? M_PIN_FFT_MAX : M_PIN_TIME_MAX, &a) ||
                    (a && (seen & (1U << a)))) return RANGE;
                seen |= 1U << a;
                pins.item[bank][slot] = (uint8_t)a;
            }
        }
        if (!integer(&p, 0, M_LABEL_OFF, &a) || *p) return RANGE;
        pins.labels = (uint8_t)a;
        math_pins = pins;
        scope_ui_redraw();
        return SCPI_OK;
    }
    case MQ_MARK: return set_markers(p);
    case MQ_RANGE: return set_range(p);
    case MQ_REF:
        if (!integer(&p, 0, 1, &a) || *p) return RANGE;
        if (!ready() || !fft()) return NO_DATA;
        if (a) {
            int first, end;
            mf_range(&W, next.fft_zoom, next.fft_center, &first, &end);
            mf_reference(&W, first, end);
        } else W.compare = false;
        scope_ui_redraw();
        return SCPI_OK;
    case MQ_SAVE: {
        if (!integer(&p, 1, REF_SLOTS, &a) || *p) return RANGE;
        if (!ready() || fft() || !math_cfg.expr[k].op || !math_raw_available()) return NO_DATA;
        const char *error = math_save_reference((unsigned)a - 1, (unsigned)k);
        if (error) return !strcmp(error, "Busy - retry") ? BUSY : SCPI_ERR_EXEC;
        scope_ui_redraw();
        return SCPI_OK;
    }
    case MQ_ALIGN:
        if (!integer(&p, 0, 2, &a) || *p) return RANGE;
        if (!ready() || fft() || !next.expr[k].op || !math_auto_align(a != 0)) return NO_DATA;
        // 0 and 1 keep their original meaning (coefficients only). 2
        // also selects the matched difference in the requested lane,
        // atomically with the successful fit, as on the front panel.
        if (a == 2) {
            math_change_op(k, MX_MATCH);
            math_panel_focus(k);
            math_panel_page(M_PAGE_ALIGN);
        }
        analysis_math_restart();
        scope_ui_redraw();
        return SCPI_OK;
    case MQ_AUTO:
        if (*p) return SCPI_ERR_PARAM_NOT_ALLOWED;
        if (!ready() || !math_cfg.expr[k].op || (k && fft())) return NO_DATA;
        if (fft()) mf_ui_auto();
        else math_autoscale(k);
        scope_ui_redraw();
        return SCPI_OK;
    case MQ_RESET:
        if (*p) return SCPI_ERR_PARAM_NOT_ALLOWED;
        math_defaults();
        math_panel_leave();
        analysis_math_restart();
        scope_ui_redraw();
        return SCPI_OK;
    default: return SCPI_ERR_UNDEFINED_HEADER;
    }
    if (*p || !math_valid(&next)) return RANGE;
    bool changed = memcmp(next.expr, math_cfg.expr, sizeof next.expr) != 0;
    math_cfg = next;
    if (!next.enabled) math_panel_leave();
    else if (changed && math_panel_active()) math_panel_focus(0);
    if (restart) analysis_math_restart();
    scope_ui_redraw();
    return SCPI_OK;
}

// Stream the visible part of a stopped record. A chunk, both raw inputs
// (including deskew overlap) and a USB packet tail fit
// below the meter's trend even if the user changes screens during transfer.
enum { ROWS = 150, ROW_SIZE = 16, HEAD_SIZE = 20, RESERVE = 64 };
enum { OUT_AT = 2 * (ROWS + 2 * MX_SKEW) };
_Static_assert(OUT_AT + RESERVE + HEAD_SIZE + ROWS * ROW_SIZE <= DEEP_REPLY_CAP, "raw replay scratch");
static struct { uint32_t n, done; bool failed; } stream;

static bool piece(uint8_t *dst) {
    unsigned n = stream.n - stream.done;
    if (n > ROWS) n = ROWS;
    bool ok = !stream.failed && ready() && !fft() && T.length == stream.n &&
              math_raw_chunk(deep_buffer(), stream.done, n, dst);
    if (!ok) {
        if (!stream.failed && stream.done) scpi_error_push(NO_DATA);
        stream.failed = true;
        // Complete the declared block with NaNs. No partial transport
        // frame, no accidental new-record data after a mode change.
        memset(dst, 255, n * ROW_SIZE);
    }
    stream.done += n;
    return ok;
}

static size_t more(const uint8_t *rest, size_t n, const uint8_t **next) {
    if (!next || stream.done >= stream.n || n > RESERVE) { stream.n = 0; return n; }
    uint8_t *dst = (uint8_t *)deep_buffer() + OUT_AT;
    if (n) memmove(dst, rest, n);
    unsigned before = stream.done;
    piece(dst + n);
    *next = dst;
    return n + ROW_SIZE * (stream.done - before);
}

static int raw(scpi_out_t *out) {
    if (!res_record_may_read() || !math_raw_available()) return NO_DATA;
    // res_record_may_read() excludes another acquisition during a
    // streaming reply. Use the stopped filters in place, never in the IRQ.
    mx_replay_begin(&T.dsp);
    stream.done = 0;
    stream.n = T.length;
    stream.failed = false;
    uint8_t *dst = (uint8_t *)deep_buffer() + OUT_AT;
    memcpy(dst, "MTR1", 4);
    float info[] = {T.rate, ((float)T.first - T.trigger) / T.rate, (float)T.length, T.dsp.formula[1].op ? 2 : 1};
    memcpy(dst + 4, info, sizeof info);
    if (!piece(dst + HEAD_SIZE)) return NO_DATA;
    size_t capacity = out->cap;
    if (stream.done < stream.n && out->cap > 64) out->cap = 64;
    scpi_out_block(out, dst, HEAD_SIZE + ROW_SIZE * stream.n);
    out->cap = capacity;
    if (stream.done < stream.n) {
        out->ext = dst;
        out->ext_len = HEAD_SIZE + ROW_SIZE * stream.done;
        out->more = more;
    }
    return SCPI_OK;
}

static int fft_query(enum math_request cmd, scpi_out_t *out) {
    int a, b;
    mf_range(&W, math_cfg.fft_zoom, math_cfg.fft_center, &a, &b);
    float step = W.rate / W.n;
    const struct mf_result *r = &W.result;
    switch (cmd) {
    case MQ_RANGE:
        numbers(out, (float[]){0.5f * (a + b) * step, (b - a) * step, step}, 3);
        break;
    case MQ_REF: scpi_out_int(out, W.compare); break;
    case MQ_PEAKS:
        for (int i = 0; i < 5; ++i) {
            int bin = r->peaks[i];
            if (i) comma(out);
            numbers(out, (float[]){bin ? bin * step : BAD, bin ? W.db[bin] / 128.0f : BAD}, 2);
        }
        break;
    case MQ_HARMONICS: numbers(out, r->harmonic, MF_HARMONICS); break;
    case MQ_SPECTRUM:
        numbers(out, (float[]){r->peaks[0] ? r->peak_bin * step : BAD, r->peak_db, r->thd,
                r->thdn, r->snr, r->sinad, r->enob, r->clipped, W.origin, W.average}, 10);
        break;
    default: return NO_DATA;
    }
    return SCPI_OK;
}

int math_query(const scpi_req_t *req, scpi_out_t *out) {
    if (*req->params) return SCPI_ERR_PARAM_NOT_ALLOWED;
    int k = req->nsuffix ? req->suffix[0] - 1 : 0;
    if ((unsigned)k > 1) return RANGE;
    enum math_request cmd = (enum math_request)(uintptr_t)req->ctx;
    const struct math_setup *c = &math_cfg;
    const struct mx_params *p = &c->params;
    struct mx_formula f = c->expr[k];
    switch (cmd) {
    case MQ_CAP:
        scpi_out_str(out, "MATH1,2,300,4096,MTH1,FFT1,FFT2,MTR1,REF4,ALIGN2,PIN4");
        return SCPI_OK;
    case MQ_PINS:
        for (unsigned bank = 0; bank < 2; ++bank)
            for (unsigned slot = 0; slot < M_PIN_SLOTS; ++slot) {
                scpi_out_int(out, math_pins.item[bank][slot]);
                comma(out);
            }
        scpi_out_int(out, math_pins.labels);
        return SCPI_OK;
    case MQ_STATE:
        scpi_out_str(out, !c->enabled ? "OFF" : modes_current() != MODE_SCOPE ? "INACTIVE" :
                     ready() ? fft() ? "FFT" : "TIME" : analysis_math_error() ? "ERROR" : "WAIT");
        if (c->enabled && analysis_math_error()) { comma(out); scpi_out_str(out, analysis_math_error()); }
        return SCPI_OK;
    case MQ_SLOTS:
        for (unsigned n = 0; n < REF_SLOTS; ++n) {
            if (n) comma(out);
            scpi_out_str(out, refs_app_origin(n));
        }
        return SCPI_OK;
    case MQ_OPS:
        for (int i = 0; i < MX_COUNT; ++i) {
            if (i) comma(out);
            scpi_out_str(out, operations[i]);
        }
        return SCPI_OK;
    case MQ_EXPR:
        scpi_out_str(out, operations[f.op]); comma(out);
        scpi_out_str(out, operations[f.post]); comma(out);
        scpi_out_int(out, f.source + 1);
        return SCPI_OK;
    case MQ_VIEW:
        ints(out, (int[]){c->position[k], c->div[k]}, 2);
        return SCPI_OK;
    case MQ_DISPLAY: ints(out, (int[]){c->enabled, c->hide}, 2); return SCPI_OK;
    case MQ_PARAM:
        numbers(out, (float[]){p->gain, p->bias, p->reference, p->cutoff, p->q, p->ohms, p->skew, p->threshold}, 8);
        comma(out);
        ints(out, (int[]){p->taps, p->event, p->ref + 1, p->current_probe}, 4);
        return SCPI_OK;
    case MQ_SETUP:
        ints(out, (int[]){512 << c->fft_len, c->window, c->fft_source + 1, c->fft_unit, c->fft_run,
                          c->fft_layout, c->fft_shift, c->fft_scale, c->fft_track}, 9);
        return SCPI_OK;
    default: break;
    }
    if (!ready()) return NO_DATA;
    if (cmd == MQ_MARK) {
        int a, b;
        if (fft()) { a = W.marker[0]; b = W.marker[1]; }
        else math_panel_markers(&a, &b);
        ints(out, (int[]){a, b}, 2);
        return SCPI_OK;
    }
    if (fft()) return fft_query(cmd, out);
    if (!f.op) return NO_DATA;
    const struct mx_stats *s = &T.dsp.lane[k].stats;
    if (cmd == MQ_MEAS) {
        scpi_out_str(out, mx_unit_name(s->unit)); comma(out);
        numbers(out, (float[]){s->n ? s->max - s->min : BAD, s->rms, s->mean, s->hz,
                                s->n ? s->min : BAD, s->n ? s->max : BAD, math_division(k)}, 7);
        comma(out);
        ints(out, (int[]){(int)s->n, (int)s->invalid, s->flags}, 3);
    } else if (cmd == MQ_POWER) {
        const struct mx_power *v = &T.dsp.power;
        if (!T.dsp.power_n) return NO_DATA;
        numbers(out, (float[]){v->vrms, v->irms, v->watts, v->va, v->pf, v->energy, v->cycle_energy, v->phase, v->delay}, 9);
    } else if (cmd == MQ_EVENTS) {
        ints(out, (int[]){(int)s->events, s->first, s->last}, 3);
        comma(out);
        for (int i = 0; i < MX_COLS; ++i) {
            unsigned bit = (T.dsp.lane[k].hits[i / 8] >> (i & 7)) & 1U;
            scpi_out_str(out, bit ? "1" : "0");
        }
    } else if (cmd == MQ_ALIGN) {
        if (!T.aligned || !math_raw_available())
            numbers(out, (float[]){BAD, BAD, BAD, BAD, BAD, BAD}, 6);
        else numbers(out, (float[]){T.align.samples, T.align.samples / T.rate, T.align.correlation,
                                    T.align.gain, T.align.bias, T.align.edge / T.rate}, 6);
    } else if (cmd == MQ_RAW) return raw(out);
    else return NO_DATA;
    return SCPI_OK;
}
