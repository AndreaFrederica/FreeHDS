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

// Byte offsets replace one native pointer per entry without transient buffers.
#define FIELD_NAME(n) translation_##n
#define FIELD(n) FIELD_NAME(n)
struct translations {
#define LABEL(en, zh) char FIELD(__LINE__)[sizeof(zh)];
#include "zh_cn.inc"
#undef LABEL
};
_Static_assert(sizeof(struct translations) <= UINT16_MAX, "translation pool too large");
static const struct translations chinese = {
#define LABEL(en, zh) zh,
#include "zh_cn.inc"
#undef LABEL
};
static const char *const labels[] = {
#define LABEL(en, zh) en,
#include "zh_cn.inc"
#undef LABEL
};
static const uint16_t offsets[] = {
#define LABEL(en, zh) offsetof(struct translations, FIELD(__LINE__)),
#include "zh_cn.inc"
#undef LABEL
};
#undef FIELD
#undef FIELD_NAME

static const char *chinese_label(const char *label) {
    if (!label || !*label) return label;
#ifdef EXTERNAL_FONTS
    if (!fontstore_ready()) return label;
#endif
    int lo = 0, hi = sizeof labels / sizeof labels[0];
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        int cmp = strcmp(label, labels[mid]);
        if (!cmp) return (const char *)&chinese + offsets[mid];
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
    bool chinese = ui_readout_language == READOUT_SYSTEM ? ui_language == UI_ZH_CN : ui_readout_language == READOUT_ZH_CN;
    if (!chinese || !label) return label;
    return !strcmp(label, "Vpp") ? chinese_label("Peak-peak") : chinese_label(label);
}

// The generator's Log waveform and the meter's Log toggle share an English name.
const char *ui_tr_value(const char *value) {
    if (ui_language == UI_ZH_CN && value && !strcmp(value, "Log")) return ui_tr("Log wave");
    return ui_tr(value);
}

#include "hanzi.inc"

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
        if (code < glyph_codes[mid]) hi = mid;
        else lo = mid + 1;
    }
    return NULL;
}
