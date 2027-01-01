// Line transport for test_ubl_host.py. Links the production SCPI parser, updater and recovery code.
#include "dataflash_policy.h"
#include "fake_ubl.h"
#include "flash_policy.h"
#include <stdlib.h>
#undef MAILBOX
static uint32_t mail[4];
#define MAILBOX mail
#include "../boot/service.c"
#ifdef UBL_SPI1_AB
// Synthetic platform for transport tests. Real board checks run in the separate ARM lab.
bool stock_platform(uint32_t tail) { return tail == 0x1234abcd; }
const char *stock_reason(void) { return "OWON image or device mismatch"; }
bool stock_ready(void) {
    uint32_t vectors[2];
    memcpy(vectors, update_flash(APP_LINK_BASE), sizeof vectors);
    uint32_t token[4];
    memcpy(token, update_flash(COMMIT_PAGE), sizeof token);
    return token[0] == 0x384e574f && stock_vectors(token[1], vectors[0], vectors[1]) && stock_platform(token[2]) &&
           token[3] == crc32(0, token, 12) && crc32(0, update_flash(APP_LINK_BASE), 460800) == token[1];
}
#endif
static uint32_t now;
uint32_t board_millis(void) { return now; }
const struct df_bus spi1_hw_bus = {0};
void spi1_hw_hold(bool on) { (void)on; }
void handoff_jump(uint32_t base, uint32_t mailbox) {
    (void)base;
    (void)mailbox;
    abort();
}
bool nor_open(struct storage *target) {
    *target = s;
    return true;
}
static _Alignas(4) uint8_t bytes[APP_LINK_END - COMMIT_PAGE];
const uint8_t *update_flash(uint32_t a) {
    assert(a >= COMMIT_PAGE && a < APP_LINK_END);
    return bytes + (a - COMMIT_PAGE);
}
bool flash_erase_page(uint32_t a) {
    assert(flash_policy_loader(boardmap(), a, FLASH_PAGE));
    memset((void *)update_flash(a), 255, FLASH_PAGE);
    return true;
}
bool flash_program(uint32_t a, const void *data, size_t n) {
    assert(flash_policy_loader(boardmap(), a, n));
    write_bytes((uint8_t *)update_flash(a), data, n);
    return true;
}
void update_feed(void) {}
bool update_vectors_ok(uint32_t a, uint32_t end_addr) {
    uint32_t h[2];
    memcpy(h, update_flash(a), 8);
    return h[0] == MAILBOX_ADDR && (h[1] & 1) && h[1] >= a && h[1] < end_addr;
}
static void start_loader(void) {
#ifdef UBL_SPI1_AB
    scpi_init("test", "loader UBL SPI1-AB");
#else
    scpi_init("test", "loader UBL");
#endif
    update_register("test");
    pending = trial = receiving = false;
    service_init(true, true);
}
int main(int argc, char **argv) {
    (void)argc; (void)argv;
    assert(!flash_policy_app(SLOT_A_BASE, 4, 0));
    assert(!flash_policy_loader(boardmap(), APP_LINK_END - 4, 8));
    assert(!flash_policy_loader(boardmap(), SLOT_A_BASE, 4));
    assert(!flash_policy_loader(boardmap(), APP_LINK_END, 1));
#ifndef UBL_SPI1_AB
    for (unsigned a = START; a < 0x697000; a += 4096) {
        assert(!dataflash_policy_write(a, 1));
        assert(!dataflash_policy_erase(a));
    }
    assert(!dataflash_policy_write(START - 1, 2));
#endif
    memset(nor, 255, sizeof nor);
#ifdef UBL_SPI1_AB
#ifdef BIOS_PAIR
    image(flash, LOADER_VERSION);
#else
    image(flash, argc == 2 && !strcmp(argv[1], "upp") ? 39 : 32);
#endif
#else
    image(flash, 28);
#endif
    start_loader();
    char line[SCPI_LINE_MAX + 2];
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strcmp(line, "reboot")) {
            enum action action = recover(&s);
            mail[2] = action == TRIAL ? 0x55424c54 : 0;
            mail[3] = ~mail[2];
            start_loader();
            puts("ok");
        } else if (!strcmp(line, "apphex")) {
            for (unsigned i = APP_LINK_BASE; i < APP_LINK_END; ++i) printf("%02x", *update_flash(i));
            putchar('\n');
        } else if (!strcmp(line, "valid")) {
            const char *reason;
            puts(update_image_ok(&reason) ? "yes" : "no");
        } else {
            char reply[512];
            scpi_out_t out = {.buf = reply, .cap = sizeof reply};
            bool sent = scpi_execute(line, strlen(line), &out);
            if (sent && out.len) {
                reply[out.len] = 0;
                reply[strcspn(reply, "\r\n")] = 0;
                puts(reply);
            } else
                puts("-");
        }
        fflush(stdout);
    }
    return 0;
}
