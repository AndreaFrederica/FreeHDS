#include "meter_screen.h"
#include "hot.h"
#include "language.h"

#include <string.h>

#include "../meteralarm.h"

// Rows below the status bar: the state row (CURRENT and its jack; HOLD, REL, auto hold, live), the digits with the unit
// column at their right, Min/Avg/Max, the trend when shown, the soft keys
#define STATE_Y 21
#define STATE_H 16
#define DIGITS_Y 40
#define TREND_DIGITS_H 70
#define BIG_DIGITS_END 154  // the big view: the digits are centred down to here
#define BIG_UNIT_Y 160      // the unit's capitals are 21 rows tall, the micro sign reaches 6 further down
#define BIG_STATS_Y 190     // the text's top; the capitals end 7 rows above the soft keys
#define KEYS_H UI_KEYS_H  // OpenOSC's cards, as the other screens
#define KEYS_Y UI_KEYS_Y
#define MARGIN 8
#define DEBUG_H 12

static bool is_ohm(const char *s) {
    return (s[0] == 'O' && s[1] == 'H' && s[2] == 'M') || ((uint8_t)s[0] == 0xCE && (uint8_t)s[1] == 0xA9);
}

void ui_meter_text(char *out, int cap, const char *in) {
    int k = 0;
    for (const char *s = in ? in : ""; *s && k + 1 < cap; s++) {
        if (is_ohm(s)) {
            out[k++] = UI_OHM[0];
            s += s[0] == 'O' ? 2 : 1;
        } else if (s[0] == 'u' && (s[1] == 'F' || s[1] == 'A' || s[1] == 'V' || is_ohm(s + 1))) {
            out[k++] = UI_MICRO[0];
        } else {
            out[k++] = *s;
        }
    }
    if (cap > 0) {
        out[k] = 0;
    }
}

// U15 range labels start with a whole number in the indicated unit (2V, 200mV, 750V...).
static int range_number(const char **label) {
    const char *s = *label;
    int n = 0;
    while (*s >= '0' && *s <= '9') {
        if (n > 999) return 0;
        n = n * 10 + (*s++ - '0');
    }
    *label = s;
    return n;
}

int ui_meter_permille(float value, const char *label) {
    if (!label) return -1;
    const char *s = label;
    float fs = (float)range_number(&s);
    switch (*s) {
    case 'p': fs *= 1e-12f; break;
    case 'n': fs *= 1e-9f; break;
    case 'u': fs *= 1e-6f; break;
    case 'm': fs *= 1e-3f; break;
    case 'k': fs *= 1e3f; break;
    case 'M': fs *= 1e6f; break;
    default: break;
    }
    float a = value < 0 ? -value : value;
    if (fs <= 0 || !(a >= 0)) {
        return -1;
    }
    return a >= fs ? 1000 : (int)(a / fs * 1000.0f + 0.5f);
}

static bool in_alarm(const ui_meter_view_t *v) { return v->alarm == METERALARM_HIGH || v->alarm == METERALARM_LOW; }

// The digits' and unit's: the voltage warning's first, then the limit alarm's, then the current functions' red
static uint8_t reading_colour(const ui_meter_view_t *v) {
    return v->hv && v->hv_colour ? v->hv_colour : in_alarm(v) ? UI_ACCENT : v->current ? UI_RED : UI_TEXT;
}

// The limit alarm's tag between X and RIGHT, shorter where the bar is full: ALARM while it watches, muted and in
// brackets while paused, lit with the limit passed
static void alarm_tag(const ui_meter_view_t *v, int x, int right) {
    static const char *const texts[][2] = {{"", ""}, {"(ALARM)", "(AL)"}, {"ALARM", "AL"}, {"ALARM HI", "HI"}, {"ALARM LO", "LO"}};
    if (v->alarm == METERALARM_IDLE || v->alarm > METERALARM_LOW) return;
    const char *t[] = {ui_tr(texts[v->alarm][0]), texts[v->alarm][1]};
    int room = right - x - (in_alarm(v) ? 8 : 2);  // a lit tag has a border
    int k = gfx_text_width(t[0], &font_small) > room;
    if (k && gfx_text_width(t[1], &font_small) > room) return;
    if (in_alarm(v)) {
        ui_tag(x, 1, 17, t[k], &font_small, v->current ? UI_WHITE : UI_ACCENT, UI_BLACK);
    } else {
        gfx_text(x, ui_readout_y(0), t[k], &font_small, v->current ? UI_WHITE : v->alarm == METERALARM_PAUSED ? UI_MUTED : UI_TEXT);
    }
}

static void status_bar(const ui_meter_view_t *v) {
    uint8_t text = v->current ? UI_WHITE : UI_TEXT;  // current mode: the whole bar red, nobody can miss it
    gfx_fill(0, 0, GFX_W, UI_STATUS_H - 1, v->current ? UI_RED : UI_BG);
    gfx_hline(0, UI_STATUS_H - 1, GFX_W, UI_FRAME);
    int x = ui_tag(2, 1, 17, ui_tr(v->func), &font_small, v->current ? UI_WHITE : UI_CH1,
                   v->current ? UI_RED : UI_BLACK) + 6;
    if (v->have_frame && v->ranged) {
        const char *manual = v->rec && v->alarm ? "MAN" : "MANUAL";  // both tags after it: no room for the word
        x = gfx_text(x, ui_readout_y(0), v->autorange ? "Auto" : ui_tr(manual), &font_small,
                     v->autorange || v->current ? text : UI_ACCENT) + 6;
    }
    if (v->have_frame && v->range[0]) x = gfx_text(x, ui_readout_y(0), v->range, &font_small, text) + 6;
    if (v->rec) x = ui_tag(x, 1, 17, ui_tr("REC"), &font_small, v->current ? UI_WHITE : UI_RED, v->current ? UI_RED : UI_WHITE) + 4;

    int r = GFX_W - 2 - 17, sy = ui_readout_y(0);
    if (v->current && v->battery_low) gfx_round_fill(r - 2, 3, 21, 13, UI_BG);  // the red icon on the bar's usual colour
    ui_battery(r, 5, v->battery, v->battery_low, v->battery_charging);
    r = ui_link_marks(ui_battery_text(r, v->battery, text), v->usb, v->ble) - 2;
    // The meter chip's link only when it is not up (owner: an OK link says nothing)
    static const char *const links[] = {"STARTING", "", "STALLED", "NO LINK"};
    const char *ln = ui_tr(links[v->link & 3]);
    if (v->link == UI_LINK_DOWN) {
        r -= gfx_text_width(ln, &font_small) + 6;
        ui_tag(r, 4, 11, ln, &font_small, v->current ? UI_WHITE : UI_RED, v->current ? UI_RED : UI_WHITE);
    } else if (v->link != UI_LINK_OK) {
        r -= gfx_text_width(ln, &font_small);
        gfx_text(r, sy, ln, &font_small, v->current ? UI_WHITE : UI_ACCENT);
    }
    alarm_tag(v, x, r);
}

// The state row's layout. Fitted before it is drawn, so meter_ui.c can ask what it shows
typedef struct {
    const gfx_font_t *f, *head, *loop_f, *live_f;  // the tags and what follows; CURRENT and the jack; the loop's text; LIVE
    const char *tag, *loop;               // HOLD or AUTO HOLD, NULL for none; the loop's text, or its end that fits
    int head_gap, gap, x, right;          // X: after the tags; RIGHT: where the items at the right begin
    bool ref, live, aux;
} row_t;

static void row_fit(const ui_meter_view_t *v, row_t *r) {
    memset(r, 0, sizeof *r);
    r->tag = ui_tr(v->hold ? "HOLD" : v->held || v->autohold ? "AUTO HOLD" : NULL);
    bool tight = v->current && r->tag && (v->rel || v->loop[0]);  // all in 12 px, closer together
    r->f = v->current ? &font_small : &font_medium;
    r->head = tight ? &font_small : &font_medium;
    r->gap = tight ? 4 : v->current ? 6 : 8;
    r->head_gap = tight ? 6 : 8;
    int x = MARGIN, right = GFX_W - MARGIN;
    if (v->current) x += gfx_text_width(ui_tr("CURRENT"), r->head) + r->head_gap;
    if (v->current && v->jack) x += gfx_text_width(v->jack, r->head) + r->gap;
    if (r->tag) x += gfx_text_width(r->tag, r->f) + (v->hold || v->held ? 6 : 0) + r->gap;
    if (v->rel) x += gfx_text_width(ui_tr("REL"), r->f) + 6 + (tight ? 4 : 6);
    r->x = x;

    if (v->hv) right -= STATE_H + STATE_H / 4 + 6;
    if (v->clamp[0]) right -= gfx_text_width(v->clamp, &font_medium) + 8;
    r->loop_f = r->tag || v->rel ? &font_small : &font_medium;
    for (r->loop = v->loop; gfx_text_width(r->loop, r->loop_f) > right - x;) {  // too wide: without its first parts (the state stays)
        const char *next = strchr(r->loop, ' ');
        r->loop = next ? next + 1 : "";
    }
    if (r->loop[0]) right -= gfx_text_width(r->loop, r->loop_f) + 8;
    const char *last = v->note ? v->note : v->dbm;
    if (last[0]) right -= gfx_text_width(last, &font_medium) + 8;
    r->right = right;

    int w = 0;
    r->live_f = r->f;
    for (int i = 0; v->live[0] && !r->live && i < 2; i++) {  // else in the small font
        if (i) r->live_f = &font_small;
        // Room for a sign it may get: noise about zero doesn't make it come and go
        w = gfx_text_width(ui_tr("LIVE"), r->live_f) + 5 + gfx_text_width(v->live, r->live_f) + (v->live[0] == '-' ? 0 : gfx_text_width("-", r->live_f));
        r->live = x + w <= right;
    }
    // The reference goes before the live reading: it is known, and the tag stays
    r->ref = v->rel && x + gfx_text_width(v->rel_ref, r->f) + (r->live ? r->gap + w : 0) <= right;
    if (v->aux[0] && !last[0] && !v->limits[0] && !r->live && !r->ref)
        r->aux = x + gfx_text_width(v->aux, &font_medium) <= right;
}

bool ui_meter_shows_live(const ui_meter_view_t *v) {
    row_t r;
    row_fit(v, &r);
    return r.live;
}

static int text_right(int right, int y, const char *s, const gfx_font_t *f, uint8_t c) {  // returns its left end
    right -= gfx_text_width(s, f);
    gfx_text(right, y, s, f, c);
    return right;
}

// What changes the reading's meaning, next to it: CURRENT and the jack to use, HOLD or auto hold, REL and its reference,
// the live reading beside a held one. At the right the clamp, loop or dBm, and the alarm's limits where there is room
static void state_row(const ui_meter_view_t *v) {
    row_t r;
    row_fit(v, &r);
    const gfx_font_t *f = r.f;
    int ty = gfx_text_top(STATE_Y, STATE_H, &font_medium), fy = gfx_text_top(STATE_Y, STATE_H, f), hy = gfx_text_top(STATE_Y, STATE_H, r.head);
    int x = MARGIN, right = GFX_W - MARGIN;
    if (v->hv) {  // the high-voltage mark at the right, before anything else: the leads carry it in any state
        right -= STATE_H + STATE_H / 4;
        ui_hv_mark(right, STATE_Y, STATE_H);
        right -= 6;
    }
    if (v->clamp[0]) right = text_right(right, ty, v->clamp, &font_medium, UI_CH1) - 8;  // the pill's yellow: CLAMP DC and it belong together
    if (r.loop[0]) right = text_right(right, gfx_text_top(STATE_Y, STATE_H, r.loop_f), r.loop, r.loop_f, UI_TEXT) - 8;
    if (v->note) text_right(right, ty, v->note, &font_medium, v->note_colour ? v->note_colour : UI_ACCENT);
    else if (v->dbm[0]) text_right(right, ty, v->dbm, &font_medium, UI_TEXT);  // AC volts as power (OpenOSC's dBm line; Meter > dBm)
    else if (r.aux) text_right(right, ty, v->aux, &font_medium, UI_TEXT);

    if (v->current) {
        x = gfx_text(x, hy, ui_tr("CURRENT"), r.head, UI_RED) + r.head_gap;
        if (v->jack) x = gfx_text(x, hy, v->jack, r.head, UI_TEXT) + r.gap;
    }
    if (v->hold || v->held) x = ui_tag(x, STATE_Y, STATE_H, r.tag, f, UI_RED, UI_WHITE) + r.gap;  // as the scope's STOP
    else if (r.tag) x = gfx_text(x, fy, r.tag, f, UI_MUTED) + r.gap;  // armed: waiting for a steady reading
    if (v->rel) ui_tag(x, STATE_Y, STATE_H, ui_tr("REL"), f, UI_VIOLET, UI_BLACK);
    x = r.x;
    if (r.ref) x = gfx_text(x, fy, v->rel_ref, f, UI_TEXT) + r.gap;
    if (r.live) {
        int ly = gfx_text_top(STATE_Y, STATE_H, r.live_f);
        x = gfx_text(x, ly, ui_tr("LIVE"), r.live_f, UI_MUTED) + 5;
        x = gfx_text(x, ly, v->live, r.live_f, UI_TEXT) + r.gap;
    }
    // Over the trend not beside another value: the colour runs
    bool runs = v->big || (!v->rel && !v->clamp[0] && !v->loop[0] && !v->dbm[0]);
    if (v->limits[0] && runs && x + gfx_text_width(v->limits, f) <= r.right) {
        text_right(r.right, fy, v->limits, f, in_alarm(v) ? UI_ACCENT : v->alarm == METERALARM_PAUSED ? UI_MUTED : UI_TEXT);
    }
}

// The unit with the widest prefix of its family at 2x ("mV" for volts, "MHz" for frequency): the trend view's unit
// column, so the digits keep their place when the prefix changes
static int unit_column(const char *unit) {
    const char *u = unit;
    if (u[0] && u[1] && (u[0] == 'p' || u[0] == 'n' || u[0] == 'm' || u[0] == 'k' || u[0] == 'M' || u[0] == UI_MICRO[0])) u++;
    return gfx_text_width("M", &font_plex_unit) + gfx_text_width(u, &font_plex_unit);
}

// The font the unit is drawn in: Plex 30, or Helvetica 14 for a loop's unit it lacks (%, °F, psi)
static const gfx_font_t *unit_font(const char *u) {
    for (; *u; u++) {
        if (!strchr(font_plex_unit.chars, *u)) return &font_medium;
    }
    return &font_plex_unit;
}

static void unit(const ui_meter_view_t *v, int y) {  // right-aligned, Y its top
    if (!v->have || !v->unit[0]) return;
    const gfx_font_t *f = unit_font(v->unit);
    int uw = gfx_text_width(v->unit, f);
    gfx_text(GFX_W - MARGIN - uw, y + font_plex_unit.ascent - f->ascent, v->unit, f, reading_colour(v));  // on Plex's baseline
}

#ifndef FREEHDS_NO_SEGMENTS
// FreeHDS's 36 x 64 seven-segment cells, with the original 5-column spacing.
// Each bevel is seven parallel strokes. Store the two ends of each stroke once
// for all digits, so this style needs neither an external font nor a bitmap buffer.
CODE_PATH(HOT) static void segment_digits(int x, int y, int w, int h, const char *text, uint8_t colour) {
    static const char chars[] = "0123456789- OLEr";
    static const uint8_t masks[] = {0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f,
                                    0x40, 0, 0x3f, 0x38, 0x79, 0x50};
    // Top, middle, upper side, lower side. End coordinates are exclusive.
    static const uint8_t ends[][14] = {
        {8,28, 7,29, 6,30, 5,31, 6,30, 7,29, 8,28},
        {8,27, 7,28, 6,29, 5,30, 5,30, 6,29, 7,28},
        {8,28, 7,29, 6,30, 5,30, 6,29, 7,28, 8,27},
        {36,56, 35,57, 34,58, 34,59, 35,58, 36,57, 37,56},
    };
    static const uint8_t shape[] = {0, 2, 3, 0, 3, 2, 1};
    static const uint8_t origin[] = {0, 29, 29, 57, 0, 0, 28};
    gfx_rect_t clip = gfx_clip_get();
    if (y > clip.y1 || y + h <= clip.y0) return;
    // A leading 1 in a five-digit reading occupies only its right-hand strokes.
    const char *first = text + (*text == '-');
    int width = -5, digits = 0;
    for (const char *p = text; *p; p++) {
        width += *p == '.' ? 13 : *p == '-' ? 35 : 41;
        if (*p >= '0' && *p <= '9') digits++;
    }
    int cut = digits == 5 && *first == '1' ? 27 : 0;
    width -= cut;
    if (width <= 0) return;
    // Keep the pitch stable across a sign change (221 columns for -18.888).
    int fit = width < 221 ? 221 : width;
    int scale = h * 1000 / 80;
    if (scale * fit > w * 1000) scale = w * 1000 / fit;
    int pos = w * 1000 - width * scale;
    for (; *text; text++) {
        if (*text == '.') {
            gfx_fill(x + pos / 1000, y + 57 * h / 64, (pos + 7 * scale) / 1000 - pos / 1000, h - 57 * h / 64, colour);
            pos += 13 * scale;
            continue;
        }
        if (text == first) pos -= cut * scale;
        const char *glyph = strchr(chars, *text);
        unsigned mask = glyph ? masks[glyph - chars] : 0;
        int trim = *text == '-' ? 6 : 0;
        for (int k = 0; k < 7; k++) {
            if (!(mask & (1U << k))) continue;
            const uint8_t *e = ends[shape[k]];
            bool vertical = shape[k] >= 2;
            for (int i = 0; i < 7; i++) {
                int a = origin[k] + i, b = e[2 * i], c = e[2 * i + 1];
                int y0 = (vertical ? b : a) * h / 64, y1 = (vertical ? c : a + 1) * h / 64;
                if (y + y1 <= clip.y0 || y + y0 > clip.y1) continue;
                int x0 = (pos + (vertical ? a : b) * scale) / 1000;
                int x1 = (pos + (vertical ? a + 1 : c - trim) * scale) / 1000;
                gfx_fill(x + x0, y + y0, x1 - x0, y1 - y0, colour);
            }
        }
        pos += (41 - trim) * scale;
    }
}
#endif

// The digits centred in the space below the state row (BOTTOM: its end): across the width in the big view (the unit is
// placed by the caller), beside a unit column on their baseline in the trend view. Returns the digits' bottom.
static int reading(const ui_meter_view_t *v, int bottom) {
    int w = GFX_W - 2 * MARGIN - (v->big ? 0 : unit_column(v->unit) + 6), h = bottom - DIGITS_Y;
    uint8_t c = v->have ? reading_colour(v) : v->current ? UI_RED : UI_MUTED;
    const char *text = v->have ? v->reading : "----";
    int dh = h;
#ifndef FREEHDS_NO_SEGMENTS
#ifndef FREEHDS_NO_PLEX
    if (v->segments)
#endif
        segment_digits(MARGIN, DIGITS_Y, w, h, text, c);
#endif
#ifndef FREEHDS_NO_PLEX
#ifndef FREEHDS_NO_SEGMENTS
    else
#endif
    {
        // Reserve colour runs for additional readouts and overlays on stock gateware.
        bool compact = v->debug || v->toast[0] || v->limits[0] || v->live[0] || v->rel || v->loop[0];
        dh = ui_meter_digits(MARGIN, DIGITS_Y, w, h, text, c, compact);
    }
#endif
    if (!v->big) unit(v, DIGITS_Y + (h + dh) / 2 - font_plex_unit.ascent);  // on the digits' baseline
    return DIGITS_Y + (h + dh) / 2;
}

// The wide scale shares a row with the unit. In trend view keep just the ticks and rail.
static void range_bar(const ui_meter_view_t *v, int y, int width) {
    // Clamp and process-loop readings use converted units, so show their relative span.
    const char *unit = v->range;
    int full = v->clamp[0] || v->loop[0] ? 0 : range_number(&unit);
    int step = width / 40;
    int span = step * 40;
    int x = MARGIN + (width - span) / 2;
    int h = v->big ? 7 : 4;
    int filled = v->ol ? span : (v->bar * span + 500) / 1000;
    uint8_t colour = v->ol ? UI_RED : reading_colour(v);
    if (colour == UI_TEXT) colour = UI_CH2;
    gfx_fill(x, y, span, h, UI_FRAME);
    if (filled) gfx_fill(x, y, filled, h, colour);
    for (int i = 0; i <= 40; i++) {
        int pos = x + i * step;
        bool major = i % 10 == 0;
        if (v->debug && !major) continue;  // reserve runs for the raw frame
        gfx_vline(pos, y + h + 1, major ? 5 : 2, major ? UI_TEXT : UI_MUTED);
        if (v->big && major) {
            char label[12];
            int quarters = (full ? full : 100) * (i / 10);
            if (quarters % 2) ui_fmt_fixed(label, quarters * 25, 2);
            else if (quarters % 4) ui_fmt_fixed(label, quarters * 5 / 2, 1);
            else ui_fmt_fixed(label, quarters / 4, 0);
            const char *text = i == 40 ? (full ? v->range : "100%") : label;
            int left = i == 0 ? pos : i == 40 ? pos - 40 : pos - 20;
            int align = i == 0 ? GFX_LEFT : i == 40 ? GFX_RIGHT : GFX_CENTRE;
            gfx_text_box(left, y + h + 6, 40, 13, text, &font_small, UI_MUTED, align);
        }
    }
}

// Min, average and max at fixed places in one font, whatever the function and the values; in the trend view N too, the
// readings' count, for which 14 px has no room. A value is at most 56 px wide at 14, 50 at 12 (meter_ui.c stat)
static void stats(const ui_meter_view_t *v, int y) {
    static const char *const labels[4] = {"MIN", "AVG", "MAX", "N"};
    static const int16_t places[2][4] = {{MARGIN, 90, 175, 264}, {MARGIN, 114, 220, 0}};
    char n[12];
    ui_fmt_fixed(n, (int32_t)(v->n > 999999 ? 999 : v->n > 99999 ? v->n / 1000 : v->n), 0);
    if (v->n > 99999) strcpy(n + 3, "k");
    const char *const values[4] = {v->min, v->avg, v->max, n};
    const gfx_font_t *f = v->big ? &font_medium : &font_small;
    for (int i = 0; i < (v->big ? 3 : 4); i++) {
        int x = gfx_text(places[v->big][i], y, labels[i], f, UI_MUTED) + (v->big ? 5 : 4);
        gfx_text(x, y, values[i], f, v->n ? UI_TEXT : UI_MUTED);
    }
}

// Bring-up counters (debug only): frames, bad frames and the newest raw frame
static void debug_line(const ui_meter_view_t *v, int y) {
    char b[14];
    int x = gfx_text(MARGIN, y, "Frames ", &font_small, UI_MUTED);
    x = gfx_text(x, y, ui_fmt_fixed(b, (int32_t)v->frames, 0), &font_small, UI_TEXT);
    x = gfx_text(x, y, "  Bad ", &font_small, UI_MUTED);
    gfx_text(x, y, ui_fmt_fixed(b, (int32_t)v->bad, 0), &font_small, v->bad ? UI_RED : UI_TEXT);
    gfx_text_box(130, y, GFX_W - MARGIN - 130, 10, v->frame_hex, &font_small, UI_MUTED, GFX_RIGHT);
}

CODE_PATH(HOT) void ui_meter_draw(const ui_meter_view_t *v) {
    gfx_clip_reset();
    gfx_clear(UI_BG);  // never 0: the FPGA layer stays hidden on this screen
    status_bar(v);
    state_row(v);
    bool bar = v->have && v->bar >= 0;
    if (v->big) {  // the digits, the unit under their right end, Min/Avg/Max across the width under it
        int bottom = BIG_DIGITS_END - (v->debug ? DEBUG_H : 0);
        reading(v, bottom);
        if (v->debug) debug_line(v, bottom + 1);
        if (bar) range_bar(v, BIG_UNIT_Y, GFX_W - 2 * MARGIN - 64);
        unit(v, BIG_UNIT_Y);
        stats(v, BIG_STATS_Y);
    } else {  // smaller digits, the Min/Avg/Max row under them, the trend down to the soft keys
        int y = DIGITS_Y + TREND_DIGITS_H;
        int bottom = bar ? y - 10 : y;
        reading(v, bottom);
        if (bar) range_bar(v, bottom + 3, GFX_W - 2 * MARGIN);
        y += 6;
        stats(v, y + font_medium.height - font_small.height);
        y += font_medium.height + 6;
        if (v->debug) {
            debug_line(v, y);
            y += DEBUG_H;
        }
        ui_trend(MARGIN, y, GFX_W - 2 * MARGIN, KEYS_Y - 5 - y, &v->trend, v->debug ? 300 : 600);  // the raw frame takes 800 runs
    }
    ui_key_t k[4];
    for (int i = 0; i < 4; i++) {
        k[i] = (ui_key_t){v->key_title[i], v->key_value[i], 0, v->key_title[i] != 0};
    }
    ui_softkeys(k, KEYS_Y, KEYS_H, v->key_sel);
    if (v->toast[0]) {
        ui_toast_at(v->toast, UI_ACCENT, v->big ? BIG_STATS_Y - 18 - 6 : KEYS_Y - 18 - 4);  // clear of the digits and Min/Avg/Max
    }
}
