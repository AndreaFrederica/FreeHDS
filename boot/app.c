#include "crc32.h"
#include "layout.h"
#include "loader_mgr.h"
#include <string.h>
void loader_mgr_register(void) {}
void loader_mgr_mailbox(uint32_t w, uint32_t c) {
    (void)w;
    (void)c;
}
void loader_mgr_poll(uint32_t t, bool q, int mv, bool usb) {
    (void)t;
    (void)q;
    (void)mv;
    (void)usb;
}
bool loader_mgr_ready(void) {
    return crc32(0, (const void *)SLOT_A_BASE, SLOT_IMAGE_MAX) == *(const uint32_t *)(SLOT_A_BASE + SLOT_IMAGE_MAX);
}
void loader_mgr_about(char *s, unsigned n) {
    if (n) {
        strncpy(s, "UBL USB", n - 1);
        s[n - 1] = 0;
    }
}
