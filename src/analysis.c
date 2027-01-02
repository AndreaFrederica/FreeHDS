#include "scope_workspace.h"
#include "hot.h"
#include <string.h>
#include "deepread.h"
#include "genwave.h"
#include "gen.h"
#include "refs.h"
#include "math_panel.h"
#include "keys.h"
#include "meterfmt.h"
#include "res.h"
#include "scope.h"
#include "ui/fonts.h"
#include "ui/widgets.h"
#include "ui/language.h"
#include "ui/menu_scope.h"
#include "ui/scope_screen.h"

#define N ANALYSIS_N
#define COLS ANALYSIS_COLS
#define BINS ANALYSIS_BINS

static const char *const titles[] = {"FFT", "CH2 / CH1", "CH1 + CH2", "CH1 - CH2", "XY", "Average", "Envelope", "Mask", "Pulse", "Bode",
#ifdef FREEHDS_HAS_RECORD
    "Record",
#endif
};
// Quarter octaves. Each frequency is coherent with the record, even at the low end.
static const uint8_t sweep_bins[] = {4, 5, 6, 7, 8, 10, 11, 13, 16, 19, 23, 27, 32, 38, 45, 54, 64, 76, 91};
enum { ADAPTIVE = 2, MIN_TICK = -400, MAX_TICK = 860 };
static const int density[] = {10, 20, 50, 5};
// 200 ticks/decade: each supported spacing has an integral midpoint.
static float tick_hz(int tick) {
    if (tick == MAX_TICK) return 20e6f;
    return 1000 * genwave_exp((float)tick * 0.01151292546f);
}
static const char *const windows[] = {"Hann", "Rect", "Blackman"};
static const int tolerance[] = {2, 4, 8, 16};
static struct {
    bool pending, continuous, learn, marker, dots;
    enum analysis_mode mode;
    int channel, cursor, option, peak, bad;
    uint32_t last, captures, failures, setup, stops;
    bool running;
    int32_t pan;
    unsigned timebase;
    uint8_t segment;
    uint16_t probe[2];
    const char *error;
    float rate, volts_div;
    int position;
    unsigned first;
    unsigned blocks, smoothing, averaged, scale;
    float ratio;
    bool difference, details, full_fft, overlay, math;
    uint32_t ref_sig, inputs;
    uint16_t saved_tb, sweep_tb;
    int32_t saved_offset;
    float sweep_bin;
    uint32_t saved_uv[2], sweep_uv[2];
    int low_tick, high_tick, tick, cursor_b;
    int density, resume_tick, stride;
    int global_low, global_high, global_density, global_option, global_cursor, global_b;
    unsigned global_count, insert;
    bool refining, reverse, delta;
    unsigned retries;
    bool second, retry, completed;
    struct analysis_tone tone;
    struct analysis_transfer transfer;
} plot;

static bool paired(void) {
    return plot.difference || (plot.mode >= ANALYSIS_GAIN && plot.mode <= ANALYSIS_XY) || plot.mode == ANALYSIS_BODE;
}

bool analysis_active(void) { return scope_work_in_analysis && !plot.overlay; }
void analysis_saved_window(uint16_t *tb, int32_t *offset) {
    if (plot.mode == ANALYSIS_BODE && plot.continuous && plot.option && *tb == plot.sweep_tb) {
        *tb = plot.saved_tb;
        *offset = plot.saved_offset;
    }
}

uint32_t analysis_saved_uv(int ch, uint32_t uv) {
    if (plot.mode == ANALYSIS_BODE && plot.continuous && plot.option == ADAPTIVE && uv == plot.sweep_uv[ch - 1])
        return plot.saved_uv[ch - 1];
    return uv;
}

static void stop_sweep(void) {
    if (plot.mode == ANALYSIS_BODE && plot.continuous) {
        gen_sweep_frequency(0);
        for (int ch = 1; ch <= 2; ch++) {
            struct scope_channel c;
            scope_channel(ch, &c);
            uint32_t original = analysis_saved_uv(ch, c.uv);
            if (original != c.uv) scope_set_vdiv_uv(ch, original);
        }
        struct scope_info si;
        scope_info(&si);
        if (plot.option && si.timebase == plot.sweep_tb && si.timebase != plot.saved_tb)
            scope_set_timebase(plot.saved_tb);  // the scope retains the horizontal position in picoseconds
    }
    plot.continuous = plot.pending = false;
}

void analysis_close(void) {
    stop_sweep();
    plot.overlay = false;
    scope_work_in_analysis = false;
}

void analysis_open(enum analysis_mode mode, int channel) {
    analysis_close();
    memset(&plot, 0, sizeof plot);
    memset(&scope_work, 0, sizeof scope_work);
    scope_work_in_analysis = plot.pending = plot.learn = true;
    plot.mode = mode;
    plot.channel = paired() ? 1 : channel;
    plot.bad = -1;
    if (mode == ANALYSIS_BODE) {
        plot.high_tick = 800;
        plot.pending = false;
        plot.error = "Auto, CH1+2, sine ON. F1 start";
    }
}

// The overlay and the full-page editor use the very same setup. A hidden
// channel keeps its formula. No persistent field ever contains a menu cursor.
int analysis_math_get(unsigned id) {
    switch (id) {
    case UI_MATH_MODE: return math_cfg.enabled ? math_cfg.expr[0].op : MX_OFF;
    case UI_MATH_SOURCE: return math_cfg.expr[0].source;
    case UI_MATH_POS: return math_cfg.position[0] / 25;
    case UI_MATH_SCALE: return math_cfg.legacy;
    case UI_MATH_WINDOW: return math_cfg.window;
    default: return 0;
    }
}

bool analysis_math_ready(void) {
    return scope_work_in_analysis && plot.math && !plot.pending && !plot.error && plot.captures;
}

void analysis_math_restart(void) {
    if (!plot.math || !scope_work_in_analysis) return;
    bool overlay = plot.overlay;
    analysis_close();
    if (math_cfg.enabled) {
        analysis_math_open();
        plot.overlay = overlay;
    }
}

void analysis_math_set(unsigned id, int value) {
    switch (id) {
    case UI_MATH_MODE:
        if ((unsigned)value >= MX_COUNT) return;
        math_change_op(0, (unsigned)value);
        if (!value) math_panel_leave();
        break;
    case UI_MATH_SOURCE:
        if ((unsigned)value > 1) return;
        unsigned op = math_cfg.expr[0].op;
        if (op == MX_ADD || op == MX_SUB || op == MX_RSUB || op == MX_POWER || op == MX_MATCH || op == MX_IMPEDANCE)
            return;
        math_cfg.expr[0].source = (uint8_t)value;
        math_cfg.fft_source = (uint8_t)value;
        break;
    case UI_MATH_POS:
        if (value >= -3 && value <= 3) math_cfg.position[0] = (int8_t)(value * 25);
        return;
    case UI_MATH_SCALE:
        if ((unsigned)value <= 2) {
            math_cfg.legacy = (uint8_t)value;
            if (analysis_math_ready() && plot.mode != ANALYSIS_FFT) {
                struct scope_channel c;
                scope_channel(1 + math_cfg.expr[0].source, &c);
                scope_work.math.div[0] = (float)scope_range_mv(c.rec_range) * c.probe * 0.001f / (1U << value);
            }
            math_cfg.div[0] = M_FOLLOW;
        }
        return;
    case UI_MATH_WINDOW:
        if ((unsigned)value > 4) return;
        math_cfg.window = (uint8_t)value;
        break;
    default: return;
    }
    analysis_math_restart();
}

void analysis_math_open(void) {
    int mode = analysis_math_get(UI_MATH_MODE);
    if (!mode) return;
    analysis_open(mode == MX_FFT ? ANALYSIS_FFT : ANALYSIS_ADD, 1);
    plot.math = true;
    if (mode == MX_FFT) {
        plot.channel = 1 + math_cfg.expr[0].source;
        plot.option = math_cfg.window;
        plot.scale = math_cfg.legacy;
    }
}

static bool update_plot(uint32_t now);

CODE_PATH(HOT) bool analysis_math_poll(uint32_t now, bool suspend) {
    if (suspend || !math_cfg.enabled) {
        if (plot.overlay) analysis_close();
        return false;
    }
    if (!scope_work_in_analysis || !plot.math) {
        analysis_math_open();
        plot.overlay = true;
    }
    struct scope_info si;
    scope_info(&si);
    int32_t pan = scope_hoff_shown();
    struct scope_segs segments;
    scope_segs(&segments);
    struct scope_channel a, b;
    scope_channel(1, &a);
    scope_channel(2, &b);
    uint32_t signature = math_uses_ref() ? refs_signature() : 0;
    if (si.setup_ms != plot.setup || si.stops != plot.stops || si.running != plot.running ||
        plot.pan != pan || plot.timebase != si.timebase || plot.segment != segments.shown ||
        plot.probe[0] != a.probe || plot.probe[1] != b.probe || plot.ref_sig != signature ||
        plot.inputs != (unsigned)(a.on + 2 * b.on)) {
        plot.segment = segments.shown;
        plot.probe[0] = a.probe;
        plot.probe[1] = b.probe;
        plot.inputs = (unsigned)(a.on + 2 * b.on);
        plot.ref_sig = signature;
        plot.pan = pan;
        plot.timebase = si.timebase;
        plot.setup = si.setup_ms;
        plot.stops = si.stops;
        plot.running = si.running;
        plot.pending = plot.learn = true;
        plot.captures = plot.averaged = 0;
    }
    plot.continuous = si.running;
    if (!update_plot(now)) return false;
    // Releasing a held record may itself restart acquisition. That restart is not a control change.
    scope_info(&si);
    plot.setup = si.setup_ms;
    return true;
}

static const char *const pulse_kind[] = {"Any", "Short", "Long", "Runt"};

static void zoom_sweep(void) {
    if (plot.global_count) {
        memcpy(scope_work.bode.sweep, scope_work.bode.prefix, sizeof scope_work.bode.prefix);
        memcpy(scope_work.bode.hz, scope_work.bode.prefix_hz, sizeof scope_work.bode.prefix_hz);
        memcpy(scope_work.bode.ticks, scope_work.bode.prefix_ticks, sizeof scope_work.bode.prefix_ticks);
        plot.low_tick = plot.global_low;
        plot.high_tick = plot.global_high;
        plot.option = plot.global_option;
        plot.density = plot.global_density;
        plot.cursor = plot.global_cursor;
        plot.cursor_b = plot.global_b;
        plot.captures = plot.global_count;
        plot.global_count = 0;
        plot.completed = true;
        plot.error = NULL;
        return;
    }
    if (!plot.option || !plot.completed || !plot.captures) return;
    memcpy(scope_work.bode.prefix, scope_work.bode.sweep, sizeof scope_work.bode.prefix);
    memcpy(scope_work.bode.prefix_hz, scope_work.bode.hz, sizeof scope_work.bode.prefix_hz);
    memcpy(scope_work.bode.prefix_ticks, scope_work.bode.ticks, sizeof scope_work.bode.prefix_ticks);
    plot.global_low = plot.low_tick;
    plot.global_high = plot.high_tick;
    plot.global_option = plot.option;
    plot.global_density = plot.density;
    plot.global_count = plot.captures;
    plot.global_cursor = plot.cursor;
    plot.global_b = plot.cursor_b;
    int low = scope_work.bode.ticks[plot.second ? plot.cursor_b : plot.cursor] - 100;
    if (low < MIN_TICK) low = MIN_TICK;
    if (low > MAX_TICK - 200) low = MAX_TICK - 200;
    plot.low_tick = low;
    plot.high_tick = low + 200;
    plot.option = 1;
    plot.density = 2;
    analysis_key(KEY_F1);
}

void analysis_key(int key) {
    if (plot.math && plot.mode != ANALYSIS_FFT) {
        if (key == KEY_BACK && !math_panel_editing()) { plot.overlay = true; math_panel_leave(); return; }
        math_panel_key(key, 0, true);
        return;
    }
    if (plot.mode == ANALYSIS_BODE && key != KEY_BACK && key != KEY_F4) {
        if (key == KEY_TRIG && !plot.continuous && !plot.pending) {
            zoom_sweep();
            return;
        }
        if (plot.global_count && (key == KEY_F2 || key == KEY_HOR || key == KEY_CH12 || key == KEY_AUTO ||
            (!plot.captures && key >= KEY_UP && key <= KEY_RIGHT))) return;
        if (key == KEY_F2 && !plot.continuous) {
            plot.option = (plot.option + 1) % 3;
            plot.captures = plot.cursor = 0;
            plot.error = "Auto, CH1+2, sine ON. F1 start";
            plot.pending = false;
        }
        if (!plot.continuous && !plot.pending) {
            if (key == KEY_CH12) plot.reverse = !plot.reverse;
            if (key == KEY_HOR && plot.option) plot.density = (plot.density + 1) % 4;
            if (key == KEY_MEASURE) plot.delta = !plot.delta;
            if (key == KEY_AUTO && plot.option && plot.captures && plot.cursor != plot.cursor_b) {
                int a = scope_work.bode.ticks[plot.cursor], b = scope_work.bode.ticks[plot.cursor_b];
                plot.low_tick = a < b ? a : b;
                plot.high_tick = a > b ? a : b;
                plot.density = 2;
                key = KEY_F1;
            }
            if (key == KEY_CH12 || (key == KEY_HOR && plot.option)) {
                plot.captures = 0;
                plot.error = "Auto, CH1+2, sine ON. F1 start";
            }
        }
        if (key == KEY_F1 && !plot.continuous) {
            plot.completed = false;
            plot.insert = 0;
            plot.pending = true;
            plot.second = false;
            plot.tick = plot.low_tick;
            plot.refining = plot.delta = false;
            plot.stride = 1;
            plot.retries = 0;
            plot.captures = plot.cursor = plot.cursor_b = 0;
            plot.error = NULL;
        }
        if (key == KEY_F3 || key == KEY_PLAY) stop_sweep();
        if (!plot.continuous && !plot.captures && plot.option) {
            if (key == KEY_LEFT) plot.low_tick = plot.low_tick < MIN_TICK + 20 ? MIN_TICK : plot.low_tick - 20;
            if (key == KEY_RIGHT && plot.low_tick + 20 < plot.high_tick) plot.low_tick += 20;
            if (key == KEY_UP) plot.high_tick = plot.high_tick > MAX_TICK - 20 ? MAX_TICK : plot.high_tick + 20;
            if (key == KEY_DOWN && plot.high_tick > plot.low_tick + 20) plot.high_tick -= 20;
        } else if (plot.captures) {
            if (key == KEY_UP || key == KEY_DOWN) plot.second = !plot.second;
            int *cursor = plot.second ? &plot.cursor_b : &plot.cursor;
            if (key == KEY_LEFT && *cursor) --*cursor;
            if (key == KEY_RIGHT && (unsigned)(*cursor + 1) < plot.captures) ++*cursor;
        }
        return;
    }
    if (plot.mode == ANALYSIS_PULSE) {
        if (key == KEY_MEASURE) plot.details = !plot.details;
        if (key == KEY_UP || key == KEY_DOWN) {
            plot.option = (plot.option + (key == KEY_UP ? 3 : 1)) % 4;
            plot.cursor = 0;
        }
        if (key == KEY_LEFT && plot.cursor) plot.cursor--;
        if (key == KEY_RIGHT && (unsigned)(plot.cursor + 1) < scope_work.wave.counts[plot.option]) plot.cursor++;
    }
#ifdef FREEHDS_HAS_RECORD
    if (plot.mode == ANALYSIS_RECORD) {
        if (key == KEY_MEASURE) plot.details = !plot.details;
        if (key == KEY_CH12) plot.channel = 3 - plot.channel;
        if (key == KEY_F2) {
            memset(scope_work.record.history, 0, sizeof scope_work.record.history);
            plot.captures = 0;
        }
    }
#endif
    if (plot.mode == ANALYSIS_FFT) {
        if (key == KEY_CH12) {
            int source = plot.difference ? 1 : plot.channel + 1;
            plot.difference = source == 3;
            plot.channel = plot.difference ? 1 : source;
            plot.marker = false;
        }
        if (key == KEY_AUTO) plot.full_fft = !plot.full_fft;
        if (key == KEY_HOR) plot.scale = (plot.scale + 1) % 3;
        if (key == KEY_MEASURE) plot.details = !plot.details;
        if (key == KEY_TRIG) plot.smoothing = !plot.smoothing ? 4 : plot.smoothing == 4 ? 16 : 0;
        if (key == KEY_CH12 || key == KEY_TRIG || key == KEY_F2 || key == KEY_PLAY) {
            plot.averaged = 0;
            plot.pending = true;
        }
    }
    switch (key) {
    case KEY_F4: case KEY_BACK: analysis_close(); break;
    case KEY_F1: plot.pending = true; break;
    case KEY_PLAY: case KEY_F3:
        if (plot.mode == ANALYSIS_FFT && key == KEY_PLAY) {
            plot.blocks = plot.blocks ? 0 : 1;
            plot.pending = true;
            plot.continuous = false;
            break;
        }
        plot.continuous = !plot.continuous;
        plot.pending = plot.continuous;
        break;
    case KEY_F2:
        if (plot.mode == ANALYSIS_FFT) plot.option = (plot.option + 1) % 3;
        else if (plot.mode == ANALYSIS_MASK) plot.option = (plot.option + 1) % 4;
        else plot.learn = true;
        plot.pending = true;
        break;
    case KEY_UP: case KEY_DOWN:
        if (plot.mode == ANALYSIS_MASK) plot.learn = plot.pending = true;
        if (plot.mode == ANALYSIS_FFT) {
            int count = 1;
            while (count < 5 && plot.tone.peaks[count]) count++;
            plot.peak = (plot.peak + (key == KEY_UP ? count - 1 : 1)) % count;
            plot.cursor = plot.tone.peaks[plot.peak];
            plot.marker = true;
        }
        break;
    case KEY_LEFT: case KEY_RIGHT:
        if (plot.mode == ANALYSIS_FFT) {
            if (key == KEY_LEFT && plot.cursor > 1) plot.cursor--;
            if (key == KEY_RIGHT && plot.cursor < BINS - 1) plot.cursor++;
            plot.marker = true;
        }
        break;
    }
}

static int8_t limit(int value) {
    if (value < -128) return -128;
    if (value > 127) return 127;
    return (int8_t)value;
}

static bool compare_pulses(const int8_t *a) {
    struct waveform *w = &scope_work.wave;
    if (plot.learn) {
        w->low = w->high = a[0];
        for (int i = 1; i < N; i++) {
            if (a[i] < w->low) w->low = a[i];
            if (a[i] > w->high) w->high = a[i];
        }
        w->shortest = N;
        w->longest = 0;
    }
    memset(w->counts, 0, sizeof w->counts);
    plot.cursor = 0;
    int swing = w->high - w->low;
    int low = w->low + swing / 4, high = w->high - swing / 4;
    int start = -1, peak = -128;
    for (int i = 1; i < N && swing >= 8; i++) {
        if (a[i - 1] <= low && a[i] > low) start = i;
        if (start < 0) continue;
        if (a[i] > peak) peak = a[i];
        if (a[i] > low) continue;
        int width = i - start;
        if (plot.learn && peak >= high) {
            if (width < w->shortest) w->shortest = width;
            if (width > w->longest) w->longest = width;
        } else if (!plot.learn && (peak < high || width < w->shortest - 1 || width > w->longest + 1)) {
            unsigned kind = peak < high ? 3 : width < w->shortest - 1 ? 1 : 2;
            w->events[w->counts[0]++] = (struct pulse_event){start, width, kind};
            w->counts[kind]++;
            if (plot.bad < 0) plot.bad = start / 4;
        }
        start = -1;
        peak = -128;
    }
    return w->longest != 0;
}

static int row(int v) { return v > 80 ? 24 : v < -80 ? 184 : 104 - v; }
static float level(float power) { return power > 1e-10f ? 4.34294482f * genwave_ln(power) : -100; }

// The stock LCD layer holds 8192 colour runs. A change at either end of
// adjacent vertical bars costs one transition per row. Reserve room for UI.
static int distance(int a, int b) { return a > b ? a - b : b - a; }

static void waveform(const int8_t *a, const int8_t *b, int pos_b, float ratio) {
    struct waveform *w = &scope_work.wave;
    int cost = 0;
    int width = 4, cols = COLS;
    for (int x = 0; x < cols; x++) {
        struct span s = {127, -128};
        for (int i = x * width; i < (x + 1) * width; i++) {
            float v = (float)(a[i] - plot.position);
            if (plot.mode == ANALYSIS_ADD || plot.mode == ANALYSIS_SUB) {
                float other = (float)(b[i] - pos_b) * ratio;
                v += plot.mode == ANALYSIS_ADD ? other : -other;
            }
            int8_t y = limit((int)(v + (v < 0 ? -0.5f : 0.5f)));
            if (y < s.low) s.low = y;
            if (y > s.high) s.high = y;
        }
        struct span old = w->trace[x];
        if (plot.mode == ANALYSIS_MASK) {
            if (plot.learn) w->learned[x] = s;
            int t = tolerance[plot.option];
            if (plot.bad < 0 && (s.low < w->learned[x].low - t || s.high > w->learned[x].high + t)) plot.bad = x;
        } else if (!plot.learn && plot.mode == ANALYSIS_ENV) {
            if (old.low < s.low) s.low = old.low;
            if (old.high > s.high) s.high = old.high;
        } else if (plot.mode == ANALYSIS_AVG) {
            int n = plot.captures < 16 ? (int)plot.captures + 1 : 16;
            w->mean[x].low += (s.low * 128 - w->mean[x].low) / n;
            w->mean[x].high += (s.high * 128 - w->mean[x].high) / n;
            s.low = (int8_t)(w->mean[x].low / 128);
            s.high = (int8_t)(w->mean[x].high / 128);
        }
        w->trace[x] = s;
        if (x) {
            struct span prev = w->trace[x - 1];
            cost += distance(row(s.high), row(prev.high)) + distance(row(s.low), row(prev.low));
        }
    }
    plot.dots = cost > 2200;
}

// At low frequencies fit a longer record without enlarging the FFT buffer.
// Both channels use the same boxcar so its delay cancels in the ratio.
static bool read_input(int ch, int8_t *dst, unsigned first, int stride) {
    if (stride == 1) return deep_read_at(ch, dst, first, N) == N;
    int8_t *raw = deep_buffer() + 2 * N;
    if (deep_read_at(ch, raw, first, N * stride) != N * stride) return false;
    for (int i = 0; i < N; i++) {
        int sum = 0;
        for (int j = 0; j < stride; j++) {
            int v = raw[i * stride + j];
            if (v == 127 || v == -128) {
                sum = v * stride;
                break;
            }
            sum += v;
        }
        dst[i] = (int8_t)(sum / stride);
    }
    return true;
}

static const char *read_record(void) {
    struct scope_window window;
    struct scope_channel a, b;
    scope_window(&window);
    scope_channel(plot.channel, &a);
    scope_channel(2, &b);
    if (!a.on || (paired() && !b.on)) return "Enable input channels";
    if (window.roll || window.peak || window.len < N || window.rate_hz <= 0) return "Use normal sampling, 1024+ pts";
    int stride = plot.mode == ANALYSIS_BODE ? plot.stride : 1;
    unsigned width = N * (unsigned)stride;
    if (window.len < width) return "Record too short";
    int first = (int)window.trig - (int)width / 2;
    if (first < 0) first = 0;
    if ((unsigned)first > window.len - width) first = (int)(window.len - width);
    float div = (float)scope_range_mv(a.rec_range) * a.probe * 0.001f;
    if (plot.mode == ANALYSIS_BODE && plot.rate != (float)window.rate_hz) return "Timebase changed";
    if (!plot.learn && plot.mode >= ANALYSIS_AVG && plot.mode <= ANALYSIS_PULSE && (plot.rate != (float)window.rate_hz ||
        plot.position != a.rec_pos || plot.volts_div != div || plot.first != (unsigned)first))
        return plot.mode == ANALYSIS_MASK ? "Changed - Up to learn" : "Settings changed - reset";
    // Two signed records followed by the packed FFT's complex scratch space.
    _Static_assert(7 * N <= DEEP_BUF_LEN, "two channels plus up to 5x decimation");
    int8_t *left = deep_buffer(), *right = left + N;
    if (plot.blocks) {
        plot.blocks = window.len / N;
        first = (int)(window.len % N) / 2;
    }
    bool ok;
    if (plot.mode == ANALYSIS_FFT && !plot.difference && !plot.overlay)
        ok = deep_read_columns(plot.channel, left, (unsigned)first, N, scope_work.fft.trace) == N;
    else ok = read_input(plot.channel, left, (unsigned)first, stride);
    if (ok && paired()) ok = read_input(2, right, (unsigned)first, stride);
    if (!ok) return "Record read failed";
    if (plot.rate != (float)window.rate_hz || div != plot.volts_div || plot.first != (unsigned)first) plot.averaged = 0;
    plot.rate = (float)window.rate_hz;
    plot.position = a.rec_pos;
    plot.volts_div = div;
    plot.first = (unsigned)first;
    plot.bad = -1;
    if (plot.learn) plot.captures = plot.failures = 0;
    return NULL;
}

// Only the adaptive mode drives the analog ranges. Leave hysteresis wider
// than a 2.5x step, then allow a fresh capture after each relay change.
static bool adjust_range(int ch, const int8_t *samples) {
    struct scope_channel c;
    scope_channel(ch, &c);
    int peak = 0;
    for (int i = 0; i < N; i++) {
        int magnitude = samples[i] < 0 ? -samples[i] : samples[i];
        if (magnitude > peak) peak = magnitude;
    }
    int target = c.range;
    if (peak >= 120) target++;
    else if (peak < 36) target--;
    if (target == c.range || !scope_range_settable(target) || !scope_set_range_ch(ch, target)) return false;
    plot.sweep_uv[ch - 1] = scope_range_mv(target) * 1000U;
    return true;
}

#ifdef FREEHDS_HAS_RECORD
// The edge closest to the trigger at half the histogram swing. Carry the
// previous sample across reads, including when the edge straddles a block.
static bool record_edge(int ch, const struct scope_window *w, float mid, float band, float *edge, float times[2]) {
    int start[2] = {-1, -1};
    unsigned count[2] = {0};
    float sum[2] = {0};
    int8_t *data = deep_buffer();
    float previous = 0;
    *edge = __builtin_nanf("");
    for (unsigned first = 0; first < w->len;) {
        unsigned n = w->len - first;
        if (n > DEEP_LEN) n = DEEP_LEN;
        if (deep_read_at(ch, data, first, n) != (int)n) return false;
        for (unsigned i = 0; i < n; i++) {
            float current = data[i];
            if (first + i && previous < mid && current >= mid) {
                float t = (float)(first + i - 1) - (float)w->trig + (mid - previous) / (current - previous);
                if (!__builtin_isfinite(*edge) || __builtin_fabsf(t) < __builtin_fabsf(*edge)) *edge = t;
            }
            for (int dir = 0; dir < 2; dir++) {
                float y = dir ? mid - current : current - mid;
                if (y <= -band) start[dir] = (int)(first + i);
                if (y >= band && start[dir] >= 0) {
                    sum[dir] += (float)((int)(first + i) - start[dir]);
                    count[dir]++;
                    start[dir] = -1;
                }
            }
            previous = current;
        }
        first += n;
    }
    for (int k = 0; k < 2; k++)
        if (count[k]) times[k] = sum[k] / (count[k] * plot.rate);
    return true;
}

static void remember(struct metric_history *h, float value) {
    h->previous = h->last;
    h->last = value;
    if (!__builtin_isfinite(value)) return;
    if (!h->n || value < h->min) h->min = value;
    if (!h->n || value > h->max) h->max = value;
    h->mean += (value - h->mean) / ++h->n;
}

static const char *capture_metrics(void) {
    struct scope_window w;
    scope_window(&w);
    if (w.roll || w.peak || !w.len || w.rate_hz <= 0) return "Use normal sampling, 1024+ pts";
    plot.rate = (float)w.rate_hz;
    float times[2][2];
    memset(times, 0xff, sizeof times);  // missing crossing: IEEE float NaN
    scope_work.record.delay = scope_work.record.phase = __builtin_nanf("");
    for (int i = 0; i < 2; i++) {
        struct scope_channel c;
        scope_channel(i + 1, &c);
        scope_work.record.on[i] = c.on;
        scope_work.record.edge[i] = __builtin_nanf("");
        if (!c.on) continue;
        float div = (float)scope_range_mv(c.rec_range) * c.probe * 0.001f;
        struct wav_meas *m = &scope_work.record.channel[i];
        if (!deep_measure(i + 1, 0, w.len, plot.rate, div, c.rec_pos, m)) return "Record read failed";
        if (m->clipped || !(m->v[12] > div * 0.2f)) continue;
        float mid = (m->v[13] + m->v[14]) * 12.5f / div + c.rec_pos;
        if (!record_edge(i + 1, &w, mid, m->v[12] * 10 / div, &scope_work.record.edge[i], times[i]))
            return "Record read failed";
    }
    for (int i = 0; i < 2; i++) {
        struct metric_history *h = scope_work.record.history[i];
        if (!scope_work.record.on[i]) {
            memset(h, 0, sizeof scope_work.record.history[i]);
            continue;
        }
        struct wav_meas *m = &scope_work.record.channel[i];
        for (int j = 0; j < 5; j++) {
            float value = j < 3 ? m->v[j] : times[i][j - 3];
            remember(&h[j], m->clipped ? __builtin_nanf("") : value);
        }
    }
    float delta = (scope_work.record.edge[1] - scope_work.record.edge[0]) / plot.rate;
    if (__builtin_isfinite(delta)) {
        float period = scope_work.record.channel[0].v[3];
        float other = scope_work.record.channel[1].v[3];
        if (period > 0 && __builtin_fabsf(other - period) < period * .02f) {
            float cycles = delta / period;
            delta -= (float)(int)(cycles + (cycles < 0 ? -0.5f : 0.5f)) * period;
            scope_work.record.phase = -360 * delta / period;
        }
        scope_work.record.delay = delta;
    }
    plot.captures++;
    return NULL;
}
#endif

// Preserve the first FFT block before averaging or a host request reuses deep_buffer().
static void fft_trace(const int8_t *a, const int8_t *b, int pos_b, float ratio) {
    struct span *trace = scope_work.fft.trace;
    if (!b && trace[0].low <= trace[0].high) return;
    for (int x = 0; x < COLS; x++) {
        struct span s = {127, -128};
        for (int i = 4 * x; i < 4 * x + 4; i++) {
            int8_t v = a[i];
            if (b) v = limit((int)(a[i] - plot.position - (b[i] - pos_b) * ratio));
            if (v < s.low) s.low = v;
            if (v > s.high) s.high = v;
        }
        trace[x] = s;
    }
}

static const char *capture(void) {
    bool held = deep_hold();
    struct scope_info si;
    scope_info(&si);
    if (!held && si.running) return "Capture busy";
#ifdef FREEHDS_HAS_RECORD
    if (plot.mode == ANALYSIS_RECORD) {
        const char *error = capture_metrics();
        deep_resume(held);
        return error;
    }
#endif
    if (plot.math && plot.mode != ANALYSIS_FFT) {
        const char *error = math_capture(plot.learn ? 0 : plot.captures);
        deep_resume(held);
        if (!error) { ++plot.captures; plot.learn = false; }
        else plot.learn = true;
        return error;
    }
    const char *error = read_record();
    struct scope_channel b;
    scope_channel(2, &b);
    deep_resume(held);
    if (error) return error;
    int8_t *left = deep_buffer(), *right = left + N;
    float ratio = (float)scope_range_mv(b.rec_range) * b.probe * 0.001f / plot.volts_div;
    if (plot.mode == ANALYSIS_FFT || plot.mode == ANALYSIS_GAIN) {
        float *scratch = (float *)(void *)(right + N);
        int8_t *other = plot.difference ? right : NULL;
        if (plot.mode == ANALYSIS_FFT && !plot.overlay) {
            fft_trace(left, other, b.rec_pos, ratio);
            // Budget LCD runs once per acquisition, before the five band paints.
            const struct span *trace = scope_work.fft.trace;
            int cost = 0;
            for (int i = 1; i < COLS; i++)
                cost += distance(trace[i].low, trace[i - 1].low) + distance(trace[i].high, trace[i - 1].high);
            plot.dots = cost > 6500;
        }
        bool clipped = analysis_power_pair(left, other, ratio, plot.option, scratch, scope_work.fft.power, 0);
        // Full-record averaging runs only on a stopped acquisition. Drop the
        // partial edges equally so every window has the same coherent gain.
        for (unsigned i = 1; i < plot.blocks; i++) {
            if (deep_read_at(plot.channel, left, plot.first + i * N, N) != N) return "Record read failed";
            if (other && deep_read_at(2, other, plot.first + i * N, N) != N) return "Record read failed";
            clipped |= analysis_power_pair(left, other, ratio, plot.option, scratch, scope_work.fft.power, i);
        }
        if (plot.smoothing && !plot.blocks) {
            if (plot.difference && plot.ratio != ratio) plot.averaged = 0;
            plot.ratio = ratio;
            if (plot.averaged < plot.smoothing) plot.averaged++;
            for (unsigned i = 0; i < BINS; i++) {
                float *mean = &scope_work.fft.average[i];
                if (plot.averaged == 1) *mean = scope_work.fft.power[i];
                else *mean += (scope_work.fft.power[i] - *mean) / plot.averaged;
                scope_work.fft.power[i] = *mean;
            }
        }
        analysis_peaks(scope_work.fft.power, plot.option, clipped, &plot.tone);
        for (int k = 0; k < BINS; k++) scope_work.fft.power[k] = level(scope_work.fft.power[k]);
        if (!plot.marker) plot.cursor = plot.tone.peaks[0];
        if (plot.mode == ANALYSIS_GAIN && !analysis_gain(left, right, ratio, plot.tone.bin, &plot.transfer))
            return "Check levels and timebase";
    } else if (plot.mode == ANALYSIS_BODE) {
        if (plot.option == ADAPTIVE) {
            plot.retry = adjust_range(1, left);
            plot.retry |= adjust_range(2, right);
            if (plot.retry) return ++plot.retries > 10 ? "Check levels and timebase" : NULL;
        }
        if (!analysis_gain(left, right, ratio, plot.sweep_bin, &scope_work.bode.sweep[plot.captures]))
            return "Check levels and timebase";
        if (plot.reverse) {
            scope_work.bode.sweep[plot.captures].gain_db *= -1;
            scope_work.bode.sweep[plot.captures].phase_deg *= -1;
        }
        plot.cursor = (int)plot.captures;
    } else if (plot.mode == ANALYSIS_XY) {
        memcpy(scope_work.xy.x, left, N);
        memcpy(scope_work.xy.y, right, N);
    } else {
        if (plot.mode == ANALYSIS_PULSE && !compare_pulses(left)) return "Need a complete pulse";
        waveform(left, right, b.rec_pos, ratio);
    }
    plot.captures++;
    if (plot.bad >= 0) plot.failures++;
    plot.learn = false;
    return NULL;
}

// Measure coarse endpoints first. A steep interval gets one geometric
// midpoint, inserted in order so both cursors still walk by frequency.
static bool refine_extrema(void) {
    // Revisit both shoulders of each peak or notch down to one logarithmic tick.
    if (plot.captures >= SWEEP_CAP) return false;
    const struct analysis_transfer *v = scope_work.bode.sweep;
    const int16_t *t = scope_work.bode.ticks;
    for (unsigned i = 1; i + 1 < plot.captures; i++) {
        float a = v[i].gain_db - v[i - 1].gain_db;
        float b = v[i].gain_db - v[i + 1].gain_db;
        if (a * b <= 0 || __builtin_fabsf(a + b) < 0.25f) continue;
        for (unsigned j = i; j <= i + 1; j++) {
            if (t[j] - t[j - 1] <= 1) continue;
            plot.insert = j;
            plot.tick = t[j - 1] + (t[j] - t[j - 1]) / 2;
            return true;
        }
    }
    return false;
}

static bool advance_sweep(void) {
    unsigned i = plot.captures - 1;
    if (!plot.option) return plot.captures < sizeof sweep_bins;
    if (plot.insert) {
        unsigned j = plot.insert;
        struct analysis_transfer value = scope_work.bode.sweep[i];
        for (unsigned k = i; k > j; k--) {
            scope_work.bode.sweep[k] = scope_work.bode.sweep[k - 1];
            scope_work.bode.hz[k] = scope_work.bode.hz[k - 1];
            scope_work.bode.ticks[k] = scope_work.bode.ticks[k - 1];
        }
        scope_work.bode.sweep[j] = value;
        scope_work.bode.hz[j] = tick_hz(plot.tick);
        scope_work.bode.ticks[j] = (int16_t)plot.tick;
        plot.cursor = (int)j;
        plot.insert = 0;
        return refine_extrema();
    }
    int step = 200 / density[plot.density];
    if (plot.refining) {
        struct analysis_transfer midpoint = scope_work.bode.sweep[i];
        scope_work.bode.sweep[i] = scope_work.bode.sweep[i - 1];
        scope_work.bode.sweep[i - 1] = midpoint;
        scope_work.bode.hz[i] = scope_work.bode.hz[i - 1];
        scope_work.bode.hz[i - 1] = tick_hz(plot.tick);
        scope_work.bode.ticks[i - 1] = (int16_t)plot.tick;
        plot.tick = plot.resume_tick;
        scope_work.bode.ticks[i] = (int16_t)plot.tick;
        plot.refining = false;
    } else if (plot.option == ADAPTIVE && i) {
        struct analysis_transfer a = scope_work.bode.sweep[i - 1], b = scope_work.bode.sweep[i];
        float phase = __builtin_fabsf(a.phase_deg - b.phase_deg);
        if (__builtin_fabsf(a.gain_db - b.gain_db) > 3 || (phase > 20 && phase < 340)) {
            int previous = scope_work.bode.ticks[i - 1];
            unsigned remaining = (unsigned)((plot.high_tick - plot.tick + step - 1) / step);
            if (plot.tick - previous >= 2 && plot.captures + remaining < SWEEP_CAP) {
                plot.resume_tick = plot.tick;
                plot.tick = (previous + plot.tick) / 2;
                plot.refining = true;
                return true;
            }
        }
    }
    if (plot.tick >= plot.high_tick || plot.captures >= SWEEP_CAP)
        return plot.option == ADAPTIVE && refine_extrema();
    plot.tick += step;
    if (plot.tick > plot.high_tick) plot.tick = plot.high_tick;
    return true;
}

static const char *sweep_step(uint32_t now) {
    unsigned i = plot.captures;
    float hz;
    if (plot.option) {
        // Prefer around 16 cycles per fitting window.
        hz = tick_hz(plot.tick);
        scope_work.bode.ticks[i] = (int16_t)plot.tick;
        float best = 1e30f;
        unsigned tb = 0;
        for (unsigned j = 0; j < scope_timebase_count(); j++) {
            float rate = (float)scope_timebase_rate_hz(j);
            if (scope_timebase_ns(j) > 50000000 || rate < 6 * hz || rate > 1250 * hz) continue;
            float score = __builtin_fabsf(rate - 64 * hz);
            if (score < best) best = score, tb = j;
        }
        if (best == 1e30f) return "Check levels and timebase";
        if (tb != plot.sweep_tb && !scope_set_timebase(tb)) return "Timebase changed";
        plot.sweep_tb = (uint16_t)tb;
        struct scope_window w;
        scope_window(&w);
        plot.rate = (float)w.rate_hz;
        if (w.roll || plot.rate <= 0 || scope_fresh_ms() > 2000) return "Use Auto, faster TB, sine ON";
        plot.stride = 1;
        while (plot.stride < 5 && hz * N * plot.stride < 3 * plot.rate) plot.stride++;
        plot.sweep_bin = hz * N * plot.stride / plot.rate;
    } else {
        plot.stride = 1;
        plot.sweep_bin = sweep_bins[i];
        hz = plot.rate * plot.sweep_bin / N;
    }
    if (!gen_sweep_frequency((double)hz)) return "Check sine output";
    scope_work.bode.hz[i] = hz;
    plot.last = now;
    return NULL;
}

static bool sweep_update(uint32_t now, const struct scope_info *si) {
    struct scope_trigger t;
    struct scope_window w;
    scope_trigger(&t);
    scope_window(&w);
    plot.pending = false;
    if (!si->running || si->stopping || t.sweep != SCOPE_SWEEP_AUTO || w.roll || w.peak || w.len < N ||
        w.rate_hz < 1024 || scope_fresh_ms() > 2000 || !gen_is_on()) plot.error = "Use Auto, faster TB, sine ON";
    else if (!plot.continuous) {
        struct scope_channel a, b;
        scope_channel(1, &a);
        scope_channel(2, &b);
        if (!a.on || !b.on) plot.error = "Enable input channels";
        plot.rate = (float)w.rate_hz;
        plot.learn = true;
        plot.saved_uv[0] = plot.sweep_uv[0] = a.uv;
        plot.saved_uv[1] = plot.sweep_uv[1] = b.uv;
        plot.saved_tb = plot.sweep_tb = si->timebase;
        plot.saved_offset = scope_hoff_setting();
        plot.continuous = !plot.error;
    } else if (!gen_sweeping() || plot.sweep_tb != si->timebase || plot.rate != (float)w.rate_hz) plot.error = "Settings changed";
    else if (now - plot.last > 6000) plot.error = "Sweep timeout";
    else if (now - plot.last < 100 + 2 * scope_fresh_ms() || now - si->setup_ms < scope_fresh_ms() ||
             !res_record_may_read() || scope_busy_ms() || scope_paused() || !scope_has_record()) return false;
    else {
        plot.retry = false;
        for (int ch = 1; ch <= 2; ch++) {
            struct scope_channel c;
            scope_channel(ch, &c);
            if (c.uv != plot.sweep_uv[ch - 1]) plot.error = "Settings changed";
        }
        if (!plot.error) plot.error = capture();
        if (!plot.error && plot.retry) {
            plot.last = now;
            return false;
        }
        if (!plot.error && !advance_sweep()) {
            plot.completed = true;
            stop_sweep();
            return true;
        }
    }
    plot.retries = 0;
    if (!plot.error) plot.error = sweep_step(now);
    if (plot.error) stop_sweep();
    return true;
}

bool analysis_update(uint32_t now) {
    if (plot.math && scope_work_in_analysis) return analysis_math_poll(now, false);
    return update_plot(now);
}

static bool update_plot(uint32_t now) {
    unsigned interval = plot.mode == ANALYSIS_FFT ? 100 : plot.math ? 65 : 300;
    if (!plot.pending && (!plot.continuous || now - plot.last < interval)) return false;
    struct scope_info si;
    scope_info(&si);
    if (plot.mode == ANALYSIS_BODE) return sweep_update(now, &si);
    if (plot.blocks && si.running) {
        plot.error = "Stop scope first";
        plot.pending = plot.continuous = false;
        return true;
    }
    if (!res_record_may_read() || si.stopping || scope_busy_ms() || scope_paused() ||
        (si.running && now - si.setup_ms < scope_fresh_ms())) return false;
    plot.last = now;
    plot.pending = false;
    plot.error = NULL;
    plot.error = scope_has_record() ? capture() : "No record";
    if (plot.error || !si.running) plot.continuous = false;
    return true;
}

// Snapshot the chart before handing the buffer to a streaming USB/BLE reply.
// Four ASCII bytes select the record layout. Values are little-endian floats.
unsigned analysis_export(void) {
    if (!scope_work_in_analysis || !plot.captures || plot.pending || plot.error || !res_record_may_read()) return 0;
    uint8_t *buf = (uint8_t *)deep_buffer();
    _Static_assert(4 + SWEEP_CAP * 12 <= DEEP_LEN, "Bode snapshot");
    if (plot.mode == ANALYSIS_BODE) {
        memcpy(buf, "BODE", 4);
        for (unsigned i = 0; i < plot.captures; i++) {
            const struct analysis_transfer *v = &scope_work.bode.sweep[i];
            float values[] = {scope_work.bode.hz[i], v->gain_db, v->phase_deg};
            memcpy(buf + 4 + 12 * i, values, sizeof values);
        }
        return 4 + 12 * plot.captures;
    }
    if (plot.math && plot.mode != ANALYSIS_FFT) return math_export();
    if (plot.mode != ANALYSIS_FFT && plot.mode != ANALYSIS_GAIN) return 0;
    memcpy(buf, "FFT1", 4);
    float values[] = {plot.rate / N, plot.tone.bin * plot.rate / N, plot.tone.thd, plot.tone.thdn,
                      plot.tone.sinad, plot.tone.enob};
    memcpy(buf + 4, values, sizeof values);
    memcpy(buf + 4 + sizeof values, scope_work.fft.power, sizeof scope_work.fft.power);
    return 4 + sizeof values + sizeof scope_work.fft.power;
}

const char *analysis_bode_status(unsigned *points, unsigned *total) {
    *points = *total = 0;
    if (!analysis_active() || plot.mode != ANALYSIS_BODE) return "IDLE";
    *points = plot.captures;
    if (plot.completed && plot.captures) {
        *total = plot.captures;
        return "DONE";
    }
    if (!plot.option) *total = sizeof sweep_bins;
    else if (plot.option != ADAPTIVE) {
        int step = 200 / density[plot.density];
        *total = 1U + (unsigned)((plot.high_tick - plot.low_tick + step - 1) / step);
    }
    if (plot.pending || plot.continuous) return "RUN";
    if (plot.error && strcmp(plot.error, "Auto, CH1+2, sine ON. F1 start")) return "ERROR";
    return plot.captures ? "STOP" : "IDLE";
}

static int label(int x, int y, const char *text, uint8_t colour) {
    return gfx_text(x, y, text, &font_small, colour) + 4;
}

static int number(int x, int y, float v, int decimals, const char *unit) {
    char text[20];
    meterfmt_fixed(text, sizeof text, (double)v, decimals);
    x = label(x, y, text, UI_WHITE);
    return label(x, y, unit, UI_MUTED);
}

static int frequency(int x, int y, float hz) {
    if (__builtin_fabsf(hz) >= 1e6f) return number(x, y, hz / 1e6f, 3, "MHz");
    if (__builtin_fabsf(hz) >= 1e3f) return number(x, y, hz / 1e3f, 3, "kHz");
    return number(x, y, hz, 2, "Hz");
}

#ifdef FREEHDS_HAS_RECORD
static void metric(int x, int y, float v, const char *unit, uint8_t colour) {
    char text[20];
    label(x, y, __builtin_isfinite(v) ? ui_fmt_si_short(text, v, unit) : "---", colour);
}

static void draw_history(void) {
    static const char *const names[] = {"Freq", "Vpp", "RMS", "Rise", "Fall"};
    static const char *const heads[] = {"Min", "Avg", "Max", "Now", "Prev"};
    int ch = plot.channel - 1;
    label(5, 24, ch ? "CH2" : "CH1", ch ? UI_CH2 : UI_CH1);
    for (int k = 0; k < 5; k++) label(48 + 88 * (k % 3), k < 3 ? 24 : 118, heads[k], UI_MUTED);
    for (int i = 0; i < 5; i++) {
        struct metric_history *h = &scope_work.record.history[ch][i];
        const char *unit = i == 0 ? "Hz" : i < 3 ? "V" : "s";
        int y = 39 + i * 15;
        label(4, y, names[i], UI_MUTED);
        label(4, y + 93, names[i], UI_MUTED);
        if (!h->n) continue;
        metric(48, y, h->min, unit, UI_TEXT);
        metric(136, y, h->mean, unit, UI_GREEN);
        metric(224, y, h->max, unit, UI_TEXT);
        metric(48, y + 93, h->last, unit, UI_TEXT);
        if (h->n > 1) metric(136, y + 93, h->previous, unit, UI_MUTED);
        number(224, y + 93, (float)h->n, 0, "");
    }
}

static void draw_record(void) {
    if (plot.details) {
        draw_history();
        return;
    }
    static const char *const fields[] = {"Freq", "Vpp", "RMS", "AC RMS", "Duty", "Top", "Base", "Overshoot", "Preshoot"};
    static const int index[] = {0, 1, 2, 7, 8, 13, 14};
    for (int row = 0; row < 9; row++) label(6, 38 + 16 * row, fields[row], UI_MUTED);
    for (int i = 0; i < 2; i++) {
        if (!scope_work.record.on[i]) continue;
        struct wav_meas *m = &scope_work.record.channel[i];
        int x = 96 + i * 113;
        uint8_t ink = i ? UI_CH2 : UI_CH1;
        int end = label(x, 21, i ? "CH2" : "CH1", ink);
        if (m->clipped) label(end, 21, "CLIP", UI_RED);
        for (int k = 0; k < 7; k++) metric(x, 38 + 16 * k, m->v[index[k]], k == 0 ? "Hz" : k == 4 ? "%" : "V", ink);
        if (!m->clipped && m->v[12] > 0) {
            number(x, 150, 100 * (m->v[6] - m->v[13]) / m->v[12], 2, "%");
            number(x, 166, 100 * (m->v[14] - m->v[5]) / m->v[12], 2, "%");
        }
    }
    if (__builtin_isfinite(scope_work.record.delay)) {
        metric(label(6, 188, "Delay 2-1", UI_MUTED), 188, scope_work.record.delay, "s", UI_TEXT);
        if (__builtin_isfinite(scope_work.record.phase))
            number(label(173, 188, "Phase", UI_MUTED), 188, scope_work.record.phase, 1, UI_DEGREE);
    }
}
#endif

static void math_curve(bool fft, int baseline, int scale) {
    int last = 0;
    const int cols = SCOPE_SCREEN_POINTS / 2;
    for (int i = 0; i < cols; i++) {
        int high, low;
        if (fft) {
            const float *p = scope_work.fft.power;
            int k = i * BINS / cols;
            float power = p[k];
            if ((i + 1) * BINS / cols > k + 1 && p[k + 1] > power) power = p[k + 1];
            high = low = baseline - (int)(power * scale * 1.25f);
        } else {
            struct span span = scope_work.wave.trace[i];
            high = baseline - scale * span.high;
            low = baseline - scale * span.low;
        }
        int col = UI_TRACE_X0 + i;
        if (fft && high > baseline + 100) high = low = baseline + 100;
        if (i && (distance(high, last) < 8 || (fft && (high < baseline + 50 || last < baseline + 50)))) {
            int peak = high < last ? high : last;
            gfx_vline(high < last ? col : col - 1, peak, distance(high, last) + 1, UI_VIOLET);
        }
        if (low - high < 8) gfx_vline(col, high, low - high + 1, UI_VIOLET);
        else {
            gfx_pixel(col, high, UI_VIOLET);
            gfx_pixel(col, low, UI_VIOLET);
        }
        last = low;
    }
}

static int math_scale_label(int x, int y, int scale) {
    char text[20];
    if (plot.mode != ANALYSIS_FFT)
        return label(x, y, ui_fmt_si_short(text, plot.volts_div / scale, "V/div"), UI_VIOLET);
    x = number(x, y, 20 / scale, 0, "dB/div");
    x = label(x, y, "0-", UI_MUTED);
    return label(x, y, ui_fmt_si_short(text, plot.rate / 2, "Hz"), UI_VIOLET);
}

CODE_PATH(HOT) void analysis_math_draw(void) {
    if (!plot.overlay) return;
    if (plot.math && plot.mode != ANALYSIS_FFT) {
        math_panel_draw(plot.error, plot.captures != 0, false);
        return;
    }
    const int scale = 1 << analysis_math_get(UI_MATH_SCALE);
    int center = UI_SCOPE_CY - 25 * analysis_math_get(UI_MATH_POS);
    bool fft = plot.mode == ANALYSIS_FFT;
    // Keep all seven positions distinct while leaving space for the scale strip.
    int baseline = fft ? 77 - 14 * analysis_math_get(UI_MATH_POS) : center;
    gfx_rect_t was = gfx_clip_get();
    gfx_clip(0, UI_GRID_Y, GFX_W, UI_GRID_H);
    ui_tag(0, (fft ? baseline + 50 : center) - 7, 14, "M", &font_small, UI_VIOLET, UI_BLACK);
    if (!plot.error && plot.captures) math_curve(fft, baseline, scale);
    gfx_clip_set(was);
    const int y = UI_GRID_Y + 2;
    gfx_fill(UI_TRACE_X0, UI_GRID_Y, 300, 15, UI_BG);
    int x = label(16, y, ui_tr(titles[plot.mode]), UI_VIOLET);
    if (!paired()) x = label(x, y, plot.channel == 1 ? "CH1" : "CH2", UI_VIOLET);
    if (plot.error || !plot.captures) {
        label(x, y, ui_tr(plot.error ? plot.error : "Waiting for record"), UI_ACCENT);
        return;
    }
    x = math_scale_label(x, y, scale);
    if (fft && plot.tone.peaks[0]) {
        char text[20];
        x = label(x + 3, y, "Pk", UI_MUTED);
        label(x, y, ui_fmt_si_short(text, plot.tone.bin * plot.rate / N, "Hz"), UI_VIOLET);
    }

    // The normal waveform page also needs a legend for the overlaid M trace.
    // Keep it above the soft-key row so the units remain visible with cards or measurements open.
    const int footer = UI_KEYS_Y - 17;
    gfx_fill(UI_GRID_X + 2, footer - 2, UI_GRID_W - 4, 14, UI_BG);
    x = label(UI_GRID_X + 4, footer, "M", UI_VIOLET);
    math_scale_label(x + 5, footer, scale);
}

static void fft_wave(void) {
    uint8_t colour = plot.channel == 1 ? UI_CH1 : UI_CH2;
    for (int i = -2; i <= 2; i++) gfx_hdots(32, 56 + i * 12, 257, i ? 8 : 2, UI_FRAME);
    const struct span *trace = scope_work.fft.trace;
    int last = 56;
    for (int i = 0; i < COLS; i++) {
        int top = 56 - trace[i].high * 6 / 25;
        int bottom = 56 - trace[i].low * 6 / 25;
        if (plot.dots) {
            gfx_pixel(32 + i, top, colour);
            gfx_pixel(32 + i, bottom, colour);
            continue;
        }
        int next = (top + bottom) / 2;
        if (i && last < top) top = last;
        if (i && last > bottom) bottom = last;
        last = next;
        gfx_vline(32 + i, top, bottom - top + 1, colour);
    }
    char text[20];
    label(32, 88, ui_fmt_si_short(text, N / plot.rate, "s"), colour);
    label(118, 88, ui_fmt_si_short(text, 2 * plot.volts_div, "V/div"), UI_MUTED);
}

static void spectrum(void) {
    const float *p = scope_work.fft.power;
    int db = 20 >> plot.scale;
    if (plot.details) {
        for (int i = 0; i < 5 && plot.tone.peaks[i]; i++) {
            int k = plot.tone.peaks[i], y = 29 + 21 * i;
            int x = frequency(40, y, k * plot.rate / N);
            number(x + 8, y, p[k], 2, "dBFS");
        }
        if (plot.tone.thdn >= 0) {
            int x = label(16, 142, "THD+N", UI_MUTED);
            x = number(x, 142, plot.tone.thdn, 2, "%");
            x = label(x, 142, "SINAD", UI_MUTED);
            number(x, 142, plot.tone.sinad, 1, "dB");
            number(label(16, 164, "ENOB", UI_MUTED), 164, plot.tone.enob, 2, "bit");
        }
        return;
    }
    bool split = plot.mode == ANALYSIS_FFT && !plot.full_fft;
    int start = split ? 104 : 24, step = split ? 20 : 40;
    if (split) fft_wave();
    int cost = 0, previous = 184;
    uint8_t *tops = scope_work.fft.tops;
    for (int x = 0; x < COLS; x++) {
        float power = p[x * 2] > p[x * 2 + 1] ? p[x * 2] : p[x * 2 + 1];
        int top = row(80 + (int)(40 * power / db));
        if (split) top = 92 + top / 2;
        tops[x] = (uint8_t)top;
        cost += distance(top, previous);
        previous = top;
    }
    bool dense = cost > (split ? 1500 : 3000);
    for (int x = 0; x < COLS; x++) {
        int top = tops[x];
        // On a busy spectrum keep the five strongest lines visible above the noise floor.
        bool bar = !dense;
        if (split && dense) {
            for (int i = 0; i < 5 && plot.tone.peaks[i]; i++)
                if (plot.tone.peaks[i] / 2 == x) bar = true;
        }
        gfx_vline(32 + x, top, bar ? 185 - top : 1, UI_CH2);
    }
    for (int y = 0; y <= 4; y++) number(3, start - 5 + step * y, (float)(-db * y), 0, "");
    // Two 13-pixel rows between the spectrum (through y=184) and the keys at y=211.
    enum { AXIS_Y = 185, READOUT_Y = 198 };
    number(split ? 217 : 134, split ? 88 : AXIS_Y, db, 0, "dB/div");
    char axis[20];
    label(32, AXIS_Y, ui_fmt_si_short(axis, 0, "Hz"), UI_MUTED);
    const char *edge = ui_fmt_si_short(axis, plot.rate / 2, "Hz");
    label(32 + COLS - gfx_text_width(edge, &font_small), AXIS_Y, edge, UI_MUTED);
    if (!plot.tone.peaks[0]) {
        label(32, READOUT_Y, ui_tr("No signal"), UI_ACCENT);
        return;
    }
    int marker = 32 + plot.cursor / 2;
    if (split) {
        gfx_hline(marker - 2, start, 5, UI_PINK);
        for (int y = start; y <= 184; y += 4) gfx_pixel(marker, y, UI_PINK);
    } else gfx_vline(marker, start, 185 - start, UI_PINK);
    float bin = plot.marker ? (float)plot.cursor : plot.tone.bin;
    int x = frequency(12, READOUT_Y, bin * plot.rate / N);
    x = number(x + 4, READOUT_Y, p[plot.cursor], 1, "dBFS");
    if (plot.mode == ANALYSIS_GAIN) {
        x = number(x + 4, READOUT_Y, plot.transfer.gain_db, 2, "dB");
        number(x, READOUT_Y, plot.transfer.phase_deg, 1, UI_DEGREE);
    } else if (plot.tone.thd >= 0) {
        x = label(x + 8, READOUT_Y, "THD", UI_MUTED);
        number(x, READOUT_Y, plot.tone.thd, 2, "%");
    }
}

static int sweep_x(int i) {
    if (!plot.option) return 34 + 14 * i;
    return 34 + 252 * (scope_work.bode.ticks[i] - plot.low_tick) / (plot.high_tick - plot.low_tick);
}

static void draw_sweep(void) {
    int last_gain = 0, last_phase = 0, last_x = 0;
    // Bound the number of FPGA colour runs on very steep or noisy traces.
    int budget = 2100;
    for (unsigned i = 0; i < plot.captures; i++) {
        int x = sweep_x((int)i);
        int gain = row((int)(2 * scope_work.bode.sweep[i].gain_db));
        int phase = row((int)(scope_work.bode.sweep[i].phase_deg / 2.25f));
        int cost = distance(last_gain, gain) + distance(last_phase, phase);
        if (!i || cost > budget) {
            gfx_pixel(x, gain, UI_CH1);
            gfx_pixel(x, phase, UI_CH2);
        } else {
            budget -= cost;
            gfx_line(last_x, last_gain, x, gain, UI_CH1);
            if (distance(last_phase, phase) <= 80) gfx_line(last_x, last_phase, x, phase, UI_CH2);
        }
        last_x = x;
        last_gain = gain;
        last_phase = phase;
    }
    gfx_vline(sweep_x(plot.cursor_b), 24, 161, UI_GREEN);
    gfx_vline(sweep_x(plot.cursor), 24, 161, UI_PINK);
    if (plot.delta) {
        struct analysis_transfer a = scope_work.bode.sweep[plot.cursor], b = scope_work.bode.sweep[plot.cursor_b];
        float phase = b.phase_deg - a.phase_deg;
        if (phase > 180) phase -= 360;
        if (phase < -180) phase += 360;
        int x = label(4, 190, "B-A", UI_MUTED);
        x = frequency(x, 190, scope_work.bode.hz[plot.cursor_b] - scope_work.bode.hz[plot.cursor]);
        x = number(x, 190, b.gain_db - a.gain_db, 2, "dB");
        number(x, 190, phase, 1, UI_DEGREE);
        return;
    }
    int cursor = plot.second ? plot.cursor_b : plot.cursor;
    struct analysis_transfer v = scope_work.bode.sweep[cursor];
    label(4, 190, plot.second ? "B" : "A", plot.second ? UI_GREEN : UI_PINK);
    int x = frequency(18, 190, scope_work.bode.hz[cursor]);
    x = number(x + 6, 190, v.gain_db, 2, "dB");
    number(x + 6, 190, v.phase_deg, 1, UI_DEGREE);
}

static void draw_pulses(void) {
    const struct waveform *w = &scope_work.wave;
    unsigned match = 0;
    for (unsigned i = 0; i < w->counts[0]; i++) {
        const struct pulse_event *e = &w->events[i];
        if (plot.option && e->kind != plot.option) continue;
        int line = (int)match++ - plot.cursor;
        if (line < 0) continue;
        if (!plot.details) {
            gfx_vline(32 + e->start / 4, 24, 161, UI_RED);
            break;
        }
        if (line >= 9) break;
        int y = 42 + 16 * line;
        label(8, y, pulse_kind[e->kind], line ? UI_TEXT : UI_ACCENT);
        number(88, y, (float)e->start, 0, "Sa");
        number(188, y, e->width * 1e6f / plot.rate, 3, "us");
    }
    if (plot.details) {
        label(8, 24, "Type       Start         Width", UI_MUTED);
        for (int i = 1; i <= 3; i++) number(label(4 + 104 * (i - 1), 190, pulse_kind[i], UI_MUTED), 190, (float)w->counts[i], 0, "");
    }
}

static void draw_wave(void) {
    struct waveform *w = &scope_work.wave;
    for (int i = 0; i < COLS; i++) {
        int x = 32 + i;
        int high = row(w->trace[i].high), low = row(w->trace[i].low);
        if (plot.mode == ANALYSIS_MASK) {
            int t = tolerance[plot.option];
            gfx_pixel(x, row(w->learned[i].high + t), UI_GREEN);
            gfx_pixel(x, row(w->learned[i].low - t), UI_GREEN);
        }
        if (plot.dots) {
            gfx_pixel(x, high, UI_VIOLET);
            gfx_pixel(x, low, UI_VIOLET);
            continue;
        }
        gfx_vline(x, high, low - high + 1, UI_VIOLET);
        if (i) {
            int last_low = row(w->trace[i - 1].low), last_high = row(w->trace[i - 1].high);
            if (low < last_high) gfx_line(x - 1, last_high, x, low, UI_VIOLET);
            if (high > last_low) gfx_line(x - 1, last_low, x, high, UI_VIOLET);
        }
    }
    int x = number(10, 190, plot.volts_div, 3, "V/25px");
    if (plot.mode == ANALYSIS_MASK || plot.mode == ANALYSIS_PULSE) {
        if (plot.mode == ANALYSIS_PULSE) draw_pulses();
        else if (plot.bad >= 0) gfx_vline(32 + plot.bad, 24, 161, UI_RED);
        x = label(x + 8, 190, plot.bad < 0 ? "PASS" : "FAIL", plot.bad < 0 ? UI_GREEN : UI_RED);
        x = number(x, 190, (float)plot.failures, 0, "/");
        number(x, 190, (float)(plot.captures - 1), 0, "");
    } else number(x + 8, 190, 1e6f * N / plot.rate, 2, "us");
}

void analysis_draw(void) {
    gfx_clear(UI_BG);
    if (plot.math && plot.mode != ANALYSIS_FFT) {
        math_panel_draw(plot.error, plot.captures != 0, true);
        return;
    }
    int x = label(8, 3, ui_tr(titles[plot.mode]), UI_ACCENT);
    if (plot.mode == ANALYSIS_BODE) {
        x = label(x, 3, !plot.option ? "Fixed TB" : plot.option == ADAPTIVE ? "Adaptive" : "Wide", UI_MUTED);
        x = label(x, 3, plot.reverse ? "1/2" : "2/1", UI_ACCENT);
        if (plot.option) number(x, 3, (float)density[plot.density], 0, "/dec");
        if (plot.option && !plot.captures) {
            frequency(22, 128, tick_hz(plot.low_tick));
            frequency(166, 128, tick_hz(plot.high_tick));
            label(22, 171, "HOR: density    CH: reference", UI_MUTED);
            label(22, 150, "Left / Right", UI_MUTED);
            label(166, 150, "Up / Down", UI_MUTED);
        }
    }
    if (!paired() && plot.mode <= ANALYSIS_BODE) x = label(x, 3, plot.channel == 1 ? "CH1" : "CH2", UI_TEXT);
    if (plot.mode == ANALYSIS_FFT) {
        if (plot.difference) x = label(x, 3, "1-2", UI_ACCENT);
        x = label(x, 3, windows[plot.option], UI_MUTED);
        if (plot.smoothing && !plot.blocks) number(x, 3, (float)plot.smoothing, 0, "avg");
        if (plot.blocks) number(x, 3, (float)plot.blocks, 0, "avg");
    }
    if (plot.mode == ANALYSIS_PULSE)
        number(label(x, 3, pulse_kind[plot.option], UI_ACCENT), 3, (float)scope_work.wave.counts[plot.option], 0, "");
    if (plot.mode == ANALYSIS_MASK) number(x, 3, (float)tolerance[plot.option], 0, "counts");
    label(221, 3, plot.continuous ? "RUN" : "SNAP", plot.continuous ? UI_GREEN : UI_MUTED);
    if (plot.mode <= ANALYSIS_BODE) label(268, 3, "1024 pt", UI_TEXT);
    if (plot.error || !plot.captures) label(16, 95, ui_tr(plot.error ? plot.error : "Waiting for record"), UI_ACCENT);
#ifdef FREEHDS_HAS_RECORD
    else if (plot.mode == ANALYSIS_RECORD) draw_record();
#endif
    else if (plot.details && plot.mode == ANALYSIS_PULSE) draw_pulses();
    else if (plot.details) spectrum();
    else {
        for (int y = 24; y <= 184; y += 4) gfx_hdots(32, y, 257, 32, UI_FRAME);
        if (plot.mode == ANALYSIS_FFT && !plot.full_fft) {
            for (int y = 104; y <= 184; y += 20) gfx_hdots(32, y, 257, 4, UI_FRAME);
        } else {
            for (int i = 0; i <= 4; i++) gfx_hdots(32, 24 + i * 40, 257, 4, UI_FRAME);
        }
        if (plot.mode == ANALYSIS_FFT || plot.mode == ANALYSIS_GAIN) spectrum();
        else if (plot.mode == ANALYSIS_BODE) draw_sweep();
        else if (plot.mode == ANALYSIS_XY) {
            for (int i = 0; i < N; i++) gfx_pixel(160 + scope_work.xy.x[i], row(scope_work.xy.y[i]), UI_CH1);
            label(32, 190, "X  CH1", UI_CH1);
            label(176, 190, "Y  CH2", UI_CH2);
        } else draw_wave();
    }
    const char *option = "Reset";
    if (paired()) option = "";
    if (plot.mode == ANALYSIS_FFT) option = "Window";
    if (plot.mode == ANALYSIS_MASK) option = "Tolerance";
    if (plot.mode == ANALYSIS_PULSE) option = "Learn";
    const char *keys[] = {"Capture", option, plot.continuous ? "Pause" : "Run", "Back"};
    if (plot.mode == ANALYSIS_BODE) {
        keys[0] = "Start";
        keys[1] = !plot.option ? "Wide" : plot.option == 1 ? "Adaptive" : "Fixed TB";
        keys[2] = "Stop";
        if (plot.global_count) keys[1] = "Trig: Back";
    }
    for (int i = 0; i < 4; i++) {
        gfx_fill(i * 80 + 2, 211, 76, 27, UI_PANEL);
        const char *text = ui_tr(keys[i]);
        label(i * 80 + 40 - gfx_text_width(text, &font_small) / 2, 217, text, UI_TEXT);
    }
}
