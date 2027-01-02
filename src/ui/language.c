#ifdef EXTERNAL_FONTS
#include "fontstore.h"
#endif
#include "language.h"
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

enum ui_language ui_language;
enum readout_language ui_readout_language;

void ui_set_readout_language(int value) {
    ui_readout_language = value == READOUT_EN || value == READOUT_ZH_CN ? value : READOUT_SYSTEM;
}

#ifndef FREEHDS_NO_CHINESE
#include "translation_pool.h"
#include "hanzi.inc"
#include "math_hanzi.inc"

// Keep the external FHDFONT1 index and all existing glyph numbers stable.
// Only the additional math glyphs and short labels reside in application flash.
#define MATH_JOIN_(a, b) a##b
#define MATH_WORD(n) MATH_JOIN_(math_word_, n)
#define LABEL(en, zh) static const char MATH_WORD(__LINE__)[] __attribute__((section(".math_zh.words"))) = en "\0" zh;
#include "math_zh.inc"
#undef LABEL
static const char *const math_words[] __attribute__((section(".math_zh.index"))) = {
#define LABEL(en, zh) MATH_WORD(__LINE__),
#include "math_zh.inc"
#undef LABEL
};
#undef MATH_WORD
#undef MATH_JOIN_

static const char *math_chinese(const char *s) {
    if (!s || !*s) return s;
#ifdef EXTERNAL_FONTS
    if (!fontstore_ready()) return s;
#endif
    int lo = 0, hi = sizeof math_words / sizeof math_words[0];
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        int cmp = strcmp(s, math_words[mid]);
        if (!cmp) return math_words[mid] + strlen(s) + 1;
        if (cmp < 0) hi = mid;
        else lo = mid + 1;
    }
    return s;
}

const char *ui_math_tr(const char *s) {
    return ui_language == UI_ZH_CN ? math_chinese(s) : s;
}

static bool chinese_readouts(void) {
    return ui_readout_language == READOUT_SYSTEM ? ui_language == UI_ZH_CN : ui_readout_language == READOUT_ZH_CN;
}

const char *ui_math_readout_label(const char *s) {
    return chinese_readouts() ? math_chinese(s) : s;
}

static const char *const labels[] = {
#define LABEL(en, zh) en,
#include "zh_cn.inc"
#undef LABEL
};
_Static_assert(TRANSLATION_COUNT == sizeof labels / sizeof labels[0], "translation count");

static const char *decode_label(unsigned id, const char *fallback) {
#ifdef FREEHDS_EXTERNAL_INDEX
    _Static_assert(FONT_INDEX_OFFSET + 2 * TRANSLATION_COUNT == FONT_BYTES, "stale index");
    uint16_t entry = 0;
    fontstore_read(FONT_INDEX_OFFSET + 2 * id, (uint8_t *)&entry, sizeof entry);
#else
    uint16_t entry = offsets[id];
#endif
    unsigned start = entry & 2047, length = entry >> 11;
    if (!length || (start + length) * 9 > sizeof chinese * 8) return fallback;
    static char cache[8][TRANSLATION_CAPACITY];
    static unsigned next;
    char *result = cache[next++ % 8];
    unsigned used = 0;
    for (unsigned i = start; i < start + length; i++) {
        const uint8_t *p = chinese + (9 * i) / 8;
        unsigned symbol = ((p[0] | p[1] << 8) >> (i % 8)) & 511;
        if (symbol < 96) {
            if (used + 1 >= TRANSLATION_CAPACITY) return fallback;
            result[used++] = (char)(32 + symbol);
        } else {
            if (symbol - 96 >= sizeof glyph_codes / sizeof *glyph_codes ||
                used + 3 >= TRANSLATION_CAPACITY) return fallback;
            unsigned code = glyph_codes[symbol - 96];
            result[used++] = (char)(0xe0 | (code >> 12));
            result[used++] = (char)(0x80 | ((code >> 6) & 63));
            result[used++] = (char)(0x80 | (code & 63));
        }
    }
    result[used] = 0;
    return result;
}

static const char *chinese_label(const char *label) {
    if (!label || !*label) return label;
#ifdef EXTERNAL_FONTS
    if (!fontstore_ready()) return label;
#endif
    int lo = 0, hi = sizeof labels / sizeof labels[0];
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        int cmp = strcmp(label, labels[mid]);
        if (!cmp) return decode_label((unsigned)mid, label);
        if (cmp < 0) hi = mid;
        else lo = mid + 1;
    }
    return label;
}

const char *ui_tr(const char *label) {
#ifdef EXTERNAL_FONTS
    if (!fontstore_ready() && label && !strcmp(label, "简体中文")) return "Chinese";
#endif
    return ui_language == UI_ZH_CN ? chinese_label(label) : label;
}

const char *ui_readout_label(const char *label) {
    if (!chinese_readouts() || !label) return label;
    return !strcmp(label, "Vpp") ? chinese_label("Peak-peak") : chinese_label(label);
}

// The generator's Log waveform and the meter's Log toggle share an English name.
const char *ui_tr_value(const char *value) {
    if (ui_language == UI_ZH_CN && value && !strcmp(value, "Log")) return ui_tr("Log wave");
    return ui_tr(value);
}

static const uint8_t *unpack_rows(const uint8_t *src, unsigned bit, uint8_t rows[22]) {
    uint32_t bits = *src++ >> (bit % 8);
    unsigned available = 8 - bit % 8;
    for (int i = 0; i < 22; i += 2) {
        while (available < 11) {
            bits |= (uint32_t)*src++ << available;
            available += 8;
        }
        rows[i] = (uint8_t)(bits >> 3);
        rows[i + 1] = (uint8_t)(bits << 5);
        bits >>= 11;
        available -= 11;
    }
    return rows;
}

const uint8_t *ui_hanzi(uint16_t code, uint8_t rows[22]) {
    int lo = 0, hi = sizeof glyph_codes / sizeof glyph_codes[0];
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (code == glyph_codes[mid]) {
            // Glyphs share boundary bytes. Skip the previous glyph's tail.
            unsigned bit = 121U * (unsigned)mid;
#ifdef EXTERNAL_FONTS
            if (!fontstore_ready()) return NULL;
            _Static_assert(sizeof glyph_bits == FONT_HANZI_BYTES, "stale font pack");
            // Right-align the 16 packed bytes. Before row i writes two
            // bytes, at least ceil(11*(i+1)/8) input bytes have been read.
            // With six bytes of headroom output never overtakes input.
            fontstore_read(bit / 8, rows + 6, 16);
            const uint8_t *src = rows + 6;
#else
            const uint8_t *src = glyph_bits + bit / 8;
#endif
            return unpack_rows(src, bit, rows);
        }
        if (code < glyph_codes[mid]) hi = mid;
        else lo = mid + 1;
    }
    lo = 0;
    hi = sizeof math_glyph_codes / sizeof math_glyph_codes[0];
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (code == math_glyph_codes[mid]) {
            unsigned bit = 121U * (unsigned)mid;
            return unpack_rows(math_glyph_bits + bit / 8, bit, rows);
        }
        if (code < math_glyph_codes[mid]) hi = mid;
        else lo = mid + 1;
    }
    return NULL;
}
#endif
