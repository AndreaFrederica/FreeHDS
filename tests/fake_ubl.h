#include "crc32.h"
#include "recovery.h"
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#define START JOURNAL_A
#ifdef BIOS_PAIR
#include "loader/drop.h"
static uint8_t nor[DISK_END - START], flash[SLOT_BYTES];
#else
static uint8_t nor[98304], flash[SLOT_BYTES];
#endif
static jmp_buf reboot;
static int count, cut, tear;
static void write_bytes(uint8_t *d, const uint8_t *p, size_t n) {
    bool stop = ++count == cut;
    if (stop)
        n = tear == 0 ? 0 : tear == 1 ? n / 2 : n;
    if (p) {
        for (size_t i = 0; i < n; i++) {
            assert((d[i] & p[i]) == p[i]);
            d[i] = p[i];
        }
    } else
        memset(d, 255, n);
    if (stop)
        longjmp(reboot, 1);
}
static uint8_t *at(uint32_t a, size_t n) {
#ifdef BIOS_PAIR
    assert(a >= START && a < DISK_END && n <= DISK_END - a);
#else
    assert(a >= START && a < UBL_WRITE_END && n <= UBL_WRITE_END - a);
#endif
    return nor + (a - START);
}
static bool rd(void *c, uint32_t a, void *p, size_t n) {
    (void)c;
    assert(a >= START && a < START + sizeof nor && n <= START + sizeof nor - a);
    memcpy(p, nor + (a - START), n);
    return true;
}
static bool erase(void *c, uint32_t a, uint32_t n) {
    (void)c;
    assert(n == 4096 && a % 4096 == 0);
    write_bytes(at(a, n), NULL, n);
    return true;
}
static bool pg(void *c, uint32_t a, const void *p, size_t n) {
    (void)c;
    assert(n <= 256 - a % 256);
    write_bytes(at(a, n), p, n);
    return true;
}
static bool replace(uint32_t a, const void *p) {
    assert(a >= SLOT_A_BASE && a < COMMIT_PAGE && a % 2048 == 0);
    uint8_t *dst = flash + (a - SLOT_A_BASE);
    write_bytes(dst, NULL, 2048);
    write_bytes(dst, p, 2048);
    return true;
}
static struct storage s = {{NULL, {START, START + 4096}, 4096, rd, erase, pg}, flash, replace};
static void image(uint8_t *p, uint32_t v) {
    memset(p, v, SLOT_BYTES);
    uint32_t head[] = {MAILBOX_ADDR, SLOT_A_BASE + 301}, tag[] = {LOADER_TAG_MAGIC, v};
    memcpy(p, head, 8);
    memcpy(p + 256, tag, 8);
    uint32_t c = crc32(0, p, SLOT_IMAGE_MAX);
    memcpy(p + SLOT_IMAGE_MAX, &c, 4);
}
