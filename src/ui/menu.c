#include "menu.h"
#include "hot.h"
#include "menu_scope.h"
#ifdef FREEHDS_HAS_KEYPAD
#include <string.h>
#include "../meterfmt.h"
#endif
#include "language.h"

#include "../hot.h"
#include "../keys.h"

#define ROWS ((UI_MENU_H - 18) / UI_MENU_ROW)

void ui_menu_open(ui_menu_t *m, const ui_page_t *root, const ui_menu_ops_t *ops) {
#ifdef FREEHDS_HAS_KEYPAD
    m->pad.active = false;
#endif
    m->ops = ops;
    m->depth = 1;
    m->stack[0].page = root;
    m->stack[0].sel = 0;
    m->stack[0].top = 0;
    m->editing = false;
}

bool ui_menu_is_open(const ui_menu_t *m) { return m->depth > 0; }

const ui_item_t *ui_menu_item(const ui_menu_t *m) {
    if (!m->depth) {
        return 0;
    }
    const ui_page_t *p = m->stack[m->depth - 1].page;
    return &p->items[m->stack[m->depth - 1].sel];
}

static int choice_count(const ui_item_t *it) {
    const char *const *c = it->ref;
    int n = 0;
    while (c[n]) {
        n++;
    }
    return n;
}

static bool enabled(const ui_menu_t *m, const ui_item_t *it) {
    // A submenu row has no setting (id 0), so it always opens
    if (it->kind == UI_ITEM_MENU) return true;
    if (m->ops->enabled && !m->ops->enabled(it->id)) return false;
    if (it->kind == UI_ITEM_NUMBER) {  // a value past the editor's range stays read-only: its first key would clamp and apply it
        const ui_num_t *n = it->ref;
        int32_t v = m->ops->get(it->id);
        return v >= n->min && v <= n->max;
    }
    return true;
}

const char *ui_menu_value(const ui_menu_t *m, const ui_item_t *it, char *buf) {
    int32_t v = it->kind == UI_ITEM_MENU || it->kind == UI_ITEM_ACTION ? 0 : m->ops->get(it->id);
    switch (it->kind) {
    case UI_ITEM_CHOICE: {
        const char *t = m->ops->text ? m->ops->text(it->id) : 0;
        if (t) return t;
        int n = choice_count(it);
        return ((const char *const *)it->ref)[v >= 0 && v < n ? v : 0];
    }
    case UI_ITEM_TOGGLE:
        return v ? "ON" : "OFF";
    case UI_ITEM_NUMBER: {
        const ui_num_t *num = it->ref;
        const char *t = m->ops->text ? m->ops->text(it->id) : 0;
        if (t) return t;
        if (num->decimals == UI_NUM_HEX) {
            buf[0] = '0', buf[1] = 'x', buf[2 + num->digits] = 0;
            for (int i = 0; i < num->digits; i++) buf[1 + num->digits - i] = "0123456789ABCDEF"[v >> 4 * i & 15];
            return buf;
        }
        ui_fmt_fixed(buf, v, num->decimals);
        char *e = buf;
        while (*e) {
            e++;
        }
        for (const char *u = num->unit; u && *u && e < buf + 23; u++) {
            *e++ = *u;
        }
        *e = 0;
        return buf;
    }
    default:
        return "";
    }
}

static void step(ui_menu_t *m, const ui_item_t *it, int dir) {
    int32_t v = m->ops->get(it->id);
    if (it->kind == UI_ITEM_TOGGLE) {
        m->ops->set(it->id, !v);
    } else {
        int n = choice_count(it);
        m->ops->set(it->id, (v + dir + n) % n);
    }
}

static int leave(ui_menu_t *m) {
    m->depth--;
    return m->depth ? UI_MENU_REDRAW : UI_MENU_CLOSED;
}

CODE_PATH(COLD) static int enter(ui_menu_t *m, const ui_item_t *it) {
    switch (it->kind) {
    case UI_ITEM_MENU:
        if (m->depth < UI_MENU_DEPTH) {
            m->stack[m->depth].page = it->ref;
            m->stack[m->depth].sel = 0;
            m->stack[m->depth].top = 0;
            m->depth++;
        }
        return UI_MENU_REDRAW;
    case UI_ITEM_CHOICE:
    case UI_ITEM_TOGGLE:
        step(m, it, 1);
        return UI_MENU_CHANGED;
    case UI_ITEM_NUMBER: {
        const ui_num_t *n = it->ref;
        ui_numedit_begin(&m->edit, m->ops->get(it->id), n->min, n->max, n->decimals, n->digits, n->unit);
        if (n->grid) ui_numedit_grid(&m->edit);
        if (m->ops->quantum) ui_numedit_quantum(&m->edit, m->ops->quantum(it->id));
        if (n->decimals == UI_NUM_HEX && m->ops->text) m->edit.unit = m->ops->text(it->id);
        m->editing = true;
        return UI_MENU_REDRAW;
    }
    default:
        if (m->ops->action) {
            m->ops->action(it->id);
        }
        return UI_MENU_CHANGED;
    }
}

static int edit_key(ui_menu_t *m, const ui_item_t *it, int key) {
    bool trim = it->id >= UI_SYS_CAL_CH1 && it->id <= UI_SYS_CAL_CLEAR;
    switch (ui_numedit_key(&m->edit, key)) {
    case UI_EDIT_CHANGED:
        if (trim) return UI_MENU_REDRAW;
        if (m->edit.value != m->ops->get(it->id)) {
            m->ops->set(it->id, m->edit.value);  // applied live, so the effect shows while editing
            if (m->edit.decimals == UI_NUM_HEX && m->ops->text) m->edit.unit = m->ops->text(it->id);
            if (((const ui_num_t *)it->ref)->grid || m->edit.quantum) {
                m->edit.value = m->ops->get(it->id);  // the next step starts from what applied
            }
            return UI_MENU_CHANGED;
        }
        return UI_MENU_REDRAW;
    case UI_EDIT_DONE:
        m->editing = false;
        m->ops->set(it->id, m->edit.value);
        return UI_MENU_CHANGED;
    case UI_EDIT_CANCEL:
        m->editing = false;
        if (!trim) m->ops->set(it->id, m->edit.start);
        return UI_MENU_CHANGED;
    default:
        return UI_MENU_IGNORED;
    }
}

static void select(ui_menu_level_t *s, int row) {
    s->sel = (uint8_t)row;
    if (s->sel < s->top) {
        s->top = s->sel;
    } else if (s->sel >= s->top + ROWS) {
        s->top = (uint8_t)(s->sel - ROWS + 1);
    }
}

#ifdef FREEHDS_HAS_KEYPAD
static const char pad_digits[] = "789456123.0-";
static const char pad_units[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789%/.-+";

// Convert only at Apply. Never change a live generator or threshold as digits arrive.
SLOW static bool pad_number(const ui_numedit_t *edit, const char *p, int32_t *value) {
    bool negative = *p == '-';
    if (negative) p++;
    int fraction = -1;
    int64_t magnitude = 0;
    bool digit = false;
    while (*p) {
        if (*p == '.' && fraction < 0) fraction = 0;
        else {
            if (*p < '0' || *p > '9') return false;
            digit = true;
            magnitude = magnitude * 10 + (*p - '0');
            if (fraction >= 0) fraction++;
        }
        p++;
    }
    if (!digit || fraction > edit->decimals) return false;
    if (fraction < 0) fraction = 0;
    for (; fraction < edit->decimals; fraction++) {
        if (magnitude > INT32_MAX) return false;
        magnitude *= 10;
    }
    if (negative) magnitude = -magnitude;
    if (magnitude < edit->min || magnitude > edit->max) return false;
    *value = (int32_t)magnitude;
    return true;
}

CODE_PATH(COLD) static int pad_key(ui_menu_t *m, const ui_item_t *it, int key) {
    struct ui_pad *pad = &m->pad;
    int count = pad->unit ? (int)sizeof pad_units - 1 : (int)sizeof pad_digits - 1;
    int columns = pad->unit ? 12 : 3;
    char *text = pad->text;
    size_t len = strlen(text);
    pad->error = false;
    switch (key) {
    case KEY_LEFT: pad->index = (uint8_t)((pad->index + count - 1) % count); break;
    case KEY_RIGHT: pad->index = (uint8_t)((pad->index + 1) % count); break;
    case KEY_UP: case KEY_DOWN: {
        int next = pad->index + (key == KEY_UP ? -columns : columns);
        if (next < 0) next += ((count - 1 - pad->index) / columns + 1) * columns;
        if (next >= count) next %= columns;
        pad->index = (uint8_t)next;
        break;
    }
    case KEY_F1: {
        char c = pad->unit ? pad_units[pad->index] : pad_digits[pad->index];
        if (pad->replace) len = 0;
        pad->replace = false;
        if (len >= (pad->unit ? 4U : sizeof pad->text - 1)) pad->error = true;
        else {
            text[len] = c;
            text[len + 1] = 0;
        }
        break;
    }
    case KEY_F2:
        pad->replace = false;
        if (len) text[len - 1] = 0;
        break;
    case KEY_F3:
        if (pad->unit && len) {
            memset(ui_user_unit, 0, sizeof ui_user_unit);
            memcpy(ui_user_unit, text, len);
            m->ops->set(it->id, SENSOR_UNITS - 1);
        } else if (!pad->unit && pad_number(&m->edit, text, &m->edit.value)) {
            if (it->id >= UI_SYS_CAL_CH1 && it->id <= UI_SYS_CAL_CLEAR) {
                pad->active = false;  // preview until F1 confirms
                return UI_MENU_REDRAW;
            }
            m->ops->set(it->id, m->edit.value);
        } else {
            pad->error = true;
            break;
        }
        m->editing = pad->active = false;
        return UI_MENU_CHANGED;
    case KEY_BACK: case KEY_F4:
        pad->active = false;
        break;
    default: break;
    }
    return UI_MENU_REDRAW;
}

SLOW static void pad_draw(const ui_menu_t *m) {
    const struct ui_pad *pad = &m->pad;
    const char *chars = pad->unit ? pad_units : pad_digits;
    int columns = pad->unit ? 12 : 3;
    int width = 288 / columns, height = pad->unit ? 23 : 34;
    ui_panel(UI_MENU_X, UI_MENU_Y, UI_MENU_W, UI_MENU_H);
    gfx_text(16, 27, ui_tr(ui_menu_item(m)->name), &font_medium, UI_TEXT);
    gfx_text_box(160, 23, 143, 24, pad->text, &font_medium, pad->error ? UI_RED : UI_ACCENT, GFX_RIGHT);
    gfx_hline(16, 49, 288, pad->error ? UI_RED : UI_FRAME);
    for (int i = 0; chars[i]; i++) {
        int x = 16 + i % columns * width, y = 56 + i / columns * height;
        char digit[] = {chars[i], 0};
        gfx_fill(x, y, width - 2, height - 2, i == pad->index ? UI_SELECT : UI_BG);
        gfx_text_box(x, y, width - 2, height - 2, digit, &font_medium, UI_TEXT, GFX_CENTRE);
    }
    ui_key_t keys[] = {{"Input", "F1", UI_ACCENT, true}, {"Delete", "F2", 0, true},
                       {"Apply", "OK", UI_GREEN, true}, {"Discard", "Back", 0, true}};
    ui_softkeys(keys, UI_KEYS_Y, UI_KEYS_H, -1);
}
#endif

int ui_menu_key(ui_menu_t *m, int key) {
    if (!m->depth) {
        return UI_MENU_IGNORED;
    }
    const ui_item_t *it = ui_menu_item(m);
#ifdef FREEHDS_HAS_KEYPAD
    if (m->pad.active) return pad_key(m, it, key);
    if (key == KEY_F3 && ((m->editing && m->edit.decimals != UI_NUM_HEX) ||
                          (it->id == UI_SENSOR_UNIT && enabled(m, it)))) {
        m->pad = (struct ui_pad){.active = true, .replace = true, .unit = it->id == UI_SENSOR_UNIT};
        if (m->pad.unit) memcpy(m->pad.text, ui_user_unit, sizeof ui_user_unit);
        else ui_fmt_fixed(m->pad.text, m->edit.value, m->edit.decimals);
        return UI_MENU_REDRAW;
    }
#endif
    if (m->editing && key == KEY_MEASURE && it->id >= UI_SYS_CAL_CH1 && it->id <= UI_SYS_CAL_D0) {
        m->edit.value = 0;
        return UI_MENU_REDRAW;
    }
    if (m->editing) {
        return edit_key(m, it, key);
    }
    ui_menu_level_t *s = &m->stack[m->depth - 1];
    int n = s->page->count;
    if (s->page->jump && key >= KEY_F1 && key <= KEY_F3 && s->page->jump[key - KEY_F1] < n) {
        select(s, s->page->jump[key - KEY_F1]);
        it = ui_menu_item(m);
        return enabled(m, it) ? enter(m, it) : UI_MENU_REDRAW;
    }
    switch (key) {
    case KEY_UP:
    case KEY_DOWN:
        select(s, (s->sel + (key == KEY_UP ? n - 1 : 1)) % n);
        return UI_MENU_REDRAW;
    case KEY_RIGHT:
    case KEY_F1:
        return enabled(m, it) ? enter(m, it) : UI_MENU_IGNORED;
    case KEY_LEFT:
    case KEY_F2:
        if (it->kind == UI_ITEM_CHOICE || it->kind == UI_ITEM_TOGGLE) {
            if (!enabled(m, it)) {
                return UI_MENU_IGNORED;
            }
            step(m, it, -1);
            return UI_MENU_CHANGED;
        }
        return key == KEY_LEFT ? leave(m) : UI_MENU_IGNORED;
    case KEY_BACK:
    case KEY_F4:
        return leave(m);
    default:
        return UI_MENU_IGNORED;
    }
}

static void draw_title(const ui_menu_t *m, int x, int y, int w) {
    int tx = x + 6;
    // A four-level path can run into the row counter. Keep the parent and current page.
    int parents = w < UI_MENU_W ? 1 : 2;
    for (int i = m->depth > parents ? m->depth - parents : 0; i < m->depth; i++) {
        bool last = i == m->depth - 1;
        int ty = gfx_text_top(y + 1, 16, &font_medium);  // the header: rows 1-16, its line at 17
        tx = gfx_text(tx, ty, ui_tr(m->stack[i].page->title), &font_medium, last ? UI_ACCENT : UI_MUTED);
        if (!last) {
            tx = gfx_text(tx + 3, ty, UI_TRI_RIGHT, &font_medium, UI_FRAME) + 3;
        }
    }
    const ui_menu_level_t *s = &m->stack[m->depth - 1];
    char pos[8], *p = pos;
    int a = s->sel + 1, b = s->page->count;
    if (a >= 10) *p++ = (char)('0' + a / 10);
    *p++ = (char)('0' + a % 10);
    *p++ = '/';
    if (b >= 10) *p++ = (char)('0' + b / 10);
    *p++ = (char)('0' + b % 10);
    *p = 0;
    gfx_text_box(x, y + 1, w - 8, 16, pos, &font_medium, UI_MUTED, GFX_RIGHT);  // the title's font
}

static void draw_row(const ui_menu_t *m, const ui_item_t *it, int x, int y, int w, bool sel) {
    bool on = enabled(m, it);
    if (sel) {
        gfx_fill(x, y, w, UI_MENU_ROW, UI_SELECT);
        gfx_fill(x, y, 2, UI_MENU_ROW, UI_ACCENT);
    }
    uint8_t nc = on ? UI_TEXT : UI_MUTED;
    int right = it->kind == UI_ITEM_ACTION || it->kind == UI_ITEM_MENU ? 20 : it->kind == UI_ITEM_TOGGLE ? 51 : 100;
    gfx_text_box(x + 6, y, w - right, UI_MENU_ROW, ui_tr(it->name), &font_medium, nc, GFX_LEFT);
    int vx = x + w - 6;  // right edge of the value column
    char buf[24];
    switch (it->kind) {
    case UI_ITEM_MENU:
        gfx_text(vx - 6, y + 4, UI_TRI_RIGHT, &font_small, sel ? UI_ACCENT : UI_MUTED);
        break;
    case UI_ITEM_TOGGLE: {
        bool v = m->ops->get(it->id) != 0;
        gfx_text_box(vx - 60, y, 60, UI_MENU_ROW, ui_tr(v ? "ON" : "OFF"), &font_medium, v ? UI_GREEN : UI_MUTED, GFX_RIGHT);  // the row's font
        break;
    }
    case UI_ITEM_NUMBER:
        if (sel && m->editing) {
            ui_numedit_draw(&m->edit, vx - 120, y, 120, UI_MENU_ROW, &font_medium);
            break;
        }
        // fall through
    case UI_ITEM_CHOICE: {
        const char *value = it->kind == UI_ITEM_NUMBER && !on && it->id != UI_SYS_CAL_TAG ? "--" : ui_menu_value(m, it, buf);
        const char *v = it->id == UI_MATH_MODE ? ui_math_tr(value) : ui_tr_value(value);
        uint8_t vc = !on ? UI_MUTED : sel ? UI_ACCENT : UI_TEXT;
        int ty = gfx_text_top(y, UI_MENU_ROW, &font_medium);  // values in font_medium, as the names
        if (sel && it->kind == UI_ITEM_CHOICE && on) {
            int r = gfx_text(vx - gfx_char_width('>', &font_medium), ty, ">", &font_medium, UI_MUTED);
            int vw = gfx_text_width(v, &font_medium);
            int l = r - gfx_char_width('>', &font_medium) - 3 - vw;
            gfx_text(l, ty, v, &font_medium, vc);
            gfx_text(l - 3 - gfx_char_width('<', &font_medium), ty, "<", &font_medium, UI_MUTED);
        } else {
            gfx_text_box(vx - 110, y, 110, UI_MENU_ROW, v, &font_medium, vc, GFX_RIGHT);
        }
        break;
    }
    default:
        break;
    }
}

static void draw_menu(const ui_menu_t *m, bool preview) {
    if (!m->depth) {
        return;
    }
#ifdef FREEHDS_HAS_KEYPAD
    if (m->pad.active) {
        pad_draw(m);
        return;
    }
#endif
    const ui_menu_level_t *s = &m->stack[m->depth - 1];
    int n = s->page->count;
    const int w = preview ? 204 : UI_MENU_W;
    const int x = GFX_W - UI_MENU_X - w, h = 20 + (n < ROWS ? n : ROWS) * UI_MENU_ROW;
    // Keep the live preview and both M legends clear on short pages.
    int y = preview && UI_MENU_Y + 32 + h < UI_KEYS_Y ? UI_MENU_Y + 32 : UI_MENU_Y;
    gfx_fill(x + 3, y + 3, w, h, UI_BLACK);  // shadow over the trace
    ui_panel(x, y, w, h);
    draw_title(m, x, y, w);
    gfx_hline(x + 1, y + 17, w - 2, UI_FRAME);
    for (int i = s->top; i < n && i < s->top + ROWS; i++) {
        draw_row(m, &s->page->items[i], x + 2, y + 18 + (i - s->top) * UI_MENU_ROW, w - 8, i == s->sel);
    }
    if (n > ROWS) {
        int th = ROWS * UI_MENU_ROW, ty = y + 18;
        gfx_fill(x + w - 4, ty, 2, th, UI_BG);
        gfx_fill(x + w - 4, ty + th * s->top / n, 2, th * ROWS / n, UI_MUTED);
    }
    ui_key_t keys[4];
    ui_menu_keys(m, keys);
    ui_softkeys(keys, UI_KEYS_Y, UI_KEYS_H, -1);
}

void ui_menu_draw(const ui_menu_t *m) { draw_menu(m, false); }
void ui_menu_draw_preview(const ui_menu_t *m) { draw_menu(m, true); }

void ui_menu_keys(const ui_menu_t *m, ui_key_t keys[4]) {
    for (int i = 0; i < 4; i++) {
        keys[i] = (ui_key_t){0};
    }
    const ui_item_t *it = ui_menu_item(m);
    if (!it) {
        return;
    }
    if (m->editing) {
        ui_numedit_keys(&m->edit, keys);
#ifdef FREEHDS_HAS_KEYPAD
        if (m->edit.decimals != UI_NUM_HEX) keys[2] = (ui_key_t){"Input", "123", UI_ACCENT, true};
#endif
        return;
    }
    bool on = enabled(m, it);
#ifdef FREEHDS_HAS_KEYPAD
    if (it->id == UI_SENSOR_UNIT) keys[2] = (ui_key_t){"Input", "ABC", UI_ACCENT, on};
#endif
    static const char *const verbs[] = {"Open", "Next", "Switch", "Edit", "Run"};
    const ui_page_t *p = m->stack[m->depth - 1].page;
    if (p->jump) {  // F1-F3 name the rows they jump to
        for (int i = 0; i < 3; i++) {
            const ui_item_t *j = p->jump[i] < p->count ? &p->items[p->jump[i]] : 0;
            if (j) keys[i] = (ui_key_t){j->name, verbs[j->kind], 0, enabled(m, j)};
        }
    } else {
        keys[0] = (ui_key_t){it->name, verbs[it->kind], UI_ACCENT, on};
#ifdef UBL_SPI1_AB
        if (it->id == UI_SYS_BIOS) keys[0] = (ui_key_t){"BIOS", "Open", UI_ACCENT, on};
#endif
        if (it->kind == UI_ITEM_CHOICE) {
            keys[1] = (ui_key_t){it->name, "Previous", 0, on};
        }
    }
    keys[3] = (ui_key_t){"Menu", m->depth > 1 ? "Back" : "Close", 0, true};
}

uint32_t ui_menu_state(const ui_menu_t *m) {
    const ui_item_t *it = ui_menu_item(m);
    if (!it) return 0;
    return m->depth | (m->editing ? 0x80U : 0U) | (uint32_t)it->id << 16;
}
