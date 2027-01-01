// Native packet harness. No physical USB timing, PHY or flash controller.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#define HW_H
static volatile uint32_t regs[256], ram[256], clockreg;
#define USBD_RAM_BASE ram
#define USBD_BASE 0
#define REG32(a) regs[(a) / 4]
#define RCU_APB2EN clockreg
#define RCU_APB1EN clockreg
#define RCU_APB1RST clockreg
#define RCU_CFG0 clockreg
#define RCU_CFG0_USBDPSC 0
#define RCU_USBDPSC_DIV2_5 0
#define RCU_APB2_PC 0
#define RCU_APB2_PB 0
#define RCU_APB1_USBD 0
#define gpio_read(a, b) 1
#define gpio_config(a, b, c) ((void)0)
#define gpio_set(a, b) ((void)0)
#define gpio_clear(a, b) ((void)0)
#include "../boot/rescue.c"
static unsigned char src[SLOT_BYTES], internal[SLOT_BYTES], journal[8192];
static unsigned writes;
static int fail = -1;
static bool replace(uint32_t addr, const void *p) {
    assert(addr == SLOT_A_BASE + writes * FLASH_PAGE && addr + FLASH_PAGE <= COMMIT_PAGE);
    if ((int)writes == fail)
        return false;
    memcpy(internal + writes++ * FLASH_PAGE, p, FLASH_PAGE);
    return true;
}
static bool rd(void *ctx, uint32_t off, void *dst, size_t n) {
    assert(off + n <= 8192);
    memcpy(dst, journal + off, n);
    return true;
}
static bool erase(void *ctx, uint32_t off, uint32_t n) {
    assert(off + n <= 8192);
    memset(journal + off, 255, n);
    return true;
}
static bool prog(void *ctx, uint32_t off, const void *src, size_t n) {
    assert(off + n <= 8192);
    memcpy(journal + off, src, n);
    return true;
}
static struct storage s = {
    .internal = internal, .replace = replace, .io = {NULL, {0, 4096}, 4096, rd, erase, prog}};
bool board_power_key(void) { return false; }
void board_power_off(void) { abort(); }
void board_run_led_init(bool on) {}
void board_run_led(bool on) {}
static void setup(unsigned r, unsigned v, unsigned n) {
    EP = 0x8800;
    PM[3] = 8;
    PM[RX] = r;
    PM[RX + 1] = v;
    PM[RX + 2] = 0;
    PM[RX + 3] = n;
}
void board_watchdog_feed(void) {
    static unsigned step;
    unsigned k = step++;
    USB(0x44) = 0;
    switch (k) {
    case 0:
        USB(0x44) = 1024;
        return;
    case 1:
        setup(0x680, 256, 18);
        return;
    case 2:
        assert(PM[1] == 18 && PM[TX + 4] == 0x1209);
        setup(0x4dc0, 0, 255);
        PM[RX + 2] = 7;
        return;
    case 3:
    case 4:
        assert(PM[1] == 64);
        EP = 128;
        return;
    case 5:
        assert(PM[1] == 34);
        setup(0x900, 1, 0);
        return;
    case 6:
        setup(0x5240, 0, 0);
        return;
    case 7:
        setup(0x5340, 1, 64);
        return;
    case 8:
        assert((EP & 0x3030) == 0x1010);
        setup(0x5340, 0, 64);
        return;
    case 9:
        EP = 0x8000;
        PM[3] = 63;
        return;
    case 10:
        assert(received == 0);
        setup(0x5440, 0x5242, 0);
        return;
    case 11:
        assert((EP & 0x3030) == 0x1010 && !writes);
        setup(0x5240, 0, 0);
        return;
    }
    k -= 12;
    if (k < 1280) {
        unsigned b = k / 2;
        if (!(k % 2)) {
            assert(received == 64 * b);
            setup(0x5340, b, 64);
        } else {
            EP = 0x8000;
            PM[3] = 64;
            for (unsigned i = 0; i < 32; i++)
                PM[RX + i] = src[b * 64 + i * 2] | src[b * 64 + i * 2 + 1] << 8;
        }
        return;
    }
    if (k == 1280) {
        assert(received == SLOT_BYTES && !writes);
        setup(0x5440, 0x5242, 0);
        return;
    }
    if (k == 1281) {
        assert(!writes);
        EP = 128;
        return;
    }
    assert(result == 1 && writes == 20 && !memcmp(internal, src, sizeof src));
    assert(recover(&s) == BOOT && writes == 20);
    puts("PASS: descriptors, 640 blocks, invalid order/length, CRC, failed page, no NOR, mirror reset, "
         "reboot");
    exit(0);
}
int main(int argc, char **argv) {
    assert(argc == 2);
    FILE *f = fopen(argv[1], "rb");
    assert(f && fread(src, 1, sizeof src, f) == sizeof src && fgetc(f) == EOF);
    fclose(f);
    assert(intact(src));
    memcpy(image, src, sizeof src);
    received = sizeof src;
    image[1000] ^= 1;
    assert(repair(&s, true) == 2 && !writes);
    image[1000] ^= 1;
    fail = 4;
    assert(repair(&s, true) == 3 && writes == 4);
    fail = -1;
    writes = 0;
    assert(repair(&s, false) == 4 && writes == 20);
    writes = 0;
    struct ubl_record old = {1, UBL_TXN_NORMAL, UBL_IMAGE_LOADER, EXT_A, SLOT_BYTES, 123};
    assert(ubl_txn_store(&s.io, &old));
    memset(internal, 0, sizeof internal);
    rescue_usb(&s, true);
}
