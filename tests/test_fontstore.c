#include <stdio.h>
#include <stdlib.h>
#include "fake_dataflash.h"
#include "fontstore.h"
#include "dataflash_policy.h"
#include "ui/language.h"
#include "ui/hanzi.inc"

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "line %d: %s\n", __LINE__, #expr); exit(1); } } while (0)
static uint8_t image[FONT_BYTES];

static void boot(void) {
    fd_power_cycle();
    df_init(&fd_bus);
    CHECK(df_open() == DF_READY);
    fontstore_open();
}

int main(int argc, char **argv) {
    CHECK(argc == 2);
    FILE *f = fopen(argv[1], "rb");
    CHECK(f && fread(image, 1, sizeof image, f) == sizeof image && fgetc(f) == EOF);
    fclose(f);
    fd_reset();
    boot();
    CHECK(!dataflash_policy_erase(DF_FONT_MARK));
    CHECK(!dataflash_policy_write(DF_FONT_MARK + 7, 2));
    CHECK(!dataflash_policy_write(DF_SIZE - 1, 2));
    CHECK(!dataflash_policy_erase(DF_FONT_MARK - DF_SECTOR));
    CHECK(!fontstore_ready() && !fontstore_begin(FONT_BYTES, FONT_CRC ^ 1));
    fd_poke(DF_SIZE - 1, 0);
    CHECK(!fontstore_begin(FONT_BYTES, FONT_CRC) && !fd.erases);
    fd_reset();
    boot();
    CHECK(fontstore_begin(FONT_BYTES, FONT_CRC));
    CHECK(!fontstore_put(1, image, 144));
    CHECK(fontstore_put(0, image, 144) && fontstore_put(0, image, 144));
    CHECK(!fontstore_put(0, image + 1, 144) && !fontstore_finish());
    boot();
    CHECK(!fontstore_ready());
    for (int damaged = 1; damaged >= 0; damaged--) {
        CHECK(fontstore_begin(FONT_BYTES, FONT_CRC));
        image[5] ^= damaged;
        for (unsigned i = 0; i < FONT_BYTES; i += 144) {
            unsigned n = FONT_BYTES - i;
            CHECK(fontstore_put(i, image + i, n > 144 ? 144 : n));
        }
        image[5] ^= damaged;
        CHECK(fontstore_finish() == !damaged);
        boot();
        CHECK(fontstore_ready() == !damaged);
    }
    CHECK(!fontstore_begin(FONT_BYTES, FONT_CRC));
    uint16_t palette[13] = {42}, readback[13];
    CHECK(!fontstore_save_theme(0, palette) && !fontstore_save_theme(9, palette));
    CHECK(!fontstore_theme(1, readback));
    CHECK(fontstore_save_theme(1, palette) && fontstore_save_theme(1, palette));
    palette[0] = 43;
    CHECK(fontstore_save_theme(1, palette));
    boot();
    CHECK(fontstore_theme(1, readback) && readback[0] == 43);
    fd_poke(DF_THEME_BASE + 32, 0);
    boot();
    CHECK(fontstore_theme(1, readback) && readback[0] == 42);
    CHECK(fontstore_save_theme(8, palette) && fontstore_theme(8, readback) && readback[0] == 43);
    CHECK(!dataflash_policy_write(DF_THEME_BASE + 1, 32));
    for (unsigned i = 3; i < (DF_FONT_BASE - DF_THEME_BASE) / 32; i++) {
        palette[0]++;
        CHECK(fontstore_save_theme(2, palette));
    }
    CHECK(!fontstore_save_theme(3, palette));
    CHECK(fontstore_theme(8, readback) && readback[0] == 43);
    uint8_t rows[22];
    unsigned count = sizeof glyph_codes / sizeof glyph_codes[0];
    for (unsigned g = 0; g < count; g++) {
        CHECK(ui_hanzi(glyph_codes[g], rows) == rows);
        for (unsigned i = 0; i < 121; i++) {
            unsigned bit = g * 121 + i;
            unsigned col = 10 - i % 11;
            CHECK(((rows[2 * (i / 11) + col / 8] >> (7 - col % 8)) & 1) == ((glyph_bits[bit / 8] >> (bit % 8)) & 1));
        }
    }
    ui_language = UI_ZH_CN;
    static const struct { const char *key, *text; } labels[] = {
#define LABEL(en, zh) {en, zh},
#include "ui/zh_cn.inc"
#undef LABEL
    };
    for (unsigned i = 0; i < sizeof labels / sizeof labels[0]; i++) {
        uint64_t before = fd.now_ns;
        CHECK(!strcmp(ui_tr(labels[i].key), labels[i].text));
        CHECK(fd.now_ns - before == 6 * FD_BYTE_NS);  // opcode, 24-bit address, two bytes
    }
    unsigned last = DF_FONT_BASE + 12 + FONT_BYTES - 1;
    fd_poke(last, fd_mem[last] ^ 1);
    boot();
    CHECK(!fontstore_ready() && !ui_hanzi(glyph_codes[0], rows) && !strcmp(ui_tr("ALARM"), "ALARM"));
    CHECK(fd_clean());
    printf("%u glyphs verified, upload replay, reboot and CRC fallback passed\n", count);
    return 0;
}
