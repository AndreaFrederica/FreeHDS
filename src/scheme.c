#include "scheme.h"

#include <string.h>

#include "hot.h"
#include "ui/gfx.h"

static const uint16_t standard[13] = GFX_PALETTE_STANDARD;
// C0 background, C1 panels, C4 selection, C5 text, C6 labels, C8-CC accent, green, red, violet, pink;
// C2, C3 and C7 are copied from standard (tools/theme_mockup.py draws this table)
static const uint16_t contrast[13] = {
    0x0000, 0x18C3, 0, 0, 0x0011, 0xFFFF, 0xD6BA, 0, 0xFD20, 0x07E0, 0xF800, 0xC81F, 0xF81F,
};

uint16_t scheme_palette[13] = GFX_PALETTE_STANDARD;
static bool contrast_on;

SLOW void scheme_set_contrast(bool on) {
    contrast_on = on;
    memcpy(scheme_palette, on ? contrast : standard, sizeof scheme_palette);
    scheme_palette[2] = standard[2];  // C2, C3, C7: the FPGA's trace and grid colours
    scheme_palette[3] = standard[3];
    scheme_palette[7] = standard[7];
}

bool scheme_contrast(void) { return contrast_on; }

#ifdef EXTERNAL_FONTS
#include "fontstore.h"
static unsigned selected;
unsigned scheme_selected(void) { return selected; }

SLOW void scheme_select(unsigned index) {
    static const uint16_t presets[][13] = {
        {0x0800,0x2080,0,0,0x6300,0xffb2,0xd568,0,0xff00,0xbfe0,0xfa40,0xfdbf,0xfd7e},
        {0x0064,0x0128,0,0,0x02b0,0xe7ff,0x9639,0,0x3fff,0x57f8,0xfa69,0xb4ff,0xfa1f},
        {0x0000,0x0101,0,0,0x0244,0xa7f4,0x6570,0,0x67ee,0x07e0,0xfa40,0x8dff,0xfad5},
        {0x1005,0x284a,0,0,0x5111,0xf7df,0xab7c,0,0x1fff,0x67ee,0xf9e8,0xbc9f,0xfab9},
        {0x1804,0x3087,0,0,0x6249,0xff7b,0xd532,0,0xfca4,0x87ec,0xf9eb,0xcaff,0xfb7d},
        {0x1082,0x2104,0,0,0x4208,0xffff,0xbdf7,0,0xffde,0xbfd7,0xfbad,0xd5bf,0xfdbb},
    };
    selected = index < 16 ? index : 0;
    scheme_set_contrast(selected == 1);
    if (selected >= 8) fontstore_theme(selected - 7, scheme_palette);
    else if (selected >= 2) memcpy(scheme_palette, presets[selected - 2], sizeof scheme_palette);
    scheme_palette[2] = standard[2];
    scheme_palette[3] = standard[3];
    scheme_palette[7] = standard[7];
}
#endif
