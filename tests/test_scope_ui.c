// scope_ui.c on scope.c and scope_keys.c with a fake FPGA (as test_scope_keys); Auto Setup, Self calibration, decode,
// generator and menus stubbed, refs_app.c real on references in RAM. Its ui_scope_draw is spy_scope_draw here: the test
// sees each view drawn, every band of a frame alike. Span Record read again after a pan; under our backend (the fake's
// IDs) the references in the gateware's slots, and all on the frame with its trace layer off.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "scope_workspace.h"
#include "math_panel.h"
#include "math_fft_ui.h"
#include "math_pins.h"
#include "math_scpi.h"
union scope_workspace scope_work;
bool scope_work_in_analysis;
#include "genwave.h"
#include "lcd_runs.h"
#include "ui/language.h"
#include "autoset.h"
#include "battery.h"
#include "timebase.h"
#include "decode_scpi.h"
#include "deepread.h"
#include "gateware_ui.h"
#include "gen.h"
#include "gen_ui.h"
#include "gwinstall.h"
#include "keys.h"
#include "lcd.h"
#include "modes.h"
#include "powermgr.h"
#include "refs.h"
#include "refs_app.h"
#include "res.h"
#include "scope.h"
#include "scope_keys.h"
#include "scope_ui.h"
#include "meter.h"
#include "meter_ui.h"
#include "selfcal.h"
#include "selfcal_ui.h"
#include "settings.h"
#include "sysmenu.h"
#include "trigout.h"
#include "uart_scpi.h"
#include "ui/menu_scope.h"
#include "ui/scope_screen.h"
#include "ui_time.h"
#include "usb.h"
#include "vdiv.h"
#include "wav_calc.h"

static int failures, checks;

#define CHECK(cond, ...)                           \
    do {                                           \
        checks++;                                  \
        if (!(cond)) {                             \
            failures++;                            \
            printf("%s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                   \
            printf("\n");                          \
        }                                          \
    } while (0)

// The fake FPGA and board (test_scope_keys.c's)
uint8_t rec_image[0x674];
static uint16_t regs[256];
static bool ours;          // our gateware's IDs and map: scope_init picks its backend
static unsigned ref_data;  // REF_DATA (DB) writes
static uint16_t acq_status;  // ours: ACQ_STATUS (1A); 0 never ready
// Ours with segments: a ring of 26 slots, `seg_total` taken, one every 1234567 clocks of 8 ns
static bool seg_core, uart_core, i2c_core;
static unsigned seg_held;
static uint32_t seg_total;
static uint16_t seg_entry(uint16_t at) {  // the raw entry of a slot: word 0 first, 1 to 3 the stamp, 4 and 5 SUB, 6 FRAC
    unsigned slot = ~(at >> 3) & 0xFFU, w = at & 7U, newest = (seg_total - 1U) % 26U;
    uint64_t stamp = (uint64_t)(seg_total - (newest + 26U - slot) % 26U) * 1234567U;
    return w >= 1 && w <= 3 ? (uint16_t)(stamp >> (16 * (w - 1U))) : w == 5 ? 0x8000 : 0;
}
void fpga_write(uint8_t index, uint16_t value) {
    regs[index] = value;
    ref_data += index == 0xDB;
}
uint16_t fpga_read(uint8_t index) {
    if (ours && (index == 0x00 || index == 0x04 || index == 0x49 || index == 0x05))
        return index == 0x00 ? 0x4648 : index == 0x04 ? 0x4453 : 1;
    if (ours && index == 0x1A) return acq_status;
    if (ours && seg_core && index == 0x0F) return (uint16_t)(511 | (uart_core ? 1024 : 0) | (i2c_core ? 8192 : 0));
    if (ours && seg_core && index == 0x24) return (uint16_t)((seg_total - 1U) % 26U << 8 | seg_held);
    if (ours && seg_core && index == 0x2A) return (uint16_t)seg_total;
    if (ours && seg_core && index == 0x2B) return (uint16_t)(seg_total >> 16);
    if (ours && seg_core && index == 0x71) return seg_entry(regs[0x70]++);
    return index == 0x3B || index == 0x4E ? 1 : index == 0x62 || index == 0x63 || index == 0x03 ? regs[index] : 0;
}
static uint32_t clock_ms;  // a millisecond a call; a test may jump it
uint32_t board_millis(void) { return clock_ms++; }
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) { (void)fmt; }

// What the screen drew last; a band whose view differs from its frame's first (paint must be pure)
static ui_scope_view_t drawn;
static const ui_menu_t *drawn_menu;
static unsigned draws, band, bands_differ;
void spy_scope_draw(const ui_scope_view_t *v, const ui_menu_t *menu) {
    if (band++ && memcmp(&drawn, v, sizeof drawn)) bands_differ++;
    drawn = *v;
    drawn_menu = menu;
    draws++;
    ui_scope_draw(v, menu);
}

// The stubbed neighbours: what the tests steer
static bool autoset_on, selfcal_on, selfcal_box;
static int autoset_cancels, selfcal_keys;
static enum decode_proto proto;

bool autoset_active(void) { return autoset_on; }
void autoset_cancel(void) {
    autoset_on = false;
    autoset_cancels++;
}
void autoset_start(uint32_t now) { (void)now, autoset_on = true; }
bool autoset_poll(uint32_t now, char *toast, size_t n) { return (void)now, (void)toast, (void)n, false; }
int autoset_progress(void) { return 500; }
bool selfcal_active(void) { return selfcal_on; }
void selfcal_cancel(void) { selfcal_on = false; }
bool selfcal_poll(uint32_t now) { return (void)now, false; }
int selfcal_progress(void) { return 500; }
const char *selfcal_title(void) { return "Zero offset 1/10"; }
void selfcal_ui_ask(void) {}
void selfcal_ui_results(void) {}
void selfcal_ui_reset_ask(void) {}
bool selfcal_ui_shown(void) { return selfcal_box; }
void selfcal_ui_key(int key, uint32_t now) { (void)key, (void)now, selfcal_keys++; }
bool selfcal_ui_start(enum selfcal_step step, uint32_t now, bool from_menu) {
    return (void)step, (void)now, (void)from_menu, false;
}
void selfcal_ui_finished(uint32_t now) { (void)now; }
void selfcal_ui_cancelled(void) {}
static bool fpga_on, fpga_box;  // the FPGA image's install, its box
static int fpga_keys;
bool gateware_ui_writing(void) { return fpga_on; }
void gwi_status(struct gwi_status *st) { *st = (struct gwi_status){.state = GWI_BUSY, .target = GWI_FREEHDS, .permille = 500, .msg = ""}; }
void gateware_ui_ask(void) {}
bool gateware_ui_shown(void) { return fpga_box; }
void gateware_ui_key(int key, uint32_t now) { (void)key, (void)now, fpga_keys++; }
void gateware_ui_poll(void) {}

static uint32_t stat_baud;  // the last decode's rate, for the tag
static bool stat_inv;       // and that CAN read the other way round
static unsigned nlabels, label_w = 10;  // and its frames in view, LABEL_W columns each from 0
enum decode_proto decode_proto(void) { return proto; }
void decode_set_proto(enum decode_proto p) { proto = p; }
static unsigned decodes;  // decode_capture calls
int decode_capture(void) {
    decodes++;
    return 0;
}
static unsigned capture_id;
void decode_status(struct decode_status *s) {
    memset(s, 0, sizeof *s);
    s->captures = capture_id;
    s->rate_hz = 1000000;
    s->proto = proto;
    s->baud = stat_baud;
    s->inverted = stat_inv;
    if (nlabels) s->state = DECODE_OK;
}
static struct dec_item candidate;
static struct dec_item packet[26];
unsigned decode_items(const struct dec_item **items) {
    if (proto == DECODE_DMX) {
        *items = packet;
        return 26;
    }
    *items = &candidate;
    return candidate.flags ? 1 : 0;
}
void decode_item_text(char *out, size_t cap, const struct dec_item *it, enum decode_proto p) {
    (void)cap, (void)it, (void)p, out[0] = 0;
}
void decode_label_text(char *out, size_t cap, const struct dec_label *l, enum decode_proto p) {
    (void)cap;
    strcpy(out, p == DECODE_I2C ? "50W" : p != DECODE_CAN ? "4F" : l->value % 4 == 0 ? "ID123" : l->value % 4 == 3 ? "CK62E2" : "48");
}
unsigned decode_labels(struct dec_label *out, unsigned max) {
    unsigned n = nlabels < max ? nlabels : max;
    for (unsigned i = 0; i < n; i++) out[i] = (struct dec_label){.x0 = (uint16_t)(i * 12), .x1 = (uint16_t)(i * 12 + label_w - 1), .value = i};
    return n;
}
uint32_t decode_baud(void) { return 0; }
void decode_set_baud(uint32_t baud) { (void)baud; }
static bool auto_rate = true;
bool decode_serial_auto(void) { return auto_rate; }
static int sda = 1;
int decode_sda(void) { return sda; }
void decode_set_sda(int ch) { sda = ch; }
int decode_source(void) { return 1; }
void decode_set_source(int ch) { (void)ch; }
bool decode_rx(void) { return false; }
void decode_set_rx(bool rx) { (void)rx; }
bool decode_ascii(void) { return false; }
void decode_set_ascii(bool on) { (void)on; }
static float deep[DEEP_BUF_LEN / sizeof(float)] __attribute__((aligned(8)));
static unsigned analysis_reads;
static bool emulate_groups;
static unsigned math_uart_polls, group_reads;
void uart_link_poll(void) { ++math_uart_polls; }
static bool equal_inputs;
static unsigned noise_width;
static bool stepped_response;
bool deep_hold(void) { return scope_pause(true); }
void deep_resume(bool held) { if (held) scope_pause(false); }
static bool metric_fixture, pulse_fixture;
int deep_read_at(int ch, int8_t *dst, uint32_t first, unsigned n) {
    analysis_reads++;
    if (noise_width) {
        // A repeatable, unclipped signal on each input, independent of read boundaries.
        for (unsigned i = 0; i < n; ++i) {
            uint32_t word = ((first + i) * 2654435761U + ch * 2246822519U);
            word = (word ^ (word >> 16)) * 3266489917U;
            dst[i] = (int8_t)((int)((word >> 8) % (2 * noise_width + 1)) - (int)noise_width);
        }
        return (int)n;
    }
    if (equal_inputs) {
        struct scope_channel c;
        scope_channel(ch, &c);
        for (unsigned i = 0; i < n; ++i) {
            int v = (first + i) % 100 < 50 ? 40 : -40;
            dst[i] = (int8_t)(c.rec_pos + v / (int)c.probe);
        }
        return (int)n;
    }
    if (pulse_fixture) {
        memset(dst, -50, n);
        memset(dst + 8, 50, 3);
        memset(dst + 40, 50, 60);
        memset(dst + 120, 0, 10);
        return (int)n;
    }
    if (metric_fixture) {
        for (unsigned i = 0; i < n; i++) dst[i] = (first + i + (ch == 1 ? 10U : 0U)) % 100U < 50U ? 50 : -50;
        return (int)n;
    }
    if (gen_sweeping()) {
        struct scope_window w;
        scope_window(&w);
        float cycles = (float)(gen_out_freq() / w.rate_hz);
        int amplitude = 80;
        if (stepped_response && ch == 2) {
            struct scope_channel c;
            scope_channel(2, &c);
            amplitude = c.range == 6 ? 20 : gen_out_freq() < 1500 ? 90 : 40;
        }
        for (unsigned i = 0; i < n; i++) dst[i] = (int8_t)(amplitude * genwave_sin_turns((float)i * cycles));
        return (int)n;
    }
    uint32_t seed = first + (unsigned)ch;
    for (unsigned i = 0; i < n; i++) {
        seed = seed * 1664525U + 1013904223U;
        dst[i] = (int8_t)((int)(seed >> 24) - 128);
    }
    return (int)n;
}
int deep_read_columns(int ch, int8_t *dst, uint32_t first, unsigned n, struct span *columns) {
    columns[0] = (struct span){127, -128};
    int got = deep_read_at(ch, dst, first, n);
    if (emulate_groups && !(n % 4) && got == (int)n) {
        ++group_reads;
        for (unsigned i = 0; i < n; i += 4) {
            struct span s = {127, -128};
            for (unsigned j = i; j < i + 4; ++j) {
                if (dst[j] < s.low) s.low = dst[j];
                if (dst[j] > s.high) s.high = dst[j];
            }
            columns[i / 4] = s;
        }
    }
    return got;
}
static bool may_read;  // the record buffer free
static unsigned deep_reads;
static uint32_t read_end;  // where the last Span Record read ended
int8_t *deep_buffer(void) { return (int8_t *)(void *)deep; }
bool deep_measure(int ch, uint32_t first, uint32_t end, float rate, float vdiv, int pos, struct wav_meas *m) {
    (void)ch, (void)first, (void)rate, (void)vdiv, (void)pos;
    deep_reads++;
    read_end = end;
    memset(m, 0, sizeof *m);
    if (metric_fixture) {
        m->v[0] = rate / 100;
        m->v[3] = 100 / rate;
        m->v[12] = 4 * vdiv;
        m->v[13] = (50 - pos) * vdiv / 25;
        m->v[14] = (-50 - pos) * vdiv / 25;
    }
    return true;
}
bool res_record_may_read(void) { return may_read; }
// refs.h over RAM (test_refs.c covers the flash)
static int8_t ref_pts[REF_SLOTS][REF_POINTS];
static struct ref_info ref_inf[REF_SLOTS];
static bool ref_held[REF_SLOTS];
static uint32_t ref_sig = 1;
bool refs_valid(unsigned n) { return n < REF_SLOTS && ref_held[n]; }
bool refs_info(unsigned n, struct ref_info *i) {
    if (!refs_valid(n)) return false;
    *i = ref_inf[n];
    return true;
}
enum ref_result refs_save(unsigned n, const struct ref_info *i, const int8_t *pts) {
    memcpy(ref_pts[n], pts, REF_POINTS);
    ref_inf[n] = *i;
    ref_held[n] = true;
    ref_sig++;
    return REF_OK;
}
enum ref_result refs_clear(unsigned n) {
    ref_held[n] = false;
    ref_sig++;
    return REF_OK;
}
bool refs_read(unsigned n, unsigned off, int8_t *buf, unsigned len) {
    if (!refs_valid(n) || off + len > REF_POINTS) return false;
    memcpy(buf, ref_pts[n] + off, len);
    return true;
}
uint32_t refs_signature(void) { return ref_sig; }

enum gen_shape gen_shape_now(void) { return GEN_SINE; }
bool gen_set_arb(int w) { return (void)w, true; }
int gen_arb(void) { return 0; }
bool gen_set_user(void) { return false; }  // no host table here
bool gen_user(void) { return false; }
static double sweep_hz;
bool gen_sweeping(void) { return sweep_hz > 0; }
bool gen_sweep_frequency(double hz) { sweep_hz = hz; return true; }
double gen_out_freq(void) { return gen_sweeping() ? sweep_hz : 1000; }
bool gen_set_load(unsigned ohm) { return (void)ohm, true; }
unsigned gen_load_ohm(void) { return 0; }
void gen_output(bool on) { (void)on; }
static bool gen_on;
static int lent;
bool gen_is_on(void) { return gen_on; }
bool gen_can_lend(void) { return true; }
bool gen_ramping(void) { return false; }
void gen_wait(void) {}
int gen_lent(void) { return lent; }
bool gen_lend(int mv) { return mv && gen_on ? false : (lent = mv, true); }
bool gen_present(void) { return true; }
bool gen_levels_fixed(void) { return false; }
double gen_freq(void) { return 1000; }
long gen_amplitude_mv(void) { return 1000; }
long gen_offset_mv(void) { return 0; }
int32_t gen_ui_value(uint8_t row) { return (void)row, 0; }
void gen_ui_apply(uint8_t row, int32_t v) { (void)row, (void)v; }
void gen_ui_shape(enum gen_shape s) { (void)s; }

int battery_percent(void) { return 80; }
bool battery_charging(void) { return false; }
bool powermgr_battery_low(void) { return false; }
bool usb_configured(void) { return false; }
bool uart_scpi_host_recent(uint32_t now_ms) { return (void)now_ms, false; }
static enum meter_func voltage_mode;
static int range_requests, auto_requests;
static int32_t meter_values[UI_METER_HV_LED + 1];
enum meter_func meter_target(void) { return voltage_mode; }
bool meter_busy(void) { return false; }
bool meter_confirm_current(enum meter_func f) { voltage_mode = f; return true; }
bool meter_select_background(enum meter_func f) { voltage_mode = f; return true; }
bool meter_autorange(void) { auto_requests++; return true; }
bool meter_range_step(void) { range_requests++; return true; }
int32_t meter_ui_setting(uint16_t id) { return meter_values[id]; }
void meter_ui_set_setting(uint16_t id, int32_t v) { meter_values[id] = v; }
static uint8_t meter_span;
uint8_t meter_ui_trend_span(void) { return meter_span; }
void meter_ui_set_trend_span(uint8_t span) { meter_span = span; }
void meter_ui_overlay(struct ui_scope_meter *out, bool graph) { (void)out, (void)graph; }
enum app_mode modes_current(void) { return MODE_SCOPE; }
void modes_send_palette(uint16_t cd) { (void)cd; }
void ui_time_begin(int screen) { (void)screen; }
void ui_time_end(int screen) { (void)screen; }
void lcd_frame_begin(void) { band = 0; }
void lcd_frame_rows(const uint8_t *rows, unsigned bytes) { (void)rows, (void)bytes; }
void lcd_frame_end(void) {}
void settings_defaults(void) {}
const char sysmenu_defaults_text[] = "Restore defaults?";
void sysmenu_init(const char *version) { (void)version; }
const char *sysmenu_about(void) { return ""; }
bool sysmenu_about_tick(const char *shown) { return (void)shown, false; }
bool sysmenu_get(uint16_t id, int32_t *v) { return (void)id, (void)v, false; }
bool sysmenu_set(uint16_t id, int32_t v) { return (void)id, (void)v, false; }

static uint32_t now = 10000;

// The next frame: past the screen's 50 ms between draws, redrawn even when nothing changed
static void frame(void) {
    now += 60;
    scope_ui_redraw();
    unsigned before = draws;
    scope_ui_poll(now);
    CHECK(draws > before, "a frame at %u ms", (unsigned)now);
}

static void key(int k) {
    now += 60;
    scope_ui_key(k, now);
}

// Back closes the decode table (View back to Strip); Auto Setup and a decoder that is off keep it
static void test_back_table(void) {
    proto = DECODE_UART;
    scope_ui_set_dec_table(true);
    frame();
    CHECK(drawn.dec_table && drawn.key_sel == 0, "the table is shown and owns the arrows");
    candidate = (struct dec_item){.start = 2, .end = 21, .flags = DEC_F_PARITY, .value = 65};
    nlabels = 1;
    key(KEY_F4);
    frame();
    CHECK(!strcmp(drawn.dec_rows[0].data, "41"), "raw HEX");
    key(KEY_F4);
    key(KEY_F4);
    frame();
    CHECK(drawn.dec_stats && !strcmp(drawn.dec_rows[2].time, "1") && !strcmp(drawn.dec_rows[8].time, "20"), "summary");
    proto = DECODE_DMX;
    packet[0] = (struct dec_item){.start = 4, .end = 103, .flags = DEC_F_START, .value = 90};
    packet[1] = (struct dec_item){.start = 104, .end = 147, .flags = DEC_F_ADDR, .value = 0xCC};
    for (unsigned i = 2; i < 26; i++) packet[i].start = packet[i].end = (uint16_t)(150 + i);
    packet[22].value = 0x12;
    packet[23].value = 0x34;
    key(KEY_F4);
    frame();
    CHECK(drawn.dec_stats && drawn.dec_nrows == 14 && !strcmp(drawn.dec_rows[6].time, "10") &&
          !strcmp(drawn.dec_rows[12].time, "1234"), "RDM MAB and PID");
    capture_id++;
    packet[12] = (struct dec_item){.flags = DEC_F_START, .start = 1004, .end = 1103};
    key(KEY_F4);
    frame();
    CHECK(drawn.dec_nrows == 2 && !strcmp(drawn.dec_count, "Log"), "two packets logged");
    key(KEY_F4);
    frame();
    CHECK(!strcmp(drawn.dec_rows[0].time, "2") && !strcmp(drawn.dec_rows[9].time, "1000") &&
          !strcmp(drawn.dec_rows[10].time, "1000.00"), "same record not repeated, BREAK rate");
    key(KEY_F4);
    memset(packet, 0, sizeof packet);
    proto = DECODE_UART;
    key(KEY_F3);
    frame();
    CHECK(!drawn.dec_stats && drawn.dec_rows[0].error, "alert navigation");
    candidate = (struct dec_item){0};
    nlabels = 0;
    key(KEY_BACK);
    frame();
    CHECK(!scope_ui_dec_table() && !drawn.dec_table, "Back: View is Strip again");
    CHECK(drawn.key_sel != 0, "the arrows are the soft key's again");

    scope_ui_set_dec_table(true);
    autoset_on = true;
    key(KEY_BACK);
    CHECK(autoset_cancels == 1 && scope_ui_dec_table(), "Back stops Auto Setup first, the table stays");
    key(KEY_BACK);
    CHECK(!scope_ui_dec_table(), "the next Back closes it");

    scope_ui_set_dec_table(true);
    proto = DECODE_OFF;
    key(KEY_BACK);
    CHECK(scope_ui_dec_table(), "no decoder: no table shown, Back leaves the setting");
    scope_ui_set_dec_table(false);
}

// The tag: UART's baud in full, CAN's bit rate as the Bit rate menu has it
static void test_tag(void) {
    static const struct {
        enum decode_proto p;
        uint32_t baud;
        const char *tag;
        bool inv;
    } t[] = {{DECODE_UART, 115200, "UART 115200", false}, {DECODE_CAN, 500000, "CAN 500k", false},
             {DECODE_CAN, 83333, "CAN 83.333k", false}, {DECODE_CAN, 1000000, "CAN 1M", false},
             {DECODE_CAN, 1250000, "CAN 1.25M", false}, {DECODE_CAN, 0, "CAN", false},
             {DECODE_CAN, 500000, "CAN 500k inv", true}, {DECODE_CAN, 123456, "CAN 123.456k inv", true}};
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        proto = t[i].p, stat_baud = t[i].baud, stat_inv = t[i].inv;
        frame();
        CHECK(!strcmp(drawn.decode, t[i].tag), "tag \"%s\", want \"%s\"", drawn.decode, t[i].tag);
    }
    proto = DECODE_OFF, stat_baud = 0, stat_inv = false;
}

// Running, the frames are listed from column 80, or from the end of a longer tag: the first one never lies under it
static void test_list(void) {
    static const struct {
        enum decode_proto p;
        uint32_t baud;
    } t[] = {{DECODE_IR, 0}, {DECODE_UART, 9600}, {DECODE_RS232, 921600}, {DECODE_MODBUS, 115200}, {DECODE_CAN, 83333}};
    struct scope_info si;
    scope_info(&si);
    CHECK(si.running, "running");
    nlabels = 20;
    unsigned longer = 0;
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        proto = t[i].p, stat_baud = t[i].baud;
        frame();
        int first = ui_scope_dec_first(drawn.decode), want = first > 80 ? first : 80, n = drawn.nlabels;
        longer += first > 80;
        CHECK(n >= (proto == DECODE_CAN ? 5 : 8) && n < 20 && drawn.labels[0].x0 == want, "%s: %d frames from %d", drawn.decode, n, drawn.labels[0].x0);
        CHECK(drawn.labels[n - 1].x1 <= 299 && drawn.labels[n - 1].x1 + (proto == DECODE_CAN ? 45 : 23) > 299, "%s: to %d", drawn.decode, drawn.labels[n - 1].x1);
        for (int k = 0; k < n; k++) {  // every text fits its box, and no box runs into the next
            const ui_dec_label_t *l = &drawn.labels[k];
            CHECK(gfx_text_width(l->text, &font_small) + 2 <= l->x1 - l->x0 + 1, "%s: %s in %d-%d", drawn.decode, l->text, l->x0, l->x1);
            CHECK(!k || l->x0 == l[-1].x1 + 3, "%s: box %d at %d", drawn.decode, k, l->x0);
        }
    }
    CHECK(longer > 0, "a tag past column 80");
    proto = DECODE_OFF, stat_baud = 0, nlabels = 0;
}

// Stopped, an I2C address without room for its R or W stands alone; with room, or running, it has it
static void test_narrow_address(void) {
    int full = gfx_text_width("50W", &font_small) + 2, bare = gfx_text_width("50", &font_small) + 2;
    CHECK(bare < full, "%d %d", bare, full);
    proto = DECODE_I2C, nlabels = 1, label_w = 10;
    frame();
    CHECK(!strcmp(drawn.labels[0].text, "50W"), "running: %s", drawn.labels[0].text);
    scope_run(false);
    for (int w = bare; w <= full; w++) {
        label_w = (unsigned)w;
        frame();
        CHECK(!strcmp(drawn.labels[0].text, w < full ? "50" : "50W"), "%d columns: %s", w, drawn.labels[0].text);
    }
    scope_run(true);
    proto = DECODE_OFF, nlabels = 0, label_w = 10;
}

// The cards: 4 s after an F-key or arrow, on whatever the clock reads, never after 2^31 ms without a key
static void test_cards_timer(void) {
    frame();
    CHECK(!drawn.cards, "no key yet: no cards");
    key(KEY_F1);
    uint32_t t0 = now;
    frame();
    CHECK(drawn.cards, "F1: the cards");
    now = t0 + 3950 - 60;  // frames 50 ms apart at least
    frame();
    CHECK(drawn.cards, "still at 3.95 s");
    now = t0 + 4000 - 60;
    frame();
    CHECK(!drawn.cards, "gone at 4 s");

    now = t0 + 0x80000000U;  // 24.8 days on, no key meanwhile
    frame();
    CHECK(!drawn.cards, "no cards by themselves after 2^31 ms");
    now = t0 + 0xC0000000U;
    frame();
    CHECK(!drawn.cards, "nor later");

    now = 0xFFFFF800U;  // a key 2 s before the clock wraps
    key(KEY_UP);
    t0 = now;
    now = 0xFFFFFFF0U;
    frame();
    CHECK(drawn.cards, "the cards before the wrap");
    now = t0 + 3000;  // past zero
    frame();
    CHECK(drawn.cards, "and after it");
    now = t0 + 4100;
    frame();
    CHECK(!drawn.cards, "gone 4 s after the key across the wrap");
    now = 10000;
}

// An FPGA image being written: its box, and no key does anything, Back included
static void test_fpga_install(void) {
    fpga_on = true;
    bool running = drawn.running;
    key(KEY_BACK);
    key(KEY_PLAY);
    key(KEY_SYSTEM);
    frame();
    CHECK(!strcmp(drawn.prog_title, "Writing the FPGA image") && drawn.progress == 500 && !drawn.cards, "the progress box");
    CHECK(drawn.running == running && scope_ui_state() == 0 && scope_ui_busy() && fpga_on, "the keys do nothing");
    fpga_on = false;
    fpga_box = true;
    scope_ui_msg("FPGA image", "done", NULL);
    key(KEY_F1);
    CHECK(fpga_keys == 1, "its box has the keys");
    fpga_box = false;
    scope_ui_msg_close();
    frame();
    CHECK(!drawn.prog_title[0], "gone");
}

// No cards under a message or progress box: the trim results' table reaches into their rows (UI_KEYS_Y)
static void test_cards_boxes(void) {
    selfcal_box = true;  // Trim results: selfcal_ui.c takes the keys, the box stays
    scope_ui_msg("Trim results", "CH1 ...", NULL);
    frame();
    int before = selfcal_keys;
    key(KEY_UP);
    key(KEY_F2);
    frame();
    CHECK(selfcal_keys == before + 2 && drawn.msg_title, "the box has the keys");
    CHECK(!drawn.cards, "an arrow or F-key under the box brings no cards");

    scope_ui_msg_close();
    selfcal_box = false;
    key(KEY_F1);
    frame();
    CHECK(drawn.cards, "the cards up");
    selfcal_box = true;
    scope_ui_msg("Trim results", "CH1 ...", NULL);
    frame();
    CHECK(drawn.msg_title && !drawn.cards, "a box opening takes the cards away");
    scope_ui_msg_close();
    selfcal_box = false;
    frame();
    CHECK(!drawn.cards, "and they stay away once it closes");

    scope_ui_msg("About", "", NULL);  // any key closes this one: that key brings no cards either
    frame();
    key(KEY_F1);
    frame();
    CHECK(!drawn.msg_title && !drawn.cards, "the key that closed the box");

    autoset_on = true;  // the progress box
    key(KEY_F1);
    key(KEY_RIGHT);
    frame();
    CHECK(drawn.prog_title[0] && !drawn.cards, "Auto Setup's box: no cards");
    autoset_on = false;
    frame();
    CHECK(!drawn.cards, "none after it");
}

// Span Record: the stopped record read whole, once a stop, a pan or not
static void test_span_record(void) {
    scope_run(false);
    scope_ui_set_span_record(true);
    may_read = true;
    deep_reads = 0;
    for (int k = 0; k < 3; k++, now += 500) frame();
    CHECK(deep_reads == 1 && read_end == 8000 && drawn.meas_record, "the record read once: %u reads", deep_reads);
    scope_set_hoff(100);
    for (int k = 0; k < 3; k++, now += 500) frame();
    CHECK(deep_reads == 1, "panned: %u reads", deep_reads);
    scope_set_hoff(0);
    scope_ui_set_span_record(false);
    may_read = false;
    scope_run(true);
}

// Under our backend: scope_ui.c's fill through refs_app_layer puts R1 and R2 in the slots (600 REF_DATA writes,
// REF_SHOW 3) and R3 on the frame; a Single armed turns the trace layer off: all three on the frame, REF_SHOW 0,
// nothing loaded; back on, the slots again without a load
static void test_refs_ours(void) {
    ours = true;
    scope_init();
    scope_ui_init("test");
    for (unsigned n = 0; n < 3; n++) {
        int8_t pts[REF_POINTS];
        memset(pts, (int)(20 * n) - 20, sizeof pts);
        struct ref_info i = {0, 1, 4, 0, 9, 0, 0, 0, 0, 0};
        CHECK(refs_save(n, &i, pts) == REF_OK, "R%u saved", n + 1);
        refs_app_show(n, true);
    }
    ref_data = 0;
    frame();
    CHECK(drawn.refs == 7 && drawn.ref_below == 3 && regs[0xD9] == 3 && ref_data == 600,
          "R1-R3: below %02X, REF_SHOW %u, %u REF_DATA writes", drawn.ref_below, regs[0xD9], ref_data);
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    frame();
    CHECK(regs[0x03] == 1 && drawn.ref_below == 0 && regs[0xD9] == 0 && ref_data == 600,
          "the layer off: below %02X, REF_SHOW %u", drawn.ref_below, regs[0xD9]);
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    frame();
    CHECK(regs[0x03] == 3 && drawn.ref_below == 3 && regs[0xD9] == 3 && ref_data == 600,
          "the layer on: below %02X, REF_SHOW %u, %u writes", drawn.ref_below, regs[0xD9], ref_data);
    for (unsigned n = 0; n < 3; n++) refs_app_show(n, false);
    ours = false;
}

// Review of 316c12f7: the decoder's tick reads no record while a capture over the shown one runs (ours, 64K) or a Stop
// waits for it; the fake's ACQ_STATUS never says ready, so it does run once the scope is stopped
static void test_decode_busy(void) {
    ours = true;
    scope_init();
    scope_settled();
    scope_ui_init("test");
    proto = DECODE_UART;
    scope_set_sweep(SCOPE_SWEEP_SINGLE);  // 64K
    for (int k = 0; k < 2000 && !scope_busy_ms(); k++) scope_poll();  // the attenuators settle (a ms a clock read)
    decodes = 0;
    for (int k = 0; k < 6; k++, now += 500) frame();
    CHECK(scope_busy_ms() && decodes == 0, "running: %u decodes during the capture", decodes);
    scope_run(false);
    struct scope_info si;
    scope_info(&si);
    for (int k = 0; k < 4; k++, now += 500) frame();
    CHECK(si.stopping && decodes == 0, "a Stop waiting: %u decodes", decodes);
    scope_run(false);
    for (int k = 0; k < 2; k++, now += 500) frame();
    CHECK(decodes > 0, "stopped: %u decodes", decodes);
    proto = DECODE_OFF;
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    ours = false;
}

// Review of c322ef60: a Stop that waits says so, armed with no trigger (Normal past its time) or finishing a capture
static void test_stop_toast(void) {
    ours = true;
    scope_init();
    scope_settled();
    scope_ui_init("test");
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    acq_status = 3;  // armed, no trigger
    for (int k = 0; k < 2000 && !scope_busy_ms(); k++) scope_poll();
    clock_ms += scope_fresh_ms() + 100;
    CHECK(scope_busy_ms() == UINT32_MAX, "armed past its time: %u ms", (unsigned)scope_busy_ms());
    scope_run(false);
    frame();
    CHECK(!strcmp(drawn.toast, "Waiting for trigger: Stop again to end"), "toast '%s'", drawn.toast);
    scope_run(false);
    frame();
    scope_set_sweep(SCOPE_SWEEP_AUTO);  // runs: the capture's own time, so the Stop says it is finishing
    for (int k = 0; k < 2000 && !scope_busy_ms(); k++) scope_poll();
    now += 2000;  // the last toast gone
    frame();
    scope_run(false);
    frame();
    CHECK(!strcmp(drawn.toast, "Waiting for capture: Stop again to end"), "toast '%s'", drawn.toast);
    scope_run(false);
    acq_status = 0;
    ours = false;
}

// Segments: their line while they run and stopped, Up and Down through them in Trigger mode, each decoded anew
// The top bar's rate: whole from 10 up unless an exact half, one decimal below (owner, 2026-12-20)
// A progress notice gives way to another toast while it is up, and replaces its own (FPGA install, owner 2026-12-21)
static void test_toast_free(void) {
    scope_ui_toast("Battery low", 100000);
    CHECK(!scope_ui_toast_free(100500) && scope_ui_toast_free(101600), "another toast up, then gone");
    scope_ui_toast("FPGA update 10 %: leave it on", 102000);
    CHECK(scope_ui_toast_free(102100), "its own notice may be replaced");
}

static void test_rate_shown(void) {
    ours = true;
    scope_init();
    scope_settled();
    scope_ui_init("test");
    static const struct { double s; const char *want; } t[] = {
        {1e-6, "250MS/s"}, {20e-6, "62.5MS/s"}, {50e-6, "31MS/s"}, {100e-6, "18MS/s"}, {200e-6, "9.6MS/s"}, {1e-3, "2MS/s"}};
    for (unsigned k = 0; k < sizeof t / sizeof t[0]; k++) {
        scope_set_timebase(timebase_find(t[k].s));
        for (int n = 0; n < 50; n++) scope_poll();
        frame();
        CHECK(!strcmp(drawn.rate, t[k].want), "%g s/div: '%s', not '%s'", t[k].s, drawn.rate, t[k].want);
    }
    ours = false;
}

static void test_segments(void) {
    ours = seg_core = true;
    scope_init();
    scope_settled();
    scope_ui_init("test");
    CHECK(scope_can_segments() && scope_set_segments_n(3) && scope_set_segments(true), "25 segments");
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    acq_status = 3;
    for (int k = 0; k < 2000; k++) scope_poll();
    seg_held = 12, seg_total = 12;
    frame();
    CHECK(!strcmp(drawn.seg, "12/25"), "running: '%s'", drawn.seg);
    seg_held = 25, seg_total = 4120;
    frame();
    CHECK(!strcmp(drawn.seg, "25 of 4120"), "a ring that went round: '%s'", drawn.seg);
    proto = DECODE_UART;
    scope_run(false);
    frame();
    CHECK(!strcmp(drawn.seg, "25/25  237.0369ms  +9.8765ms"), "stopped: '%s'", drawn.seg);
    if (sk_focus() != SK_TRIG) key(KEY_F3);
    unsigned before = decodes;
    key(KEY_UP);  // the newest already
    frame();
    CHECK(decodes == before && !strncmp(drawn.seg, "25/25", 5), "past the last: '%s', %u decodes", drawn.seg, decodes - before);
    key(KEY_DOWN);
    frame();
    CHECK(!strncmp(drawn.seg, "24/25  227.1603ms  +", 20) && decodes == before + 1, "Down: '%s', %u decodes", drawn.seg,
          decodes - before);
    CHECK(scope_segment_show(1, true), "all");
    frame();
    CHECK(!strcmp(drawn.seg, "1/25  0.000" UI_MICRO "s") && scope_ui_setting(UI_ACQ_SEG_SHOW) == 1, "the oldest: '%s'", drawn.seg);
    scope_ui_set_setting(UI_ACQ_SEG_SHOW, 0);
    CHECK(scope_ui_setting(UI_ACQ_SEG_SHOW) == 0 && scope_ui_setting(UI_ACQ_SEGS) == 4, "Show One, Segments 25");
    scope_ui_set_setting(UI_ACQ_SEGS, 7);
    CHECK(scope_segments_value(scope_segments()) == 200 && scope_segments_on(), "Segments 200");
    scope_ui_set_setting(UI_ACQ_SEGS, 0);
    CHECK(!scope_segments_on() && scope_ui_setting(UI_ACQ_SEGS) == 0, "Segments Off");
    scope_set_segments_n(SCOPE_SEGS_DEFAULT);
    proto = DECODE_OFF;
    acq_status = 0;
    ours = seg_core = false;
}

// The generator as the trigger's source and Trigger out: the rows' steps past what isn't there, what is refused and why
static void test_trigger_out(void) {
    clock_ms = now;  // the menu's toasts are timed by board_millis
    ours = seg_core = true;
    scope_init();
    scope_settled();
    scope_ui_init("test");
    frame();
    const ui_page_t *p = &ui_trigger_menu;
    CHECK(!strcmp(p->items[p->count - 1].name, "Trigger out"), "the page's last row: %s", p->items[p->count - 1].name);
    scope_ui_set_setting(UI_TRIG_SOURCE, 1);  // Next from CH1, CH2 off
    struct scope_trigger t;
    scope_trigger(&t);
    frame();
    CHECK(t.gen && scope_ui_setting(UI_TRIG_SOURCE) == 2 && !scope_ui_setting_enabled(UI_TRIG_LEVEL), "Gen");
    CHECK(drawn.trig_gen && !strcmp(drawn.trig_level, "Gen") && !strncmp(drawn.key_value[2], "Gen ", 4), "shown as '%s', '%s'",
          drawn.trig_level, drawn.key_value[2]);
    if (sk_focus() != SK_TRIG) key(KEY_F3);
    key(KEY_UP);
    frame();
    CHECK(!strcmp(drawn.toast, "Trigger source Gen: no level"), "toast '%s'", drawn.toast);
    scope_ui_set_setting(UI_TRIG_KIND, SCOPE_TK_PULSE);
    CHECK(scope_ui_setting(UI_TRIG_KIND) == SCOPE_TK_NTH, "Next from Edge: Nth edge");
    scope_ui_set_setting(UI_TRIG_KIND, SCOPE_TK_TIMEOUT);
    CHECK(scope_ui_setting(UI_TRIG_KIND) == SCOPE_TK_EDGE, "Previous from it: Edge");
    scope_ui_set_setting(UI_TRGOUT, TRIGOUT_COMP);
    CHECK(trigout() == TRIGOUT_COMP && (regs[0x3C] & 3) == 1 && regs[0x3D] == 625, "Comp: %04X", regs[0x3C]);
    scope_ui_set_setting(UI_TRGOUT, TRIGOUT_GEN);
    frame();
    CHECK(trigout() == TRIGOUT_COMP && !strcmp(drawn.toast, "Source Gen or Gen Out, not both"), "toast '%s'", drawn.toast);
    scope_ui_set_setting(UI_TRIG_SOURCE, 1);  // Previous from Gen, CH2 off
    CHECK(scope_ui_setting(UI_TRIG_SOURCE) == 0, "back to CH1");
    gen_on = true;
    scope_ui_set_setting(UI_TRGOUT, TRIGOUT_GEN);
    frame();
    CHECK(trigout() == TRIGOUT_COMP && !strcmp(drawn.toast, "Switch Gen Out off first"), "toast '%s'", drawn.toast);
    gen_on = false;
    scope_ui_set_setting(UI_TRGOUT, TRIGOUT_GEN);
    CHECK(trigout() == TRIGOUT_GEN && lent == 3300, "lent %d", lent);
    scope_ui_set_setting(UI_TRIG_SOURCE, 1);  // Gen refused: round to CH1, not stuck
    CHECK(scope_ui_setting(UI_TRIG_SOURCE) == 0, "CH1 still");
    trigout_end();
    CHECK(!lent && (regs[0x3C] & 3) == 0, "ended");
    ours = seg_core = false;
    scope_init();
    scope_ui_init("test");
    frame();
    CHECK(p->count == 8 && strcmp(p->items[p->count - 1].name, "Trigger out"), "stock's gateware: without");
}

// Trigger, Type UART: offered only with the image that has it; its rows' values, which are muted, and the words in the
// top bar and the toast while no baud rate is known, the rate is too high or Parity has no parity bit to look at
static const char *row_value(uint16_t id) {
    static char buf[24];
    for (unsigned i = 0; i < ui_trigger_menu.count; i++) {
        if (ui_trigger_menu.items[i].id == id) {
            return ui_menu_value(drawn_menu, &ui_trigger_menu.items[i], buf);
        }
    }
    return "no row";
}

static void test_uart_trigger(void) {
    clock_ms = now;
    ours = seg_core = true;
    scope_init();
    scope_settled();
    scope_ui_init("test");
    scope_ui_set_setting(UI_TRIG_KIND, SCOPE_TK_SERIAL);
    CHECK(scope_ui_setting(UI_TRIG_KIND) == SCOPE_TK_EDGE, "an older image: none");
    uart_core = true;
    scope_init();
    scope_settled();
    scope_ui_init("test");
    scope_set_coupling(SCOPE_TC_AC);
    scope_ui_set_setting(UI_TRIG_KIND, SCOPE_TK_SERIAL);
    frame();
    CHECK(drawn.trig_kind == SCOPE_TK_SERIAL && !strcmp(drawn.trig_level, "No baud") && !strncmp(drawn.toast, "No baud rate yet", 16),
          "'%s', toast '%s'", drawn.trig_level, drawn.toast);
    CHECK((regs[0x30] & 0xFF70) == 0, "the start bit's edge meanwhile: %04X", regs[0x30]);
    struct scope_serial_line l = {115200, 8, 0, false};
    scope_set_serial_line(&l);
    frame();
    CHECK((regs[0x30] & 0xFF71) == 0x70 && regs[0x37] == 0x3D12 && regs[0x38] == 4 && regs[0x3F] == 0x1B00 && strcmp(drawn.trig_level, "No baud"),
          "%04X, T2 %04X%04X, %04X", regs[0x30], regs[0x38], regs[0x37], regs[0x3F]);
    // Normal without a trigger: with Auto a hint after 3 s, said once; with a rate set none
    enum scope_sweep swept = (enum scope_sweep)scope_ui_setting(UI_TRIG_SWEEP);
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    scope_poll();  // sample READY before timing the wait, regardless of the previous capture
    for (int k = 0; k < 2; k++) {
        unsigned hints = 0;
        auto_rate = false;
        frame();  // the wait begins below
        auto_rate = k == 0;
        bool shown = false;
        for (uint32_t from = now; now - from < 8000; now += 100, clock_ms += 160) {  // frame() adds 60
            frame();
            bool hint = !strncmp(drawn.toast, "No trigger: Force", 17);
            CHECK(!hint || now - from >= 3000, "said after %u ms", (unsigned)(now - from));
            hints += hint && !shown;
            shown = hint;
        }
        CHECK(hints == (k == 0), "%u hints with %s", hints, k ? "a rate set" : "Auto");
        // A trigger and the next wait: not said again. Another rate: once more
        for (int again = 0; again < 2; again++) {
            struct scope_serial_line m = l;
            m.baud = 9600;
            if (again) scope_set_serial_line(&m);
            else scope_set_sweep(SCOPE_SWEEP_NORMAL);
            acq_status = again ? 0 : 0x1D;
            for (int j = 0; j < 5; j++) frame(), scope_poll();
            acq_status = 0;
            hints = 0, shown = false;
            for (uint32_t from = now; now - from < 8000; now += 100, clock_ms += 160) {
                frame();
                bool hint = !strncmp(drawn.toast, "No trigger: Force", 17);
                hints += hint && !shown;
                shown = hint;
            }
            CHECK(hints == (unsigned)(again && k == 0), "%u hints, again %d", hints, again);
        }
    }
    auto_rate = true;
    scope_set_sweep(swept);
    CHECK(scope_ui_setting_enabled(UI_SER_VALUE) && !scope_ui_setting_enabled(UI_SER_IDLE), "Value, no Idle");
    scope_ui_set_setting(UI_SER_VALUE, 0x41);
    CHECK(!strcmp(row_value(UI_SER_VALUE), "0x41") && !strcmp(row_value(UI_SER_BURST), "OFF"), "in hex, OFF");
    scope_ui_set_setting(UI_SER_BASE, 1);
    CHECK(!strcmp(row_value(UI_SER_VALUE), "'A'"), "a character");
    scope_ui_set_setting(UI_SER_VALUE, 0x0D);
    CHECK(!strcmp(row_value(UI_SER_VALUE), "0x0D"), "one that doesn't print");
    scope_ui_set_setting(UI_SER_QUAL, SCOPE_SQ_LESS);
    scope_ui_set_setting(UI_SER_BURST, 3);
    scope_ui_set_setting(UI_SER_IDLE, 2000);
    CHECK(scope_ui_setting_enabled(UI_SER_IDLE) && regs[0x3B] == 3 && regs[0x34] == 3 && regs[0x35] == 0xD090 && regs[0x36] == 3 &&
          regs[0x3F] == 0x1B0D && !strcmp(row_value(UI_SER_BURST), "3"), "the burst: %04X%04X", regs[0x36], regs[0x35]);
    scope_ui_set_setting(UI_SER_EVENT, SCOPE_SE_PARITY);
    CHECK(!scope_ui_setting_enabled(UI_SER_VALUE) && !scope_ui_setting_enabled(UI_SER_QUAL) && !scope_ui_setting_enabled(UI_SER_BASE), "muted");
    frame();
    CHECK(!strcmp(drawn.trig_level, "No parity") && !strncmp(drawn.toast, "No parity set", 13), "'%s'", drawn.trig_level);
    l.baud = 20000000;
    scope_set_serial_line(&l);
    frame();
    CHECK(!strcmp(drawn.trig_level, "Too fast"), "'%s'", drawn.trig_level);
    CHECK(!strcmp(row_value(UI_TRIG_COUPLING), "no row") && scope_ui_setting(UI_TRIG_COUPLING) == SCOPE_TC_AC, "Coupling kept, not shown");
    scope_ui_set_setting(UI_TRIG_KIND, SCOPE_TK_EDGE);
    frame();
    CHECK((regs[0x30] >> 8) != 0 && strcmp(drawn.trig_level, "Too fast"), "Edge again, AC");
    scope_set_coupling(SCOPE_TC_DC);
    static const struct scope_serial first = {SCOPE_SE_DATA, 0, 0, false, 0, SCOPE_SER_IDLE_US};
    CHECK(scope_set_serial(&first), "the defaults");
    ours = seg_core = uart_core = false;
    scope_init();
    scope_ui_init("test");
    frame();
}

// Trigger, Type I2C: offered only with the image that has it, refused with CH2 off; its rows, which are muted, what a host's
// masks look like and that a value set here drops them; the words in the top bar once CH2 is off
static void test_i2c_trigger(void) {
    clock_ms = now;
    ours = seg_core = uart_core = true;
    scope_init();
    scope_settled();
    scope_ui_init("test");
    scope_ui_set_setting(UI_TRIG_KIND, SCOPE_TK_I2C);
    CHECK(scope_ui_setting(UI_TRIG_KIND) == SCOPE_TK_EDGE, "an older image: none");
    i2c_core = true;
    scope_init();
    scope_settled();
    scope_ui_init("test");
    bool ch2 = scope_i2c_both();
    CHECK(scope_set_display(2, false), "CH2 off");
    static const struct scope_serial_line line = {115200, 8, 0, false};
    scope_set_serial_line(&line);  // else UART's own warning takes the toast's place
    scope_ui_set_setting(UI_TRIG_KIND, SCOPE_TK_I2C);  // Previous from Edge
    frame();
    CHECK(scope_ui_setting(UI_TRIG_KIND) == SCOPE_TK_SERIAL && !strcmp(drawn.toast, "I2C needs CH2 on"), "toast '%s'", drawn.toast);
    scope_ui_set_setting(UI_TRIG_KIND, SCOPE_TK_I2C);  // Next from UART
    CHECK(scope_ui_setting(UI_TRIG_KIND) == SCOPE_TK_EDGE, "past it, not stuck");
    CHECK(scope_set_display(2, true), "CH2 on");
    scope_ui_set_setting(UI_TRIG_KIND, SCOPE_TK_I2C);
    frame();
    CHECK(drawn.trig_kind == SCOPE_TK_I2C && (regs[0x30] & 0x74) == 0x70 && regs[0x3F] == 0x9900, "%04X %04X",
          regs[0x30], regs[0x3F]);
    CHECK(!strcmp(row_value(UI_I2C_EVENT), "Start") && !strcmp(row_value(UI_I2C_ADDR), "Any") && !strcmp(row_value(UI_I2C_DATA), "Any") &&
          !strcmp(row_value(UI_I2C_BYTE), "Any") && !strcmp(row_value(UI_I2C_SDA), "CH1") && !strcmp(row_value(UI_TRIG_COUPLING), "no row"), "at first");
    static const uint16_t rows[] = {UI_I2C_ADDR, UI_I2C_DIR, UI_I2C_ACK, UI_I2C_QUAL, UI_I2C_BYTE, UI_I2C_DATA};
    static const uint8_t live[] = {0, 0, 0, 7, 0x1F, 3};  // by event, a bit a row; Data's value muted under Any
    for (unsigned e = 0; e < 6; e++) {
        scope_ui_set_setting(UI_I2C_EVENT, (int32_t)e);
        for (unsigned i = 0; i < 6; i++) CHECK(scope_ui_setting_enabled(rows[i]) == (live[e] >> i & 1), "event %u row %u", e, i);
    }
    scope_ui_set_setting(UI_I2C_EVENT, SCOPE_IE_DATA);
    scope_ui_set_setting(UI_I2C_ADDR, 0x50);
    scope_ui_set_setting(UI_I2C_DIR, SCOPE_ID_READ);
    scope_ui_set_setting(UI_I2C_QUAL, 1 + SCOPE_SQ_GREATER);
    scope_ui_set_setting(UI_I2C_DATA, 0x34);
    scope_ui_set_setting(UI_I2C_BYTE, 2);
    scope_ui_set_setting(UI_I2C_ACK, SCOPE_IA_NACK);
    CHECK(regs[0x3F] == 0xDD34 && regs[0x37] == 0xFFA1 && regs[0x38] == 0xFF && regs[0x34] == 2 && regs[0x3B] == 2, "%04X %04X%04X %u %u",
          regs[0x3F], regs[0x38], regs[0x37], regs[0x34], regs[0x3B]);
    CHECK(!strcmp(row_value(UI_I2C_ADDR), "0x50") && !strcmp(row_value(UI_I2C_DATA), "0x34") && !strcmp(row_value(UI_I2C_BYTE), "2") &&
          scope_ui_setting_enabled(UI_I2C_DATA), "'%s'", row_value(UI_I2C_ADDR));
    struct scope_i2c v;
    scope_i2c(&v);
    v.addr_mask = 0x78, v.mask = 0xF0, v.value2 = 0x56, v.mask2 = 0xFF;
    CHECK(scope_set_i2c(&v) && !strcmp(row_value(UI_I2C_ADDR), "1010xxx"), "'%s'", row_value(UI_I2C_ADDR));
    CHECK(!strcmp(row_value(UI_I2C_DATA), "0011xxxx 56"), "'%s'", row_value(UI_I2C_DATA));
    scope_ui_set_setting(UI_I2C_DATA, 0x99);
    scope_ui_set_setting(UI_I2C_ADDR, UI_I2C_ADDR_ANY);
    scope_i2c(&v);
    CHECK(v.value == 0x99 && v.mask == 0xFF && !v.mask2 && !v.addr_mask && !strcmp(row_value(UI_I2C_ADDR), "Any"), "whole and alone");
    scope_ui_set_setting(UI_I2C_QUAL, 0);
    CHECK(!strcmp(row_value(UI_I2C_DATA), "Any") && !scope_ui_setting_enabled(UI_I2C_DATA), "any byte");
    scope_ui_set_setting(UI_I2C_SDA, 1);
    CHECK(sda == 2 && !strcmp(row_value(UI_I2C_SDA), "CH2"), "the decoder's SDA");
    sda = 1;
    CHECK(scope_set_display(2, false), "CH2 off");
    frame();
    CHECK(!strcmp(drawn.trig_level, "CH2 off") && !strncmp(drawn.toast, "CH2 is off", 10) && (regs[0x30] & 0x73) == 1, "'%s', '%s', %04X",
          drawn.trig_level, drawn.toast, regs[0x30]);
    CHECK(scope_set_display(2, true), "CH2 on");
    frame();
    CHECK(strcmp(drawn.trig_level, "CH2 off") && (regs[0x30] & 0x74) == 0x70, "again: '%s'", drawn.trig_level);
    static const struct scope_i2c first;
    CHECK(scope_set_i2c(&first) && scope_set_trig_kind(SCOPE_TK_EDGE) && scope_set_display(2, ch2), "back");
    ours = seg_core = uart_core = i2c_core = false;
    scope_init();
    scope_ui_init("test");
    frame();
}

// Review of c322ef60: a kind other than Edge at 100 ms/div takes triggered 8K records, which a read's restore (a full
// setup) restarts; the decoder's tick waits as the lease does, for a record begun after the last setup
static void test_decode_fresh(void) {
    ours = true;
    scope_init();
    scope_settled();
    scope_ui_init("test");
    struct scope_info si;
    scope_info(&si);
    unsigned tb = 0, tb0 = si.timebase;
    while (tb < scope_timebase_count() && strcmp(scope_timebase_name_of(tb), "100ms") != 0) tb++;
    CHECK(scope_set_trig_kind(SCOPE_TK_PULSE) && scope_set_timebase(tb), "Pulse at 100 ms/div");
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    acq_status = 0x1D;  // done, ready, triggered
    for (int k = 0; k < 2000 && !scope_has_record(); k++) scope_poll();
    acq_status = 3;  // the next capture under way, not over the record (8K)
    scope_run(true);  // a full setup
    uint32_t fresh = scope_fresh_ms();
    CHECK(scope_has_record() && scope_busy_ms() == 0 && fresh > 2000, "a record, nothing busy, fresh %u ms",
          (unsigned)fresh);
    proto = DECODE_UART;
    decodes = 0;
    for (uint32_t t = 0; t + 1000 < fresh; t += 500, now += 500, clock_ms += 500) frame();
    CHECK(decodes == 0, "%u decodes before a record could be in", decodes);
    for (int k = 0; k < 4; k++, now += 500, clock_ms += 500) frame();
    CHECK(decodes > 0, "then %u decodes", decodes);
    proto = DECODE_OFF;
    acq_status = 0;
    CHECK(scope_set_trig_kind(SCOPE_TK_EDGE) && scope_set_timebase(tb0), "Edge again");
    ours = false;
}

// Review of 3b7d0776, under our backend: a host changing the trigger kind while Lower's number editor is open left it
// on another row of the new kind's page. The rows follow once the editor closes, on the same setting where it stays.
static void test_trig_rows_editing(void) {
    ours = true;
    scope_init();
    scope_ui_init("test");
    CHECK(scope_set_trig_kind(SCOPE_TK_PULSE), "Pulse");
    frame();
    key(KEY_SYSTEM);
    key(KEY_DOWN);
    key(KEY_DOWN);
    key(KEY_RIGHT);  // Trigger: Type, Source, Polarity, Level, When, Lower
    for (int k = 0; k < 5; k++) key(KEY_DOWN);
    key(KEY_RIGHT);
    frame();
    const ui_item_t *it = ui_menu_item(drawn_menu);
    CHECK(drawn_menu->editing && it && it->id == UI_TRIG_TLOW, "Lower's editor open: row %s", it ? it->name : "-");
    CHECK(scope_set_trig_kind(SCOPE_TK_TIMEOUT), "a host's Timeout");
    frame();
    it = ui_menu_item(drawn_menu);
    CHECK(drawn_menu->editing && it && it->id == UI_TRIG_TLOW && !strcmp(it->name, "Lower"),
          "still Lower's editor under it: row %s", it ? it->name : "-");
    key(KEY_UP);
    key(KEY_F1);  // done: the lower time a step up
    frame();
    it = ui_menu_item(drawn_menu);
    CHECK(!drawn_menu->editing && it && it->id == UI_TRIG_TLOW && !strcmp(it->name, "Time"),
          "then Timeout's rows, on Time: row %s", it ? it->name : "-");
    key(KEY_BACK);
    key(KEY_BACK);
    CHECK(scope_set_trig_kind(SCOPE_TK_EDGE) && scope_set_trig_time(false, SCOPE_TRIG_LOW_NS), "back to Edge");
    frame();
    ours = false;
}

// The Trig key: rising, falling and, under our backend with a type that has it, either
static void test_quick_keys(void) {
    ours = true;
    scope_init();
    scope_settled();
    scope_ui_init("test");
    scope_run(true);
    scope_set_display(1, true);
    scope_set_display(2, false);
    scope_set_source(1);
    sk_select(1);
    enum sk_focus focus = sk_focus();
    key(KEY_CH12);
    key(KEY_CH12);
    frame();
    CHECK(sk_channel() == 2 && !drawn.ch[1].on && !strcmp(drawn.key_value[0], "OFF"), "select hidden CH2");
    scope_ui_hold(KEY_CH12, now);
    frame();
    CHECK(drawn.ch[1].on && drawn.trig_ch == 1 && sk_channel() == 2, "enable CH2 independently");
    scope_set_pos(1, 10);
    scope_set_pos(2, -20);
    key(KEY_BACK);
    CHECK(sk_focus() == focus, "quick menu preserves arrow focus");
    key(KEY_F2);
    scope_ui_hold(KEY_F2, now);
    frame();
    CHECK(drawn.ch[0].pos == 10 && drawn.ch[1].pos == 0, "zero only CH2");
    scope_ui_hold(KEY_MEASURE, now);
    frame();
    CHECK(drawn.meas_ch == 2 && drawn.readouts && drawn.trig_ch == 1, "selected CH2 measurement, trigger CH1");
    key(KEY_BACK);
    key(KEY_CH12);
    key(KEY_F1);
    scope_ui_hold(KEY_CH12, now);
    frame();
    CHECK(!drawn.ch[0].on && drawn.ch[1].on && sk_channel() == 2 && drawn.trig_ch == 2 && drawn.meas_ch == 2,
          "hiding trigger source moves to visible channel");
    CHECK((regs[0xD0] & 3) == 2 && !scope_set_source(1) && !scope_i2c_both(), "CH2 mask and sources");
    scope_ui_hold(KEY_CH12, now);
    frame();
    CHECK(drawn.ch[0].on && !drawn.ch[1].on && sk_channel() == 1, "last channel swaps");
    key(KEY_HOR);
    scope_set_timebase(10);
    key(KEY_UP);
    struct scope_info si;
    scope_info(&si);
    CHECK(si.timebase == 9, "HOR zoom in: %u", si.timebase);
    key(KEY_DOWN);
    scope_info(&si);
    CHECK(si.timebase == 10, "HOR zoom out");
    key(KEY_LEFT);
    scope_ui_hold(KEY_HOR, now);
    CHECK(scope_hoff() == 0, "horizontal home");
    scope_set_hoff(15);
    acq_status = 0x1D;
    for (int k = 0; k < 2000; k++) scope_poll();
    scope_stop_now();
    CHECK(scope_can_zoom(), "captured a zoomable record");
    key(KEY_UP);
    key(KEY_RIGHT);
    scope_ui_hold(KEY_HOR, now);
    scope_info(&si);
    CHECK(!si.running && si.timebase == 10 && scope_hoff() == 15, "restore stopped record %u, %d", si.timebase, (int)scope_hoff());
    CHECK(!scope_set_display(1, false), "retain the only trace in a CH1 capture");
    acq_status = 0;
    scope_run(true);
    scope_set_hoff(0);
    key(KEY_BACK);
    scope_ui_set_menu_first(true);
    key(KEY_TRIG);
    CHECK(scope_ui_state() >> 16 == ui_trigger_menu.items[0].id, "trigger menu first");
    key(KEY_CH12);
    key(KEY_CH12);
    CHECK(scope_ui_state() >> 16 == UI_CH2_ON, "channel menu changes target");
    key(KEY_CH12);
    key(KEY_BACK);
    scope_ui_set_menu_first(false);
    scope_set_pos(1, 0);
    key(KEY_SYSTEM);
    key(KEY_UP);  // System
    key(KEY_UP);  // Meter
    key(KEY_RIGHT);
    CHECK(scope_ui_state() >> 16 == UI_MEAS_DMM, "Meter opens Display");
    key(KEY_RIGHT);
    key(KEY_RIGHT);
    CHECK(scope_ui_meter_display() == SCOPE_DMM_TREND, "enable background trend");
    key(KEY_DOWN);
    key(KEY_RIGHT);
    CHECK(voltage_mode == METER_ACV, "select AC V");
    key(KEY_DOWN);
    key(KEY_RIGHT);
    key(KEY_DOWN);
    key(KEY_RIGHT);
    CHECK(auto_requests == 1 && range_requests == 1, "range actions");
    key(KEY_DOWN);
    key(KEY_RIGHT);
    CHECK(meter_span == 1, "shared trend span");
    key(KEY_DOWN);
    key(KEY_RIGHT);
    CHECK(!scope_ui_setting_enabled(UI_METER_LOG), "no foreground logging from scope");
    key(KEY_DOWN);
    key(KEY_RIGHT);
    CHECK(meter_values[UI_METER_LOGINT] == 1, "shared meter settings");
    frame();
    CHECK(drawn.running, "meter settings leave acquisition running");
    key(KEY_BACK);
    key(KEY_BACK);
    key(KEY_BACK);
    for (int id = UI_BG_RES; id <= UI_BG_CAP; id++) {
        scope_ui_run_row((uint16_t)id);
        CHECK(voltage_mode == (enum meter_func)(METER_OHM + id - UI_BG_RES), "background test %d", id);
    }
    scope_ui_run_row(UI_BG_HZ);
    CHECK(voltage_mode == METER_FREQ && !scope_ui_setting_enabled(UI_DMM_STEP), "frequency has no range");
    scope_ui_run_row(UI_BG_DCV);
    CHECK(voltage_mode == METER_DCV, "return to voltage");
    scope_ui_run_row(UI_BG_DCA);
    CHECK(scope_ui_current_prompt() && voltage_mode == METER_DCV, "no shunt on entry");
    key(KEY_BACK);
    CHECK(!scope_ui_current_prompt() && voltage_mode == METER_DCV, "cancel current");
    for (int id = UI_BG_DCA; id <= UI_BG_ACMA; id++) {
        scope_ui_run_row((uint16_t)id);
        key(KEY_F3);
        CHECK(voltage_mode == (enum meter_func)(METER_DCA + id - UI_BG_DCA), "confirmed current %d", id);
        scope_ui_run_row(UI_BG_DCV);
    }
    scope_ui_set_meter_display(SCOPE_DMM_OFF);
    CHECK(!scope_ui_setting_enabled(UI_BG_CAP), "disabled overlay blocks passive tests");
    ours = false;
}

static void test_trig_key(void) {
    static const enum scope_edge both[4] = {SCOPE_EDGE_FALL, SCOPE_EDGE_EITHER, SCOPE_EDGE_RISE, SCOPE_EDGE_FALL};
    static const enum scope_edge two[4] = {SCOPE_EDGE_FALL, SCOPE_EDGE_RISE, SCOPE_EDGE_FALL, SCOPE_EDGE_RISE};
    for (int k = 0; k < 4; k++) {  // stock's; our Edge, Runt, Pulse
        ours = k > 0;
        scope_init();
        scope_ui_init("test");
        static const enum scope_trig_kind kinds[4] = {SCOPE_TK_EDGE, SCOPE_TK_EDGE, SCOPE_TK_RUNT, SCOPE_TK_PULSE};
        CHECK(scope_set_trig_kind(kinds[k]) && scope_set_edge(SCOPE_EDGE_RISE), "kind %d", (int)kinds[k]);
        const enum scope_edge *want = k == 1 || k == 2 ? both : two;
        for (int i = 0; i < 4; i++) {
            struct scope_trigger t;
            if (!i) key(KEY_TRIG);
            key(KEY_F2);
            frame();
            scope_trigger(&t);
            CHECK(t.edge == want[i] && drawn.trig_edge == want[i], "case %d, press %d: edge %d", k, i + 1, (int)t.edge);
        }
        key(KEY_BACK);
        scope_set_edge(SCOPE_EDGE_RISE);
        scope_set_trig_kind(SCOPE_TK_EDGE);
    }
    ours = false;
}

static uint32_t uv1(void) {
    struct scope_channel c;
    scope_channel(1, &c);
    return c.uv;
}

// Channel > Fine: muted under stock's; under ours the V/div row steps and names it, F1 and the cursors follow, the level's
// marker sits where the trace is drawn, a host's CHAN1:CONT SCALE names a step, and a fixed reference is as it was seen
static void test_fine_vdiv(void) {
    ours = false;
    scope_init();
    CHECK(!scope_ui_setting_enabled(UI_CH1_FINE) && !scope_ui_setting_enabled(UI_CH2_FINE), "stock's: muted");
    ours = true;
    scope_init();
    scope_ui_init("test");
    scope_set_probe(1, 1);
    scope_set_range_ch(1, 6);
    CHECK(scope_ui_setting_enabled(UI_CH1_FINE), "ours has it");
    scope_ui_set_setting(UI_CH1_FINE, 1);
    CHECK(scope_ui_setting(UI_CH1_FINE) == 1 && scope_ui_setting(UI_CH2_FINE) == 0, "CH1's switch");
    key(KEY_SYSTEM), key(KEY_F1);  // Settings, Channel 1: its first row is V/div
    key(KEY_RIGHT), key(KEY_RIGHT);
    CHECK(uv1() == 1200000 && scope_ui_setting(UI_CH1_VDIV) == 6, "the row steps: %u uV", (unsigned)uv1());
    key(KEY_LEFT), key(KEY_LEFT), key(KEY_LEFT);
    CHECK(uv1() == 990000, "and back: %u uV", (unsigned)uv1());
    scope_set_vdiv_uv(1, 10500);
    key(KEY_LEFT), key(KEY_LEFT);  // the list's first name: Left there is its last
    CHECK(uv1() == 10000, "10.5 mV, Left twice: %u uV", (unsigned)uv1());
    key(KEY_BACK), key(KEY_BACK);
    scope_ui_set_setting(UI_CH1_VDIV, 7);  // the neighbour of the name shown, all the same a step
    CHECK(uv1() == 2000000, "a host's step: %u uV", (unsigned)uv1());

    CHECK(scope_set_vdiv_uv(1, 2100000) && scope_set_pos(1, 10), "2.1 V/div");
    scope_set_trigger_uv(4200000);  // 2 div over 0 V
    key(KEY_F1);
    frame();
    CHECK(strstr(drawn.key_value[0], "2.1V") && drawn.trig_y == 60 && drawn.ch[0].pos == 10, "F1 %s, the level's marker at %d",
          drawn.key_value[0], drawn.trig_y);
    sk_cursors_set(true);
    frame();
    CHECK(drawn.cursors && drawn.cur_v_per_count > 0.0839f && drawn.cur_v_per_count < 0.0841f, "a row is %g V", (double)drawn.cur_v_per_count);
    sk_cursors_set(false);

    // R1 taken at 2.1 V/div from the 5 V range at +10: fixed, magnified about its 0 V; following, by the volts
    struct ref_info i = {0, 1, 8, 0, 9, 10, 0, 0, 0, (uint16_t)vdiv_code(true, 2100000)};
    int8_t pts[REF_POINTS] = {0};
    CHECK(refs_save(0, &i, pts) == REF_OK, "R1");
    float gain;
    int16_t from, to;
    refs_app_set_follow(0, false);
    refs_app_scale(0, &gain, &from, &to);
    CHECK(gain > 2.380f && gain < 2.382f && from == 10 && to == 10, "fixed: %g, %d to %d", (double)gain, from, to);
    refs_app_set_follow(0, true);
    scope_set_vdiv_uv(1, 4000000), scope_set_pos(1, -5);
    refs_app_scale(0, &gain, &from, &to);
    CHECK(gain == 1.25f && from == 10 && to == -5, "following at 4 V/div: %g, %d to %d", (double)gain, from, to);
    char text[32];
    refs_app_text(text, 0, REF_OK, true);
    CHECK(!strncmp(text, "Saved R1: CH1 2.1V ", 19), "%s", text);
    i.v_fine = (uint16_t)vdiv_code(true, 1100000);  // not of its range: as an older build's
    refs_save(0, &i, pts);
    refs_app_set_follow(0, false);
    refs_app_scale(0, &gain, &from, &to);
    CHECK(gain == 1 && from == 0 && to == 0, "another range's value isn't used");
    refs_app_show(0, false);
    scope_ui_set_setting(UI_CH1_FINE, 0);
    CHECK(uv1() == 5000000, "off at 4 V: %u uV", (unsigned)uv1());
    scope_set_pos(1, 0);
    scope_set_trigger_uv(0);
    scope_set_range_ch(1, 6);
    ours = false;
}

static void check_spectrum_footer(void) {
    int edge_ink = 0, marker_ink = 0;
    for (int y = 185; y < 198; y++) {
        for (int x = 32 + ANALYSIS_COLS - 6; x < 32 + ANALYSIS_COLS; x++)
            edge_ink += gfx_get(x, y) == UI_MUTED;
    }
    for (int y = 198; y < 204; y++) {
        for (int x = 12; x < 60; x++) marker_ink += gfx_get(x, y) == UI_WHITE;
    }
    CHECK(edge_ink && marker_ink, "frequency axis ends at plot edge, marker fits above soft keys");
}

static void check_spectrum_bars(int start) {
    // The crosshair must not erase even a one-pixel bar on Map 1.
    int marker = 0;
    for (int i = 0; i < ANALYSIS_COLS; i++) {
        int x = 32 + i, top = scope_work.fft.tops[i];
        marker += gfx_get(x, start - 2) == UI_PINK;
        int y = top;
        while (y <= 184 && gfx_get(x, y) == UI_CH2) ++y;
        CHECK(top >= start && top <= 184 && y == 185, "FFT bar %d from %d interrupted at %d", i, top, y);
    }
    CHECK(marker == 1, "one visible spectrum marker above the bars");
}

static void test_analysis(void) {
    ours = true;
    scope_init();
    scope_settled();
    scope_ui_init("test");
    scope_set_timebase(timebase_find(0.0001));
    scope_set_display(2, true);
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    may_read = gen_on = true;
    acq_status = 3;
    for (int i = 0; i < 2000; i++) scope_poll();
    scope_ui_run_row(UI_PLOT_BASE + ANALYSIS_BODE);
    CHECK(analysis_active() && !gen_sweeping(), "Bode waits for F1");
    key(KEY_F1);
    analysis_update(clock_ms);
    CHECK(gen_sweeping(), "Bode started");
    key(KEY_F3);
    CHECK(!gen_sweeping(), "sweep cancelled");
    key(KEY_F1);
    analysis_update(clock_ms);
    CHECK(gen_sweeping(), "sweep restarted");
    analysis_update(clock_ms + 6001);
    CHECK(!gen_sweeping(), "sweep timeout");
    struct scope_info original;
    scope_info(&original);
    key(KEY_F2);
    key(KEY_F1);
    analysis_update(clock_ms);
    struct scope_info temporary;
    scope_info(&temporary);
    CHECK(gen_sweeping() && temporary.timebase != original.timebase, "wide sweep changes timebase");
    int32_t offset = scope_hoff_setting();
    analysis_saved_window(&temporary.timebase, &offset);
    CHECK(temporary.timebase == original.timebase, "settings keep original timebase");
    key(KEY_F3);
    scope_info(&temporary);
    CHECK(temporary.timebase == original.timebase && !gen_sweeping(), "cancel restores timebase");
    key(KEY_BACK);
    CHECK(!analysis_active(), "Back closes analysis");
    proto = DECODE_UART;
    scope_ui_set_setting(UI_SEARCH_MODE, 1);
    scope_ui_run_row(UI_SEARCH_START);
    CHECK(scope_ui_setting(UI_TRIG_SWEEP) == SCOPE_SWEEP_SINGLE, "search armed");
    key(KEY_BACK);
    CHECK(scope_ui_setting(UI_TRIG_SWEEP) == SCOPE_SWEEP_AUTO, "search cancelled");
    scope_ui_run_row(UI_SEARCH_START);
    for (int hit = 0; hit < 2; hit++) {
        candidate.flags = hit ? DEC_F_FRAMING : DEC_F_START;
        acq_status = 3;
        for (int i = 0; i < 100; i++) scope_poll();
        acq_status = 0x1D;
        for (int i = 0; i < 100; i++) scope_poll();
        scope_ui_poll(clock_ms);
        struct scope_info si;
        scope_info(&si);
        CHECK(si.running == !hit, "search running after candidate %d", hit);
    }
    CHECK(scope_ui_dec_table() && scope_ui_setting(UI_TRIG_SWEEP) == SCOPE_SWEEP_AUTO, "match held");
    proto = DECODE_DMX;
    packet[0].flags = DEC_F_ADDR;
    packet[0].value = 0xCC;
    packet[1].value = 1;
    packet[2].value = 24;
    for (int i = 0; i < 6; i++) packet[9 + i].value = (unsigned)i + 1;
    packet[16].value = 2;
    packet[20].value = 0x21;
    packet[21].value = 0x12;
    packet[22].value = 0x34;
    scope_ui_set_setting(UI_SEARCH_PID, 0x1234);
    scope_ui_set_setting(UI_SEARCH_UID_HI, 0x010203);
    scope_ui_set_setting(UI_SEARCH_UID_LO, 0x040506);
    for (unsigned m = MATCH_RDM; m < MATCH_COUNT; m++) {
        packet[20].value = m == MATCH_DISCOVERY ? 0x10 : 0x21;
        scope_ui_set_setting(UI_SEARCH_MODE, (int32_t)m);
        scope_ui_run_row(UI_SEARCH_START);
        for (int hit = 0; hit < 2; hit++) {
            packet[25].flags = DEC_F_STOP | (hit ? 0 : DEC_F_PARITY);
            acq_status = 3;
            for (int i = 0; i < 100; i++) scope_poll();
            acq_status = 0x1D;
            for (int i = 0; i < 100; i++) scope_poll();
            scope_ui_poll(clock_ms);
            struct scope_info si;
            scope_info(&si);
            CHECK(si.running == !hit, "RDM match %u after candidate %d", m, hit);
        }
    }
    static uint8_t pixels[GFX_FRAME_BYTES];
    gfx_init(pixels);
    scope_ui_set_setting(UI_MATH_MODE, 1);
    CHECK(!decode_proto() && scope_ui_setting_enabled(UI_MATH_WINDOW), "FFT replaces decoder workspace");
    analysis_reads = 0;
    clock_ms += 400;
    scope_ui_poll(clock_ms);
    CHECK(!analysis_active() && drawn.math_trace && analysis_reads == 1, "FFT on normal screen");
    CHECK(analysis_export() > 0, "overlay FFT is available for export");
    scope_ui_set_setting(UI_MATH_POS, -1);
    scope_ui_set_setting(UI_MATH_SCALE, 1);
    clock_ms += 400;
    scope_ui_poll(clock_ms);
    CHECK(analysis_reads == 1, "stopped FFT position and scale reuse the capture");
    gfx_init(pixels);
    ui_scope_draw(&drawn, NULL);
    int ink = 0, runs_end;
    for (int y = UI_GRID_Y; y < UI_GRID_Y + UI_GRID_H; y++) {
        for (int x = UI_TRACE_X0; x < UI_TRACE_X0 + 300; x++) ink += gfx_get(x, y) == UI_VIOLET;
    }
    CHECK(drawn.pixel_frame && ink >= 250, "FreeHDS frame with visible M trace, %d pixels", ink);
    scope_ui_run_row(UI_MATH_OPEN);
    CHECK(analysis_active(), "M opens the selected standalone plot");
    scope_ui_key(KEY_BACK, clock_ms);
    CHECK(!analysis_active() && scope_ui_setting(UI_MATH_MODE) == 1, "Back retains M");
    for (int m = 2; m <= 5; m++) {
        scope_ui_set_setting(UI_MATH_MODE, m);
        CHECK(!scope_ui_setting_enabled(UI_MATH_WINDOW) && scope_ui_setting_enabled(UI_MATH_SOURCE) == (m >= 4),
              "M source rules %d", m);
        clock_ms += 400;
        scope_ui_poll(clock_ms);
        CHECK(!analysis_active() && scope_work_in_analysis && drawn.math_trace, "M operation %d", m);
    }
    scope_ui_set_setting(UI_DEC_PROTO, DECODE_UART);
    CHECK(!scope_work_in_analysis && !scope_ui_setting(UI_MATH_MODE), "decoder reclaims workspace");
    scope_ui_set_setting(UI_DEC_PROTO, DECODE_OFF);
    gfx_init(pixels);
    for (int mode = 0; mode < ANALYSIS_BODE; mode++) {
        analysis_open((enum analysis_mode)mode, 1);
        analysis_reads = 0;
        // A gain measurement needs a coherent tone on both inputs. Independent noise can give a level error.
        metric_fixture = mode == ANALYSIS_GAIN;
        CHECK(analysis_update(clock_ms) && analysis_reads, "mode %d reads a stopped record", mode);
        metric_fixture = false;
        for (int lang = UI_EN; lang <= UI_ZH_CN; lang++) {
            ui_language = (enum ui_language)lang;
            analysis_draw();
            int end, runs = lcd_runs(pixels, &end);
            CHECK(scope_has_pixel_frame(), "full frame backend for analysis %d", mode);
            if (mode == ANALYSIS_ADD || mode == ANALYSIS_FFT)
                CHECK(runs > LCD_RUNS_MAX, "unthinned FreeHDS plot %d uses %d runs", mode, runs);
            if (mode == ANALYSIS_FFT || mode == ANALYSIS_GAIN) check_spectrum_footer();
        }
        if (mode == ANALYSIS_FFT) {
            check_spectrum_bars(104);
            struct scope_window w;
            scope_window(&w);
            for (int x = 0; x < ANALYSIS_COLS; x++) {
                struct span span = scope_work.fft.trace[x];
                int8_t *a = deep_buffer() + 4 * x;
                int lo = a[0], hi = a[0];
                for (int j = 1; j < 4; j++) {
                    if (a[j] < lo) lo = a[j];
                    if (a[j] > hi) hi = a[j];
                }
                CHECK(span.low == lo && span.high == hi, "FFT column %d extrema", x);
                CHECK(gfx_get(32 + x, 56 - hi * 6 / 25) == UI_CH1, "FFT trace at %d", x);
            }
            analysis_key(KEY_AUTO);
            analysis_draw();
            check_spectrum_footer();
            check_spectrum_bars(24);
            CHECK(gfx_get(32, 56) != UI_CH1, "full spectrum hides waveform");
            analysis_key(KEY_AUTO);
            CHECK(analysis_reads == 1, "layout change reuses FFT capture");
            CHECK(analysis_export() == 4 + 4 * (6 + ANALYSIS_BINS) && !memcmp(deep_buffer(), "FFT1", 4), "FFT snapshot");
            analysis_key(KEY_CH12);
            analysis_key(KEY_CH12);
            analysis_key(KEY_TRIG);
            analysis_reads = 0;
            CHECK(analysis_update(clock_ms) && analysis_reads == 2, "differential capture");
            analysis_key(KEY_HOR);
            analysis_key(KEY_MEASURE);
            analysis_draw();
            analysis_key(KEY_CH12);
            analysis_key(KEY_PLAY);
            analysis_reads = 0;
            CHECK(analysis_update(clock_ms) && analysis_reads == w.len / ANALYSIS_N, "FFT blocks %u", analysis_reads);
        }
        analysis_close();
    }
#ifdef FREEHDS_FULL_UI
    metric_fixture = true;
    analysis_open(ANALYSIS_RECORD, 1);
    unsigned before_metrics = deep_reads;
    CHECK(analysis_update(clock_ms) && deep_reads == before_metrics + 2, "record reads both channels");
    analysis_draw();
    int end;
    CHECK(lcd_runs(pixels, &end) <= LCD_RUNS_MAX, "record page fits");
    CHECK(scope_work.record.phase < -35.99f && scope_work.record.phase > -36.01f, "delay of 10/100 cycle");
    analysis_key(KEY_MEASURE);
    analysis_key(KEY_F1);
    CHECK(analysis_update(clock_ms) && scope_work.record.history[0][0].n == 2 &&
          scope_work.record.history[1][3].min > 0 && scope_work.record.history[0][4].n == 2, "edge statistics");
    analysis_draw();
    analysis_key(KEY_F2);
    CHECK(!scope_work.record.history[0][0].n, "history reset");
    analysis_open(ANALYSIS_PULSE, 1);
    CHECK(analysis_update(clock_ms) && scope_work.wave.shortest == 50, "pulse baseline");
    metric_fixture = false;
    pulse_fixture = true;
    analysis_key(KEY_F1);
    CHECK(analysis_update(clock_ms) && scope_work.wave.counts[0] == 3, "three pulse anomalies");
    analysis_key(KEY_MEASURE);
    for (int i = 1; i <= 3; i++) {
        CHECK(scope_work.wave.counts[i] == 1, "pulse class %d", i);
        analysis_key(KEY_DOWN);
        analysis_draw();
    }
    pulse_fixture = false;
    analysis_close();
#endif
    // Run all frequencies through the stock backend and a unity transfer fixture.
    ours = false;
    scope_init();
    scope_set_display(2, true);
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    CHECK(!scope_has_pixel_frame(), "stock run budget restored");
    scope_run(false);
    for (int mode = 0; mode < ANALYSIS_BODE; mode++) {
        analysis_open((enum analysis_mode)mode, 1);
        metric_fixture = mode == ANALYSIS_GAIN;
        CHECK(analysis_update(clock_ms), "stock analysis capture %d", mode);
        metric_fixture = false;
        for (int lang = UI_EN; lang <= UI_ZH_CN; lang++) {
            ui_language = (enum ui_language)lang;
            analysis_draw();
            int runs = lcd_runs(pixels, &runs_end);
            CHECK(runs <= LCD_RUNS_MAX, "stock mode %d uses %d runs", mode, runs);
        }
        analysis_close();
    }
    scope_run(true);
    scope_info(&original);
    analysis_open(ANALYSIS_BODE, 1);
    analysis_key(KEY_F2);
    analysis_key(KEY_F1);
    analysis_reads = 0;
    analysis_update(clock_ms);
    double last_hz = 0;
    for (int i = 0; i < 41 && gen_sweeping(); i++) {
        CHECK(gen_out_freq() > last_hz, "increasing sweep at %d", i);
        last_hz = gen_out_freq();
        clock_ms += 5000;
        analysis_update(clock_ms);
    }
    scope_info(&temporary);
    CHECK(analysis_reads == 82 && last_hz > 9999000 && !gen_sweeping(), "wide sweep reads %u at %g", analysis_reads, last_hz);
    CHECK(temporary.timebase == original.timebase, "wide sweep completes at original timebase");
    unsigned points, total;
    CHECK(!strcmp(analysis_bode_status(&points, &total), "DONE") && points == 41 && total == 41, "actual sweep total");
    CHECK(analysis_export() == 4 + 41 * 12 && !memcmp(deep_buffer(), "BODE", 4), "Bode snapshot");
    uint8_t global[4 + 41 * 12];
    memcpy(global, deep_buffer(), sizeof global);
    analysis_key(KEY_TRIG);
    analysis_update(clock_ms);
    for (int i = 0; i < 51; i++) {
        clock_ms += 5000;
        analysis_update(clock_ms);
    }
    CHECK(!strcmp(analysis_bode_status(&points, &total), "DONE") && points == 51, "decade zoom");
    analysis_key(KEY_TRIG);
    CHECK(analysis_export() == sizeof global && !memcmp(global, deep_buffer(), sizeof global), "restore exact global sweep");
    scope_set_range_ch(2, 6);
    stepped_response = true;
    analysis_key(KEY_F2);  // adaptive
    analysis_key(KEY_RIGHT);
    for (int i = 0; i < 38; i++) analysis_key(KEY_DOWN);
    analysis_key(KEY_F1);
    analysis_reads = 0;
    analysis_update(clock_ms);
    CHECK(gen_out_freq() > 1250 && gen_out_freq() < 1260, "custom low endpoint");
    struct scope_channel ch2;
    for (int i = 0; i < 4; i++) {
        clock_ms += 5000;
        analysis_update(clock_ms);
        scope_channel(2, &ch2);
        if (!i) CHECK(ch2.range == 5 && analysis_saved_uv(2, ch2.uv) == scope_range_mv(6) * 1000U, "temporary range");
        if (i == 2) CHECK(gen_out_freq() > 1410 && gen_out_freq() < 1420, "adaptive midpoint");
    }
    CHECK(!gen_sweeping() && analysis_reads == 8 && ch2.range == 6, "adaptive sweep restores range");
    analysis_key(KEY_UP);
    analysis_key(KEY_RIGHT);
    analysis_draw();
    stepped_response = false;
    analysis_key(KEY_MEASURE);
    analysis_draw();
    analysis_key(KEY_AUTO);
    analysis_update(clock_ms);
    CHECK(gen_sweeping(), "zoom between cursors");
    analysis_close();
    CHECK(!scope_work_in_analysis && !analysis_export(), "scratch released");
    analysis_open(ANALYSIS_BODE, 1);
    analysis_key(KEY_F2);
    analysis_key(KEY_CH12);
    analysis_key(KEY_HOR);
    analysis_key(KEY_HOR);
    for (int i = 0; i < 20; i++) analysis_key(KEY_LEFT);
    for (int i = 0; i < 3; i++) analysis_key(KEY_UP);
    analysis_key(KEY_F1);
    analysis_update(clock_ms);
    CHECK(gen_out_freq() > 9.99 && gen_out_freq() < 10.01, "10 Hz endpoint");
    points = 0;
    while (gen_sweeping() && points < 320) {
        last_hz = gen_out_freq();
        clock_ms += 5000;
        analysis_update(clock_ms);
        points++;
    }
    CHECK(points == 316 && last_hz == 20000000 && !gen_sweeping(), "50/dec sweep: %u points to %g", points, last_hz);
    analysis_close();
}

static void draw_math_frame(void) {
    ui_scope_draw(&drawn, drawn_menu);
    // scope_ui.c paints the current jack warning above all other overlays.
    if (drawn.meter.mode && !strcmp(drawn.meter.mode, "DC mA"))
        ui_tag(125, 1, 17, "mA jack", &font_small, UI_RED, UI_WHITE);
}

static int verify_math_frame(int op) {
    static uint8_t pixels[GFX_FRAME_BYTES], part[48 * GFX_W / 2];
    gfx_init(pixels);
    draw_math_frame();
    if (drawn_menu && ui_menu_is_open(drawn_menu)) {
        int ink = 0;
        for (int y = UI_GRID_Y + 30; y < UI_KEYS_Y; ++y)
            for (int x = UI_TRACE_X0; x < UI_TRACE_X0 + 300; ++x) ink += gfx_get(x, y) == UI_VIOLET;
        CHECK(ink > 20, "live M preview in the menu, %d pixels", ink);
    }
    int end, runs = lcd_runs(pixels, &end);
    CHECK(drawn.pixel_frame || runs <= LCD_RUNS_MAX, "math mode %d: %d LCD runs", op, runs);
    for (int y = 0; y < GFX_H; y += 48) {
        gfx_band(part, y, 48);
        draw_math_frame();
        CHECK(!memcmp(part, pixels + y * GFX_W / 2, sizeof part), "math %d band %d", op, y);
    }
    gfx_init(pixels);
    return runs;
}

static int ink_in(int x0, int y0, int width, int height, int colour) {
    int n = 0;
    for (int y = y0; y < y0 + height; y++)
        for (int x = x0; x < x0 + width; x++) n += gfx_get(x, y) == colour;
    return n;
}

static void check_pin_rows(int bottom, int lower_colour) {
    int top = bottom - 2 * UI_STRIP_H;
    CHECK(ink_in(14, top, 140, UI_STRIP_H, UI_ACCENT) > 5 &&
          ink_in(14, top + UI_STRIP_H, 140, UI_STRIP_H, lower_colour) > 5, "coloured pin values");
    CHECK(ink_in(14, top, 140, UI_STRIP_H, UI_TEXT) > 10, "normal scope label colour");
    CHECK(ink_in(12, top, 296, 2 * UI_STRIP_H, UI_BG) == 0, "no solid strip behind pins");
    CHECK(ink_in(142, top, 16, 2 * UI_STRIP_H, UI_BLACK) == 0, "no black bar between columns");
}

// Focused detail pages used to blank a full-width rectangle, independently
// of the fixed readouts on the scope. Test the gaps on the FPGA overlay too.
static void check_detail_rows(int rows) {
    int top = UI_KEYS_Y - 32 - 15 * (rows - 2), height = 15 * rows - 1;
    CHECK(ink_in(12, top, 296, height, UI_BG) == 0, "no panel behind %d detail rows", rows);
    CHECK(ink_in(142, top, 16, height, UI_BLACK) == 0, "trace visible between detail columns");
    CHECK(ink_in(13, top, 120, height, UI_TEXT) > 10, "visible measurement names");
    CHECK(ink_in(13, top, 120, height, UI_VIOLET) > 5, "visible M1 values");
}

static void test_time_pins(void) {
    unsigned reads = analysis_reads;
    struct math_setup cfg = math_cfg;
    CHECK(!strcmp(drawn.key_value[3], "Pin readings"), "discoverable power pins");
    key(KEY_F4); key(KEY_F1); key(KEY_RIGHT); key(KEY_RIGHT); key(KEY_F2);
    key(KEY_RIGHT); key(KEY_F3); key(KEY_RIGHT); key(KEY_F4); frame();
    CHECK(math_panel_editing() && math_pins.item[0][0] == MT_POWER && math_pins.item[0][1] == MT_POWER + 2 &&
          !strcmp(drawn.key_value[2], "Phase") && drawn.key_sel == 4, "power pin editor and selected slot");
    verify_math_frame(4001);
    key(KEY_F4); frame();
    CHECK(!math_pins.item[0][3] && !drawn.key_sel, "same slot unpins");
    key(KEY_F4); key(KEY_F1); frame();
    CHECK(math_pins.item[0][0] == MT_POWER + 4 && math_pins.item[0][3] == MT_POWER, "pin exchange");
    key(KEY_BACK); frame();
    CHECK(!math_panel_editing() && math_panel_active() && math_pin_height(false) == 2 * UI_STRIP_H, "return directly to time trace");
    verify_math_frame(4002);
    check_pin_rows(UI_KEYS_Y - 1, UI_ACCENT);
    key(KEY_BACK); frame();
    CHECK(!math_panel_active() && drawn.math_trace && analysis_reads == reads && !memcmp(&cfg, &math_cfg, sizeof cfg),
          "pinning and returning to the scope do not re-read the ADC or alter the formula");
    drawn.readouts = false;
    drawn.cursors = false;
    drawn.toast[0] = 0;
    verify_math_frame(4003);
    check_pin_rows(UI_KEYS_Y - 1, UI_ACCENT);
    drawn.cursors = true;
    drawn.readouts = true;
    drawn.nmeas = 1;
    drawn.meas_both = false;
    drawn.meas_name[0] = "RMS";
    strcpy(drawn.meas_value[0], "1.223V");
    verify_math_frame(4004);
    check_pin_rows(UI_KEYS_Y - 1 - 3 * UI_STRIP_H, UI_ACCENT);
    math_panel_focus(0);
    math_panel_page(M_PAGE_POWER);
    frame();
}

// A nonzero pixel count can hide missing slopes and blank columns. Check the
// complete path between adjacent projected samples, including the right edge.
static void test_fft_continuity(void) {
    static uint8_t pixels[GFX_FRAME_BYTES], band[GFX_W * 48 / 2];
    struct mf_workspace *w = &scope_work.spectrum;
    struct mf_workspace original = *w;
    struct math_setup cfg = math_cfg;
    struct math_pins saved = math_pins;
    math_pins = (struct math_pins){0};
    math_cfg.fft_zoom = math_cfg.fft_scale = math_cfg.position[0] = 0;
    math_cfg.fft_unit = M_FFT_DBFS;
    w->marker[0] = w->marker[1] = 1;
    for (int i = 2; i < 511; i++) {
        if (w->db[i] == MF_FLOOR) w->db[i] = (int16_t)(-128 * (i < 450 ? 20 + i * 47 % 90 : 95));
    }
    mf_reference(w, 0, 512);
    for (int layout = MF_SPLIT; layout <= MF_FULL; ++layout) {
        math_cfg.fft_layout = (uint8_t)layout;
        int origin = layout == MF_SPLIT ? 81 : 36;
        for (int labels = M_LABEL_AUTO; labels <= M_LABEL_OFF; ++labels) {
            math_pins.labels = (uint8_t)labels;
            for (int page = MF_PEAK; page < MF_PAGES; ++page) {
                mf_ui_page((unsigned)page);
                bool detailed = (page == MF_PEAK || page == MF_LIST) && labels != M_LABEL_OFF;
                bool marks = page == MF_CURSORS || page == MF_HARMONIC || page == MF_LIST;
                int top = origin + (detailed ? 28 : marks ? 14 : 0);
                int bottom = 158 - (page == MF_WATERFALL ? MF_ROWS : page == MF_DISTORTION ? 15 : 0);
                gfx_init(pixels);
                gfx_clear(UI_BG);
                mf_ui_draw(NULL, true, true, false, UI_KEYS_Y, false, true);
                int last = 0;
                for (int i = 0; i < MF_COLS; ++i) {
                    int db = mf_project(w, 0, 512, i) / 128;
                    int y = db <= -100 ? bottom : top + ((bottom - top) * -db + 50) / 100;
                    if (!i) last = y;
                    int lo = last < y ? last : y, hi = last > y ? last : y;
                    CHECK(ink_in(12 + i, lo, 1, hi - lo + 1, UI_VIOLET) == hi - lo + 1,
                          "FFT gap layout %d labels %d page %d col %d, y=%d..%d", layout, labels, page, i, lo, hi);
                    last = y;
                }
                if (detailed) CHECK(ink_in(12, origin, 300, 26, page == MF_LIST ? UI_PINK : UI_ACCENT) > 50,
                                    "legend retains the selected peak");
                if (page == MF_PEAK && labels == M_LABEL_OFF)
                    CHECK(!ink_in(12, origin, 300, bottom - origin + 1, UI_ACCENT), "no fallback P when labels are off");
                for (int y = 0; y < GFX_H; y += 48) {
                    gfx_band(band, y, 48);
                    gfx_clear(UI_BG);
                    mf_ui_draw(NULL, true, true, false, UI_KEYS_Y, false, true);
                    CHECK(!memcmp(band, pixels + y * GFX_W / 2, sizeof band), "standalone FFT band %d", y);
                }
            }
        }
    }
    gfx_init(pixels);
    math_cfg = cfg;
    math_pins = saved;
    mf_ui_reset();
    *w = original;
}

static void test_fft_pins(void) {
    struct mf_workspace *w = &scope_work.spectrum;
    struct math_setup cfg = math_cfg;
    struct math_pins before = math_pins;
    CHECK(w->n == 1024, "FFT pin fixture length");
    unsigned reads = analysis_reads;
    for (int j = 0; j < 512; j++) w->db[j] = MF_FLOOR;
    w->result = (struct mf_result){.peaks = {1, 108, 210, 360, 511}, .peak_bin = 1.125f, .peak_db = -3.25f};
    for (int j = 0; j < 5; j++) w->db[w->result.peaks[j]] = (int16_t)(-128 * (4 + j * 12));
    float hz, amp;
    CHECK(mf_tone(0, &hz, &amp) && hz == 1.125f * (w->rate / w->n) && amp == -3.25f, "estimated fundamental on label");
    CHECK(mf_tone(1, &hz, &amp) && hz == 108 * (w->rate / w->n) && amp == -16, "secondary bin and calibrated level");
    CHECK(!mf_tone(5, &hz, &amp), "no invented sixth peak");
    test_fft_continuity();
    key(KEY_F2); key(KEY_UP); key(KEY_UP); key(KEY_RIGHT); key(KEY_F4); frame();
    CHECK(math_pins.labels == M_LABEL_ALL && !math_panel_editing(), "show all peak labels in FFT setup");
    verify_math_frame(4010);
    CHECK(ink_in(10, 36, 302, 120, UI_ACCENT) >= 50, "main frequency label inside plot");
    key(KEY_F3); key(KEY_F3); key(KEY_RIGHT); frame();
    CHECK(mf_ui_pin_id() == 3 && !strcmp(drawn.key_value[3], "Pin readings"), "P2 selected");
    verify_math_frame(4011);
    CHECK(ink_in(10, 36, 302, 120, UI_PINK) >= 50, "P2 highlighted beside peak");
    key(KEY_F4); key(KEY_F1); key(KEY_RIGHT); key(KEY_F2); key(KEY_DOWN); key(KEY_F3); frame();
    CHECK(math_pins.item[1][0] == 3 && math_pins.item[1][1] == 4 && math_pins.item[1][2] == MF_THD &&
          !memcmp(before.item[0], math_pins.item[0], M_PIN_SLOTS), "P2 selected amplitude and THD do not change time pins");
    verify_math_frame(4012);
    key(KEY_BACK); frame(); verify_math_frame(4013);
    key(KEY_BACK); frame();
    CHECK(!math_panel_active() && analysis_reads == reads && math_cfg.fft_layout == MF_OVERLAY, "back to scope with pins, no reads");
    drawn.readouts = drawn.cursors = false;
    drawn.toast[0] = 0;
    verify_math_frame(4014);
    check_pin_rows(UI_KEYS_Y - 1, UI_VIOLET);
    CHECK(ink_in(10, 36, 302, 119, UI_ACCENT) >= 50, "labels and FFT pins stay after Back");
    math_pins.labels = M_LABEL_OFF;
    verify_math_frame(4015);
    check_pin_rows(UI_KEYS_Y - 1, UI_VIOLET);
    CHECK(ink_in(10, 36, 302, 119, UI_ACCENT) < 50, "labels can be hidden independently");
    math_pins.labels = M_LABEL_AUTO;
    math_cfg.fft_zoom = 4; math_cfg.fft_center = 360;
    math_panel_focus(0); mf_ui_page(MF_LIST);
    CHECK(math_cfg.fft_center == 1, "entering the peak list reveals P1 even when zoomed elsewhere");
    key(KEY_RIGHT); frame();
    CHECK(math_cfg.fft_center == 108, "selected peak returns to view");
    w->result.peaks[1] = 0;
    CHECK(!mf_tone(1, &hz, &amp), "vanished tone cannot replay its old value");
    for (int i = 0; i < 5; ++i) {
        w->result.peaks[i] = (uint16_t)(507 + i);
        w->db[507 + i] = -2 * 128;
    }
    math_cfg.fft_zoom = 0;
    math_cfg.fft_layout = MF_SPLIT;
    for (int i = 0; i < 5; i++) {
        key(KEY_RIGHT); frame(); verify_math_frame(4020 + i);
        CHECK(ink_in(10, 81, 302, 76, UI_PINK) >= 50, "cluster at right edge still marks selected rank %d", i);
    }
    math_cfg = cfg;
    math_pins = before;
    math_panel_focus(0);
    analysis_math_restart(); frame();
}

// Replay exactly the same data with both display capabilities. No acquisition,
// measurement selection or math settings may change between the two paints.
static int pixel_max[2];
static void compare_pixel_frame(int id, int stock) {
    CHECK(!drawn.pixel_frame && stock <= LCD_RUNS_MAX, "stock display %d: %d", id, stock);
    int base = UI_KEYS_Y - 1;
    int before = ink_in(14, base - 2 * UI_STRIP_H, 292, UI_STRIP_H, UI_CH1);
    unsigned reads = analysis_reads;
    struct math_pins pins = math_pins;
    drawn.pixel_frame = true;
    int runs = verify_math_frame(id);
    int bank = drawn.math_fft;
    if (runs > pixel_max[bank]) pixel_max[bank] = runs;
    if (!drawn.math_hidden && !drawn.cursors && !drawn.meas_both) {
        CHECK(!before, "stock keeps one channel row %d", id);
        CHECK(ink_in(14, base - 2 * UI_STRIP_H, 292, UI_STRIP_H, UI_CH1) > 20,
              "FreeHDS keeps both channel rows %d", id);
    }
    if (drawn.cursors) {
        CHECK(ink_in(14, base - 6 * UI_STRIP_H, 292, 2 * UI_STRIP_H, UI_PINK) == 0,
              "FreeHDS cursors stop above both pin rows %d", id);
    }
    CHECK(analysis_reads == reads && drawn.nmeas == 4 && !memcmp(&pins, &math_pins, sizeof pins),
          "render policy leaves measurement state intact %d", id);
    drawn.pixel_frame = false;
}

// Real key hand-off restores the channel strips and physical cursors. Exercise
// the combination on top of the same capture as the focused MATH tests.
static int scope_pin_density(int id) {
    math_panel_leave();
    frame();
    drawn.readouts = true;
    drawn.nmeas = 4;
    drawn.meas_both = false;
    drawn.meas_ch = 1;
    static const char *const titles[] = {"Freq", "Pk-Pk", "Max", "Min"};
    static const char *const values[] = {"46.875kHz", "20.013V", "10.051V", "-9.962V"};
    for (int i = 0; i < 4; ++i) {
        drawn.meas_name[i] = titles[i];
        strcpy(drawn.meas_value[i], values[i]);
        strcpy(drawn.meas_value2[i], values[i]);
    }
    drawn.cursors = false;
    drawn.toast[0] = 0;
    int maximum = verify_math_frame(id);
    compare_pixel_frame(id, maximum);
    drawn.nmeas = 2;
    int narrow = verify_math_frame(id + 3);
    if (narrow > maximum) maximum = narrow;
    drawn.nmeas = 4;
    drawn.cursors = true;
    drawn.cur_s_per_col = 0.00002f;
    drawn.cur_v_per_count = 0.2f;
    drawn.cur_x[0] = 120;
    drawn.cur_x[1] = 220;
    drawn.cur_y[0] = -26;
    drawn.cur_y[1] = -39;
    int both = verify_math_frame(id + 1);
    CHECK(ink_in(12, UI_KEYS_Y - 1 - 4 * UI_STRIP_H, 298, 2 * UI_STRIP_H, UI_PINK) == 0,
          "no cursor lines over math readouts %d", id);
    compare_pixel_frame(id + 1, both);
    if (both > maximum) maximum = both;
    drawn.nmeas = 1;
    both = verify_math_frame(id + 4);
    if (both > maximum) maximum = both;
    drawn.nmeas = 4;
    drawn.cursors = false;
    drawn.meas_both = true;
    both = verify_math_frame(id + 2);
    compare_pixel_frame(id + 2, both);
    if (both > maximum) maximum = both;
    int normal = both;
    // Four channel rows, the cursor pair and a message exceed LOAD_MOST.
    // Keep the rows that fit on FreeHDS, and give way on stock. Both must
    // bring the same channel choices back after the temporary message.
    drawn.cursors = true;
    strcpy(drawn.toast, "Position at Run");
    both = verify_math_frame(id + 7);
    if (both > maximum) maximum = both;
    CHECK(ink_in(14, 194, 12, 11, UI_CH2) < 70, "stock gives the last row to cursors %d", id);
    CHECK(ink_in(0, UI_KEYS_Y, GFX_W, UI_KEYS_H, UI_ACCENT) > 80, "stock toast replaces the footer %d", id);
    strcpy(drawn.toast, "Waiting for capture: Stop again to end");
    both = verify_math_frame(id + 10);
    if (both > maximum) maximum = both;
    drawn.pixel_frame = true;
    verify_math_frame(id + 8);
    CHECK(ink_in(14, 194, 12, 11, UI_CH2) > 70 && drawn.nmeas == 4,
          "FreeHDS keeps a CH2 row with cursors and a toast %d", id);
    drawn.pixel_frame = false;
    drawn.cursors = false;
    both = verify_math_frame(id + 11);
    if (both > maximum) maximum = both;
    drawn.toast[0] = 0;
    both = verify_math_frame(id + 9);
    CHECK(drawn.nmeas == 4 && both == normal, "restore the channel rows %d", id);
    static float samples[METER_TREND_N];
    for (int j = 0; j < METER_TREND_N; j++) samples[j] = (float)((j * 113) % 47 - 23) / 10;
    drawn.meter = (struct ui_scope_meter){.mode = "DC V", .range = "20V", .state = "Auto", .reading = "-1.234V",
        .min = "-2.30V", .max = "2.30V", .trend = {samples, samples, METER_TREND_N, 0, METER_TREND_N,
        METER_TREND_N, 0.01f, "V", "60 s", UI_GREEN}};
    for (int cursors = 0; cursors < 2; ++cursors) {
        drawn.cursors = cursors;
        both = verify_math_frame(id + 12 + cursors);
        if (both > maximum) maximum = both;
        int y = UI_KEYS_Y - 1 - (1 + cursors * 2) * UI_STRIP_H;
        CHECK(ink_in(14, y, 120, UI_STRIP_H, UI_GREEN) > 15, "live DMM value on stock %d", id);
        drawn.pixel_frame = true;
        verify_math_frame(id + 14 + cursors);
        drawn.pixel_frame = false;
    }
    drawn.meter.state = "HOLD";
    drawn.meter.warning = true;
    drawn.meter.mode = "DC mA";
    strcpy(drawn.meter.reading, "-19.998mA");
    both = verify_math_frame(id + 16);
    if (both > maximum) maximum = both;
    int y = UI_KEYS_Y - 1 - 3 * UI_STRIP_H;
    CHECK(ink_in(14, y, 120, UI_STRIP_H, UI_RED) > 15 && ink_in(115, y, 30, UI_STRIP_H, UI_TEXT) > 10,
          "held meter reading retains its state and warning colour %d", id);
    drawn.readouts = drawn.cursors = false;
    drawn.pixel_frame = true;
    verify_math_frame(id + 17);
    CHECK(ink_in(14, UI_KEYS_Y - 47, 230, 46, UI_GREEN) > 500,
          "FreeHDS uses space below pins for the continuous meter trend %d", id);
    drawn.pixel_frame = false;
    drawn.meter = (struct ui_scope_meter){0};
    struct math_pins pin = math_pins;
    math_pins = (struct math_pins){.labels = M_LABEL_ALL};
    drawn.math_pin_height = 0;
    if (drawn.math_fft) {
        both = verify_math_frame(id + 5);
        if (both > maximum) maximum = both;
        drawn.readouts = true;
        both = verify_math_frame(id + 6);
        if (both > maximum) maximum = both;
    }
    math_pins = pin;
    math_panel_focus(0);
    return maximum;
}

static void test_math_density(void) {
    int max_time = 0, max_fft = 0;
    const struct math_pins dense = {.item = {{MT_FIRST + 1, MT_SECOND + 1, MT_POWER, MT_DELAY + 1},
                                             {MF_FIRST, MF_FIRST + 1, MF_FIRST + 2, MF_FIRST + 3}}, .labels = M_LABEL_ALL};
    const int widths[] = {3, 11, 62, 121};
    const float speeds[] = {0.000001f, 0.0001f, 0.0005f};
    for (int lang = UI_EN; lang <= UI_ZH_CN; ++lang) {
        ui_language = lang;
        for (int i = 0; i < 3; ++i) {
            scope_run(true);
            scope_set_timebase(timebase_find(speeds[i]));
            scope_run(false);
            for (int n = 0; n < 4; ++n) {
                noise_width = widths[n];
                math_defaults();
                scope_ui_set_setting(UI_MATH_MODE, MX_POWER);
                math_change_op(1, MX_SDIFF);
                math_cfg.expr[1].post = MX_MEDIAN;
                math_cfg.position[1] = -23;
                math_panel_focus(0);
                for (int layout = M_OVERLAY; layout <= M_ONLY2; ++layout) {
                    math_cfg.hide = (uint8_t)layout;
                    analysis_math_restart();
                    for (int p = M_PAGE_TRACE; p <= M_PAGE_POWER; ++p) {
                        math_panel_page(p);
                        frame();
                        CHECK(analysis_math_ready(), "noisy pair available");
                        int runs = verify_math_frame(40000 + lang * 10000 + i * 1000 + n * 100 + layout * 10 + p);
                        if (runs > max_time) max_time = runs;
                    }
                    math_panel_page(M_PAGE_TRACE);
                    math_pins = dense;
                    frame();
                    int runs = verify_math_frame(80000 + lang * 10000 + i * 1000 + n * 100 + layout);
                    if (runs > max_time) max_time = runs;
                    runs = scope_pin_density(200000 + lang * 10000 + i * 1000 + n * 100 + layout * 10);
                    if (runs > max_time) max_time = runs;
                    math_pins = (struct math_pins){0};
                }
                scope_ui_set_setting(UI_MATH_MODE, MX_FFT);
                math_cfg.window = MF_BLACKMAN;
                math_cfg.fft_len = 3;
                math_cfg.fft_source = 2;
                math_cfg.fft_run = M_FFT_HOLD;
                math_cfg.fft_layout = MF_SPLIT;
                math_panel_focus(0);
                frame();
                struct mf_workspace *w = &scope_work.spectrum;
                CHECK(analysis_math_ready() && w->n == 4096, "noisy differential FFT");
                mf_reference(w, 0, w->n / 2);
                for (int x = 0; x < MF_COLS; ++x) w->reference[x] = (int16_t)(-128 * ((x * 71) % 99));
                w->rows = MF_ROWS;
                for (int row = 0; row < MF_ROWS; ++row)
                    for (int col = 0; col < MF_WIDTH / 2; ++col)
                        w->history[row][col] = (uint8_t)(row * 91 + col * 71);
                for (int p = 0; p < MF_PAGES; ++p) {
                    mf_ui_page(p);
                    frame();
                    int runs = verify_math_frame(60000 + lang * 10000 + i * 1000 + n * 100 + p);
                    if (runs > max_fft) max_fft = runs;
                }
                math_pins = dense;
                for (int compare = 0; compare < 2; ++compare) {
                    w->compare = compare;
                    for (int layout = MF_OVERLAY; layout <= MF_FULL; ++layout) {
                        math_cfg.fft_layout = (uint8_t)layout;
                        for (int p = MF_PEAK; p <= MF_LIST; p += MF_LIST) {
                            mf_ui_page(p);
                            frame();
                            int runs = verify_math_frame(100000 + lang * 10000 + i * 1000 + n * 100 +
                                                         compare * 50 + layout * 10 + p);
                            if (runs > max_fft) max_fft = runs;
                        }
                        int runs = scope_pin_density(300000 + lang * 10000 + i * 1000 + n * 100 + compare * 50 + layout * 10);
                        if (runs > max_fft) max_fft = runs;
                    }
                }
            }
        }
    }
    printf("Stock dual MATH / FFT: up to %d / %d of %d LCD runs\n", max_time, max_fft, LCD_RUNS_MAX);
    printf("FreeHDS dual MATH / FFT: up to %d / %d LCD runs in the full pixel store\n", pixel_max[0], pixel_max[1]);
    CHECK(pixel_max[0] > LCD_RUNS_MAX && pixel_max[1] > LCD_RUNS_MAX, "neither plot is budgeted on Map 1");
    ui_language = UI_EN;
    noise_width = 0;
    scope_run(true);
    scope_set_timebase(timebase_find(0.0001));
    scope_run(false);
}

static void test_math_channel(void) {
    char number[28];
    CHECK(!strcmp(math_readout(number, 0.92048669f, ""), "0.9205"), "power factor uses decimal notation");
    CHECK(!strcmp(math_readout(number, 0.99950284f, ""), "0.9995"), "correlation near unity");
    CHECK(!strcmp(math_readout(number, -0.24f, "dBc"), "-0.24dBc"), "sub-dB remains in dB");
    CHECK(!strcmp(math_readout(number, 0.75968397f, "bit"), "0.7597bit"), "ENOB below one bit");
    CHECK(!strcmp(math_readout(number, 0.002f, "%"), "0.002%"), "small distortion");
    CHECK(!strcmp(math_readout(number, 0.02f, "V"), "20mV"), "voltage still uses SI");
    CHECK(!strcmp(math_readout(number, 1e18f, "V/s"), "1e18V/s"), "beyond the SI formatter's prefix table");
    CHECK(!strcmp(math_readout(number, __builtin_nanf(""), "dBV"), "--"), "missing data");
    ui_language = UI_EN;
    ours = false;
    scope_init();
    math_defaults();
    scope_ui_init("test");
    scope_ui_set_setting(UI_DEC_PROTO, DECODE_OFF);
    scope_set_timebase(timebase_find(0.0001));
    scope_set_display(2, true);
    scope_set_range_ch(1, 5);
    scope_set_range_ch(2, 5);
    scope_set_probe(1, 1);
    scope_set_probe(2, 10);
    scope_set_pos(1, 19);
    scope_set_pos(2, -14);
    scope_run(false);
    may_read = equal_inputs = true;
    scope_ui_hold(KEY_CH12, now);
    frame();
    CHECK(math_panel_active() && drawn.math_trace && analysis_math_ready(), "hold CH selects M");
    CHECK(scope_work.math.dsp.lane[0].stats.n > 300 && scope_work.math.dsp.lane[0].stats.rms < 0.00001f,
          "identical input voltages cancel after range, probe and position conversion");
    CHECK(math_uart_polls > 1, "long calculations service the bridge input queue");
    verify_math_frame(MX_SUB);
    struct math_setup original = math_cfg;
    unsigned saved_reads = analysis_reads;
    scope_ui_hold(KEY_MEASURE, now); frame();
    CHECK(!strcmp(drawn.key_value[1], "LPF(1-2)") && !strcmp(drawn.key_value[3], "Power"), "quick presets");
    key(KEY_RIGHT); frame();
    CHECK(!strcmp(drawn.key_value[0], "Abs(1-2)"), "second bank");
    verify_math_frame(3050);
    key(KEY_BACK); frame();
    CHECK(!memcmp(&math_cfg, &original, sizeof original) && analysis_reads == saved_reads,
          "cancel presets without a capture or a settings change");
    key(KEY_F1); key(KEY_F3); key(KEY_F2); frame();
    CHECK(math_cfg.expr[0].op == MX_SUB && math_cfg.expr[0].post == MX_LP && analysis_math_ready(), "low-pass difference");
    math_change_op(1, MX_PASS);
    math_panel_focus(1);
    math_cfg.expr[1].source = 1;
    math_cfg.params.taps = 11;
    math_cfg.params.cutoff = 2500;
    struct math_setup before_preset = math_cfg;
    for (int page = 0; page < 2; ++page) {
        const int ops[2][4] = {{MX_SUB, MX_SUB, MX_SUB, MX_POWER}, {MX_SUB, MX_LP, MX_SDIFF, MX_ACINT}};
        const int posts[2][4] = {{0, MX_LP, MX_RMS, 0}, {MX_ABS, 0, 0, 0}};
        for (int i = 0; i < 4; ++i) {
            math_cfg = before_preset;
            scope_ui_hold(KEY_MEASURE, now);
            if (page) key(KEY_DOWN);
            key(KEY_F1 + i); frame();
            CHECK(math_cfg.expr[1].op == ops[page][i] && math_cfg.expr[1].post == posts[page][i] &&
                  math_cfg.expr[1].source == (page && i) && math_valid(&math_cfg), "M2 preset %d/%d", page, i);
            CHECK(!memcmp(math_cfg.expr, before_preset.expr, sizeof math_cfg.expr[0]) &&
                  !memcmp(&math_cfg.params, &before_preset.params, sizeof math_cfg.params) &&
                  math_panel_lane() == 1 && analysis_math_ready(), "preset preserves M1 and shared parameters");
            verify_math_frame(3060 + 4 * page + i);
        }
    }
    math_cfg = original;
    math_panel_focus(0);
    analysis_math_restart(); frame();
    math_panel_page(M_PAGE_CURSORS);
    for (int x = 0; x < 300; x += 299) {
        math_panel_set_markers(x, x); frame();
        verify_math_frame(3100 + x);
        int row = 42;
        CHECK(gfx_get(x ? 282 : 12, row) == UI_PINK && gfx_get(x ? 296 : 26, row) == UI_TEXT,
              "both coincident labels fit at x=%d", x);
    }
    math_panel_set_markers(80, 220);
    math_panel_page(M_PAGE_SEARCH);
    math_cfg.params.threshold = 1e6f;
    analysis_math_restart(); frame();
    key(KEY_RIGHT); frame(); verify_math_frame(3110);
    int ma, mb;
    math_panel_markers(&ma, &mb);
    CHECK(ma == 80 && mb == 220 && !scope_work.math.dsp.lane[0].stats.events && gfx_get(90, 57) != UI_PINK,
          "empty event list has no invented timestamp or cursor");
    math_cfg = original;
    math_panel_focus(0);
    analysis_math_restart(); frame();
    key(KEY_BACK); key(KEY_F4); key(KEY_UP); frame();
    CHECK(drawn_menu && drawn_menu->depth == 1 && ui_menu_item(drawn_menu)->kind == UI_ITEM_MENU, "Analyze > MATH");
    verify_math_frame(3001);
    key(KEY_RIGHT); frame();
    CHECK(scope_ui_state() >> 16 == UI_MATH_MODE, "MATH settings menu");
    verify_math_frame(3002);
    key(KEY_RIGHT); frame();
    CHECK(math_cfg.expr[0].op == MX_AVG && analysis_math_ready(), "live preview while changing operation");
    verify_math_frame(3003);
    key(KEY_LEFT); key(KEY_BACK); key(KEY_BACK); frame();
    CHECK(math_cfg.expr[0].op == MX_SUB && !math_panel_active(), "back from menu");
    scope_ui_hold(KEY_CH12, now);
    scope_ui_set_menu_first(false);
    for (int ch = 1; ch <= 2; ++ch) {
        sk_select(ch);
        key(KEY_CH12); key(KEY_F4); key(KEY_UP); frame();
        CHECK(scope_ui_state() >> 16 == UI_MATH_FOCUS, "CH%d math shortcut", ch);
        key(KEY_RIGHT); frame();
        CHECK(math_panel_active() && analysis_math_ready() && !analysis_active() && !scope_ui_state(),
              "CH%d enters math panel without opening the standalone plot", ch);
        if (ch == 1) scope_ui_hold(KEY_CH12, now);
    }
    unsigned before = analysis_reads;
    key(KEY_UP); key(KEY_RIGHT); frame();
    CHECK(math_cfg.position[0] == 1 && math_cfg.div[0] == 1 && analysis_reads == before, "one pixel, 1-2-5, no reread");
    key(KEY_AUTO); key(KEY_MEASURE); frame();
    CHECK(!math_cfg.position[0] && analysis_reads == before && !strcmp(drawn.key_value[2], "Measure"), "M Auto + Measure");
    ui_language = UI_ZH_CN;
    frame();
    CHECK(!strcmp(drawn.key_value[2], "测量") && !strcmp(drawn.key_value[1], "参数"), "localized measurement cards");
    verify_math_frame(4005);
    check_detail_rows(2);
    CHECK(!strcmp(ui_math_tr("Square"), "平方") && !strcmp(ui_tr("Square"), "方波"), "square in math vs generator");
    CHECK(!strcmp(ui_math_tr("Integral"), "积分") && ui_hanzi(0x79ef, (uint8_t[22]){0}), "additional glyph in app");
    key(KEY_MEASURE); key(KEY_RIGHT); frame();
    CHECK(!strcmp(drawn.key_value[2], "光标"), "M time cursors in Chinese");
    ui_language = UI_EN; frame();
    CHECK(!strcmp(drawn.key_value[2], "Cursors"), "M time cursors");
    verify_math_frame(MX_SUB);
    check_detail_rows(2);
    key(KEY_BACK); key(KEY_F1); key(KEY_DOWN); frame();
    CHECK(math_cfg.expr[0].op == MX_AVG && analysis_reads > before, "stopped M expression recomputes");
    key(KEY_BACK); key(KEY_BACK); frame();
    CHECK(math_cfg.enabled && !math_panel_active() && drawn.math_trace, "Back preserves trace");
    scope_ui_hold(KEY_CH12, now); frame();
    CHECK(!math_cfg.enabled && !drawn.math_trace, "long CH hides M");
    scope_ui_hold(KEY_CH12, now); frame();
    CHECK(math_panel_active() && math_cfg.expr[0].op == MX_AVG, "restore last mode");
    key(KEY_CH12); frame(); CHECK(sk_channel() == 1 && !math_panel_active(), "M to CH1");
    key(KEY_CH12); frame(); CHECK(sk_channel() == 2 && !math_panel_active(), "CH1 to CH2");
    key(KEY_CH12); frame(); CHECK(math_panel_active(), "CH2 to M");
    equal_inputs = false;
    math_change_op(1, MX_ABS);
    for (int m = MX_ADD; m < MX_COUNT; ++m) {
        scope_ui_set_setting(UI_MATH_MODE, m);
        frame();
        CHECK(drawn.math_trace && scope_work_in_analysis, "math %d active", m);
        if (m != MX_REF && m != MX_COMPARE && m != MX_REFDIV) {
            CHECK(analysis_math_ready(), "math %d computed", m);
            CHECK(analysis_export() == 4820 && !memcmp(deep_buffer(), "MTH1", 4), "math %d paired export", m);
        }
        verify_math_frame(m);
    }
    scope_ui_set_setting(UI_MATH_MODE, MX_POWER);
    frame(); math_panel_page(M_PAGE_POWER); frame();
    verify_math_frame(MX_POWER);
    check_detail_rows(5);
    test_time_pins();
    struct scope_info si;
    scope_info(&si);
    CHECK(!si.running, "editing and measurements keep STOP");
    for (int layout = M_SOLO; layout <= M_ONLY2; ++layout) {
        math_cfg.hide = (uint8_t)layout;
        analysis_math_restart();
        frame();
        verify_math_frame(MX_POWER);
        CHECK(drawn.math_hidden == layout, "physical marker visibility %d", layout);
    }
    math_defaults();
    scope_ui_set_setting(UI_MATH_MODE, MX_FFT);
    math_panel_focus(0);
    frame();
    CHECK(analysis_export() == 2076 && !memcmp(deep_buffer(), "FFT1", 4), "legacy FFT1 export");
    for (int i = 0; i < 512; ++i) {
        float db;
        memcpy(&db, deep_buffer() + 28 + 4 * i, sizeof db);
        CHECK(db == scope_work.spectrum.db[i] / 128.0f, "FFT1 bin %d in dBFS", i);
    }
    CHECK(analysis_math_export() == 1076 && !memcmp(deep_buffer(), "FFT2", 4), "explicit FFT2 at 1024");
    test_fft_pins();
    struct span overview[MF_COLS];
    memcpy(overview, scope_work.spectrum.waveform, sizeof overview);
    int16_t expected_fft[512];
    memcpy(expected_fft, scope_work.spectrum.db, sizeof expected_fft);
    emulate_groups = true;
    analysis_math_restart(); frame();
    CHECK(group_reads == 1, "single-source FFT can use gateware extrema");
    CHECK(!memcmp(overview, scope_work.spectrum.waveform, sizeof overview), "same overview with RD_SPAN");
    CHECK(!memcmp(expected_fft, scope_work.spectrum.db, sizeof expected_fft), "FFT still reads the original samples");
    math_cfg.fft_run = M_FFT_HOLD;
    analysis_math_restart(); frame();
    CHECK(group_reads == 1, "a held spectrum keeps the old bins");
    math_cfg.fft_run = M_FFT_LIVE;
    emulate_groups = false;
    analysis_math_restart(); frame();
    key(KEY_F2); key(KEY_RIGHT); key(KEY_RIGHT); frame();
    CHECK(math_cfg.fft_len == 3 && scope_work.spectrum.n == 4096, "FFT setup 4096");
    CHECK(analysis_export() == 4148 && !memcmp(deep_buffer(), "FFT2", 4), "packed FFT2 export");
    key(KEY_DOWN); key(KEY_RIGHT); frame();
    CHECK(math_cfg.window == 1, "FFT window change");
    key(KEY_F4); key(KEY_HOR); key(KEY_RIGHT); frame();
    CHECK(math_cfg.fft_zoom == 1, "HOR then right zooms");
    key(KEY_MEASURE); key(KEY_RIGHT); frame();
    CHECK(!math_cfg.fft_track && !strcmp(drawn.key_value[2], "Markers"), "manual marker stops tracking");
    ui_language = UI_ZH_CN; frame();
    CHECK(!strcmp(drawn.key_value[2], "双光标") && !math_cfg.fft_track, "localizing a marker preserves tracking state");
    verify_math_frame(887);
    ui_language = UI_EN;
    key(KEY_AUTO); frame();
    CHECK(math_cfg.fft_track, "Auto restores tracking");
    key(KEY_CH12); key(KEY_CH12); frame();
    CHECK(math_cfg.fft_source == 2 && analysis_math_ready(), "differential spectrum, 4096 points");
    equal_inputs = true;
    for (int size = 0; size < 4; ++size) {
        for (int shift = -1; shift <= 1; ++shift) {
            math_cfg.fft_len = (uint8_t)size;
            math_cfg.fft_shift = (int16_t)(shift * 15000);
            analysis_math_restart(); frame();
            struct mf_workspace *s = &scope_work.spectrum;
            CHECK(analysis_math_ready() && s->n == (512 << size), "difference window N=%d shift=%d", s->n, shift);
            CHECK(s->start_x >= 0 && s->end_x < MF_COLS && s->start_x <= s->end_x, "selected window inside overview");
            for (int x = 0; x < MF_COLS; ++x)
                CHECK(!s->waveform[x].low && !s->waveform[x].high, "equal physical volts cancel at column %d", x);
            CHECK(!s->result.peaks[0], "equal physical volts cancel in the spectrum");
        }
    }
    equal_inputs = false;
    math_cfg.fft_shift = 0;
    analysis_math_restart(); frame();
    for (int layout = 0; layout <= MF_FULL; ++layout) {
        math_cfg.fft_layout = (uint8_t)layout;
        for (int u = 0; u < 4; ++u) {
            math_cfg.fft_unit = (uint8_t)u;
            for (int page = 0; page < MF_PAGES; ++page) {
                mf_ui_page(page);
                frame();
                verify_math_frame(1000 + layout * 100 + u * 10 + page);
                if (layout == MF_OVERLAY) check_detail_rows(page == MF_DISTORTION ? 3 : 2);
            }
        }
    }
    // All palette levels and arbitrary changing adjacent pixels in the most crowded view.
    struct mf_workspace *w = &scope_work.spectrum;
    w->rows = MF_ROWS;
    for (int row = 0; row < MF_ROWS; ++row)
        for (int col = 0; col < MF_WIDTH / 2; ++col)
            w->history[row][col] = (uint8_t)(row * 91 + col * 71);
    math_cfg.fft_layout = MF_SPLIT;
    mf_reference(w, 0, w->n / 2);
    mf_ui_page(MF_WATERFALL); frame(); verify_math_frame(2000);
    mf_ui_page(MF_PEAK); key(KEY_F2); frame();
    for (int item = 0; item < 13; ++item) {
        verify_math_frame(2100 + item);
        key(KEY_DOWN); frame();
    }
    key(KEY_F4); key(KEY_F4); key(KEY_DOWN); key(KEY_F4); frame();
    CHECK(math_cfg.expr[0].op == MX_ADD && analysis_math_ready(), "return from spectrum to time domain");
    test_math_density();
    math_defaults(); math_panel_leave(); analysis_close();
}

static scpi_out_t execute_math(const char *line, int error) {
    char input[SCPI_LINE_MAX + 1];
    static char data[513];
    scpi_out_t out = {.buf = data, .cap = sizeof data - 1};
    strcpy(input, line);
    bool reply = scpi_execute(input, strlen(line), &out);
    CHECK(reply == (strchr(line, '?') != NULL), "SCPI reply %s", line);
    int actual = scpi_error_pop();
    CHECK(error == actual, "%s: error %d expected %d, got %.*s", line, actual, error, (int)out.len, data);
    data[out.len] = 0;
    return out;
}

static void query_math(const char *line, const char *prefix) {
    scpi_out_t out = execute_math(line, 0);
    CHECK(!strncmp(out.buf, prefix, strlen(prefix)), "%s: expected %s, got %s", line, prefix, out.buf);
}

static void test_math_link(void) {
    static const scpi_cmd_t commands[] = {MATH_COMMANDS};
    scpi_init("serial", "test");
    CHECK(SCPI_REGISTER(commands), "MATH commands");
    may_read = true;
    scope_ui_set_setting(UI_DEC_PROTO, DECODE_OFF);
    query_math("MATH:CAP?", "MATH1,2,300,4096,MTH1,FFT1,FFT2,MTR1,REF4,ALIGN2,PIN4");
    query_math("MATH:PIN?", "0,0,0,0,0,0,0,0,0");
    execute_math("MATH:PINS 15,17,18,4,3,4,11,26,1", 0);
    query_math("MATH:PIN?", "15,17,18,4,3,4,11,26,1");
    execute_math("MATH:PIN 1,1,0,0,0,0,0,0,0", -222);
    execute_math("MATH:PIN 1,0,0,0,0,7,0,7,0", -222);
    execute_math("MATH:PIN 0,0,0,0,0,0,0,27,0", -222);
    execute_math("MATH:PIN 0,0,0,0,0,0,0,0,3", -222);
    execute_math("MATH:PIN 1,2,3,4,5,6,7,8", -222);
    execute_math("MATH:PIN 0,0,0,0,0,0,0,0,1,1", -222);
    query_math("MATH:PIN?", "15,17,18,4,3,4,11,26,1");
    for (unsigned n = 0; n < REF_SLOTS; ++n) refs_app_clear(n);
    query_math("MATH:REF?", "EMPTY,EMPTY,EMPTY,EMPTY");
    execute_math("MATH:SAVE 1", -230);
    execute_math("MATH:SAVE 0", -222);
    execute_math("MATH:SAVE 5", -222);
    execute_math("MATH:SAVE 2,1", -222);
    query_math("MATH:OPER?", "OFF,FFT,ADD,SUB,AVG,ENV,RSUB,MUL,DIV");
    query_math("MATH:STAT?", "OFF");
    execute_math("MATH:EXPR SUB,ABS,1", 0);
    execute_math("MATH2:EXPR LP,DIFF,2", 0);
    query_math("MATH1:EXPR?", "SUB,ABS,1");
    query_math("MATH2:EXPR?", "LP,DIFF,2");
    execute_math("MATH:PAR 1,-0.03,1,1234,0.7,0.1,-3.5,0,13,1,4,0", 0);
    query_math("MATH:PAR?", "1.0000000e+00,");
    execute_math("MATH:DISP 1,3", 0);
    execute_math("MATH2:VIEW -72,-3", 0);
    query_math("MATH2:VIEW?", "-72,-3");
    frame();
    query_math("MATH:STAT?", "TIME");
    query_math("MATH:MEAS?", "V,");
    query_math("MATH2:MEAS?", "V/s,");
    execute_math("MATH:MARK 29,245", 0);
    query_math("MATH:MARK?", "29,245");
    execute_math("MATH:PAGE 2,2", 0);
    CHECK(math_panel_active() && math_panel_lane() == 1, "M2 markers selected");
    scpi_out_t out = execute_math("MATH2:EVEN?", 0);
    CHECK(out.len >= 306 && out.len < 330, "events + bitmap");
    const char *bad[] = {
        "MATH0:EXPR ADD,OFF,1", "MATH3:EXPR ADD,OFF,1", "MATH:EXPR POWER,LOG,1", "MATH:EXPR ADD,OFF,2",
        "MATH:EXPR XX,OFF,1", "MATH2:EXPR FFT,OFF,1", "MATH:VIEW 0,98",
        "MATH:VIEW -101,0", "MATH:PAR 1,0,1,1,1,0,0,0,3,1,1,0", "MATH:PAR 1,0,1,1,1,1,0,0,4,1,1,0",
        "MATH:MARK 300,0", "MATH:MARK -1,200", "MATH:DISP 1,4", "MATH:PAGE 1,4",
        "MATH:FFT:SET 1536,0,1,0,0,0,0,0,1", "MATH:FFT:SET 512,0,1,0,0,0,0,0,1,1",
        "MATH:FFT:SET 512,0,1,0,0,0,0,0,3", "MATH:FFT:SET 4096,5,1,0,0,0,0,0,0"
    };
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; ++i) {
        struct math_setup keep = math_cfg;
        execute_math(bad[i], -222);
        CHECK(!memcmp(&keep, &math_cfg, sizeof keep), "no partial changes from %s", bad[i]);
    }
    execute_math("MATH:EXPR ADD,OFF,1,", SCPI_ERR_DATA_TYPE);
    query_math("MATH:EXPR?", "SUB,ABS,1");
    execute_math("MATH:VIEW? 1", SCPI_ERR_PARAM_NOT_ALLOWED);
    execute_math("MATH:POW?", -230);
    execute_math("MATH:EXPR POWER,OFF,1", 0);
    frame();
    execute_math("MATH:POW?", 0);
    execute_math("MATH:AUTO", 0);
    execute_math("MATH:SAVE 1", SCPI_ERR_EXEC);
    CHECK(!refs_valid(0), "non-voltage results cannot be stored as volts");
    execute_math("MATH:EXPR SUB,OFF,1", 0);
    execute_math("MATH2:EXPR LP,OFF,2", 0);
    execute_math("MATH:PAR 1,0,1,1000,0.707,1,0,0,5,0,1,0", 0);
    equal_inputs = true;
    frame();
    query_math("MATH:STAT?", "TIME");
    execute_math("MATH:ALIG?", 0);
    CHECK(scope_work.math.aligned && scope_work.math.align.correlation > 0.99f, "alignment fit");
    execute_math("MATH:ALIG 1", 0);
    frame();
    query_math("MATH:EXPR?", "SUB,OFF,1");
    execute_math("MATH2:ALIG 2", 0);
    frame();
    query_math("MATH2:EXPR?", "MATCH,OFF,1");
    query_math("MATH:EXPR?", "SUB,OFF,1");
    CHECK(math_panel_lane() == 1 && math_panel_active(), "matched difference goes to M2");
    struct math_setup aligned = math_cfg;
    scope_work.math.align.correlation = 0.2f;
    execute_math("MATH:ALIG 2", -230);
    CHECK(!memcmp(&aligned, &math_cfg, sizeof aligned), "failed alignment leaves both settings intact");
    execute_math("MATH2:EXPR LP,OFF,2", 0);
    execute_math("MATH:PAR 1,0,1,1000,0.707,1,0,0,5,0,1,0", 0);
    frame();
    may_read = false;
    execute_math("MATH:SAVE 1", -221);
    CHECK(!refs_valid(0), "busy save did not alter the reference");
    may_read = true;
    execute_math("MATH:SAVE 1", 0);
    execute_math("MATH2:SAVE 4", 0);
    query_math("MATH:REF?", "M1,EMPTY,EMPTY,M2");
    query_math("MATH:REFERENCES?", "M1,EMPTY,EMPTY,M2");
    char saved_message[32];
    refs_app_text(saved_message, 3, REF_OK, true);
    CHECK(!strncmp(saved_message, "Saved R4: M2 ", 13), "saved M2 origin: %s", saved_message);
    CHECK(!refs_app_shown(3) && !refs_app_follows(3), "a saved result is a fixed, hidden reference");
    struct ref_info stored;
    CHECK(refs_info(3, &stored) && stored.ch == 2 && stored.math == 2, "M2 provenance and follow target");
    float scale = (float)scope_range_mv(stored.range) * 0.001f / 25;
    for (unsigned i = 0; i < stored.probe; ++i) scale *= 10;
    for (int x = 0; x < MX_COLS; ++x) {
        struct mx_span v = scope_work.math.dsp.lane[1].span[x];
        CHECK(__builtin_fabsf(v.hi - ref_pts[3][x * 2] * scale) <= 0.501f * scale &&
              __builtin_fabsf(v.lo - ref_pts[3][x * 2 + 1] * scale) <= 0.501f * scale, "reference quantization at %d", x);
    }
    unsigned signature = refs_signature();
    struct mx_lane *target = &scope_work.math.dsp.lane[1];
    target->stats.flags |= MX_CLIP;
    execute_math("MATH2:SAVE 1", SCPI_ERR_EXEC);
    target->stats.flags = 0;
    struct mx_span saved_span = target->span[11];
    target->span[11] = (struct mx_span){10, -10};
    execute_math("MATH2:SAVE 1", SCPI_ERR_EXEC);
    target->span[11] = (struct mx_span){0, 1e7f};
    execute_math("MATH2:SAVE 1", SCPI_ERR_EXEC);
    target->span[11] = saved_span;
    CHECK(refs_signature() == signature, "all refused saves retain the old slot");
    execute_math("MATH:PAR 1,0,1,1000,0.707,1,0,0,5,0,4,0", 0);
    execute_math("MATH:EXPR REF,OFF,1", 0);
    frame();
    query_math("MATH:STAT?", "TIME");
    for (int x = 0; x < MX_COLS; ++x) {
        float midpoint = (ref_pts[3][x * 2] + ref_pts[3][x * 2 + 1]) * scale * 0.5f;
        CHECK(__builtin_fabsf(math_value(0, x) - midpoint) < scale * 0.001f, "M2 -> R4 -> M1 column %d", x);
    }
    ref_inf[3].hoff++;
    ++ref_sig;
    frame();
    query_math("MATH:STAT?", "ERROR,REF missing or time mismatch");
    ref_inf[3].hoff--;
    ++ref_sig;
    execute_math("MATH:EXPR SUB,OFF,1", 0);
    execute_math("MATH:PAR 1,0,1,1000,0.707,1,0,0,5,0,1,0", 0);
    frame();
    may_read = false;
    execute_math("MATH:RAW?", -230);
    may_read = true;
    out = execute_math("MATH:RAW?", 0);
    CHECK(out.ext && out.more && out.ext_len && !memcmp(out.ext, "MTR1", 4), "stream begins");
    static unsigned char raw[20 + 16 * 65536];
    size_t n = 0;
    while (out.ext_len && out.more && n < sizeof raw) {
        size_t keep = out.ext_len > 64 && n % 2 == 0 ? 37 : 0;
        size_t sent = out.ext_len - keep;
        memcpy(raw + n, out.ext, sent);
        n += sent;
        out.ext_len = out.more(out.ext + sent, keep, &out.ext);
        if (out.ext_len == keep) {
            if (keep) memcpy(raw + n, out.ext + sent, keep);
            n += keep;
            break;
        }
    }
    CHECK(n == 20 + 16 * scope_work.math.length, "replayed %zu bytes", n);
    float header[4];
    memcpy(header, raw + 4, sizeof header);
    CHECK(header[0] > 0 && header[2] == (float)scope_work.math.length && header[3] == 2, "raw metadata");
    float sum = 0;
    for (unsigned i = 0; i < scope_work.math.length; ++i) {
        float row[4];
        memcpy(row, raw + 20 + 16 * i, sizeof row);
        if (row[0] != row[1] || row[2] != 0 || !__builtin_isfinite(row[3])) {
            CHECK(false, "raw pair or formula %u", i);
            break;
        }
        sum += row[3];
    }
    CHECK(__builtin_fabsf(sum / header[2] - scope_work.math.dsp.lane[1].stats.mean) < 1e-4f, "filter continuity across chunks");
    struct scope_channel saved;
    scope_channel(1, &saved);
    out = execute_math("MATH:RAW?", 0);
    if (out.more) {
        scope_set_probe(1, saved.probe == 1 ? 10 : 1);
        CHECK(!math_raw_available(), "probe change invalidates stopped capture calibration");
        size_t bytes = out.more(NULL, 0, &out.ext);
        CHECK(bytes > 0 && out.ext[0] == 255 && scpi_error_pop() == -230, "never splice two calibrations");
        out.more(NULL, 0, NULL);
        scope_set_probe(1, saved.probe);
    }
    out = execute_math("MATH:RAW?", 0);
    if (out.more) {
        scope_ui_set_setting(UI_MATH_MODE, MX_ENV);
        size_t bytes = out.more(NULL, 0, &out.ext);
        CHECK(bytes > 0 && out.ext[0] == 255 && scpi_error_pop() == -230, "changed record poisons remaining frames");
        CHECK(out.more(NULL, 0, NULL) == 0, "dropped stream");
    }
    equal_inputs = false;
    execute_math("MATH:EXPR FFT,OFF,1", 0);
    execute_math("MATH:FFT:SET 4096,3,3,2,1,1,15,1,1", 0);
    frame();
    query_math("MATH:STAT?", "FFT");
    query_math("MATH:FFT:SET?", "4096,3,3,2,1,1,15,1,1");
    execute_math("MATH:FFT:RANG 1000,3000", 0);
    execute_math("MATH:FFT:RANG?", 0);
    execute_math("MATH:FFT:REF 1", 0);
    query_math("MATH:FFT:REF?", "1");
    execute_math("MATH:FFT:PEAK?", 0);
    execute_math("MATH:FFT:HARM?", 0);
    execute_math("MATH:FFT:MEAS?", 0);
    execute_math("MATH:MARK 0,2047", 0);
    query_math("MATH:MARK?", "0,2047");
    execute_math("MATH:MARK 0,2048", -222);
    execute_math("MATH:RAW?", -230);
    execute_math("MATH:RES", 0);
    query_math("MATH:STAT?", "OFF");
    query_math("MATH:PIN?", "0,0,0,0,0,0,0,0,0");
    scope_ui_set_setting(UI_DEC_PROTO, DECODE_UART);
    execute_math("MATH:EXPR SUB,OFF,1", -221);
    scope_ui_set_setting(UI_DEC_PROTO, DECODE_OFF);
}

int main(void) {
    scope_init();
    scope_ui_init("test");
    frame();
    test_cards_timer();
    test_back_table();
    test_tag();
    test_list();
    test_narrow_address();
    test_cards_boxes();
    test_fpga_install();
    test_span_record();
    test_refs_ours();
    test_decode_busy();
    test_decode_fresh();
    test_stop_toast();
    test_rate_shown();
    test_toast_free();
    test_segments();
    test_trigger_out();
    test_trig_rows_editing();
    test_quick_keys();
    test_trig_key();
    test_fine_vdiv();
    test_uart_trigger();  // with a menu opened by one before it
    test_i2c_trigger();
    test_analysis();
    test_math_channel();
    test_math_link();
    CHECK(bands_differ == 0, "%u bands drew another view than their frame's first", bands_differ);
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
