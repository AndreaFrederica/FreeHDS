#include "language.h"
#include <string.h>

enum ui_language ui_language;

static const struct {
    const char *en, *zh;
} labels[] = {
#include "zh_cn.inc"
};

const char *ui_tr(const char *label) {
    if (ui_language != UI_ZH_CN || !label || !*label) return label;
    int lo = 0, hi = sizeof labels / sizeof labels[0];
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        int cmp = strcmp(label, labels[mid].en);
        if (!cmp) return labels[mid].zh;
        if (cmp < 0) hi = mid;
        else lo = mid + 1;
    }
    return label;
}

// The generator's Log waveform and the meter's Log toggle share an English name.
const char *ui_tr_value(const char *value) {
    if (ui_language == UI_ZH_CN && value && !strcmp(value, "Log")) return ui_tr("Log wave");
    return ui_tr(value);
}

static const struct {
    uint16_t code;
    uint8_t bits[24];
} glyphs[] = {
#include "hanzi.inc"
};

const uint8_t *ui_hanzi(uint16_t code) {
    int lo = 0, hi = sizeof glyphs / sizeof glyphs[0];
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (code == glyphs[mid].code) return glyphs[mid].bits;
        if (code < glyphs[mid].code) hi = mid;
        else lo = mid + 1;
    }
    return NULL;
}
