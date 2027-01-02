#include "board.h"
#ifdef UBL_BOOT_STATE
#include "boot_state.h"
#endif
#include "hw.h"
#include "recovery.h"
// Link the single-interface WinUSB descriptors from rescue_desc.
#define FLASH_FOR_LOADER
#include "usb_desc.h"
#undef FLASH_FOR_LOADER
_Static_assert(sizeof usbd_msos_desc == 162, "WinUSB descriptor size");
#include <string.h>
#define USB(off) REG32(USBD_BASE + (off))
#define EP USB(0)
#define PM ((volatile uint32_t *)USBD_RAM_BASE)
#define RX 32
#define TX 64
static uint8_t image[SLOT_BYTES] __attribute__((aligned(4)));
static unsigned received;
static uint8_t result;
static const uint8_t device[] = {18, 1, 1, 2, 0, 0, 0, 64, 9, 0x12, 3, 0, 0, 1, 0, 0, 0, 1};
static const uint8_t config[] = {9, 2, 18, 0, 1, 1, 0, 0x80, 50, 9, 4, 0, 0, 0, 255, 0, 0, 0};
// Clear stale mirror selection only after internal readback.
static int repair(struct storage *s, bool nor) {
    if (received != sizeof image || !intact(image))
        return 2;
#ifdef UBL_BOOT_STATE
    if (!boot_interlock()) return 3;
#endif
    for (unsigned i = 0; i < sizeof image; i += FLASH_PAGE)
        if (!s->replace(SLOT_A_BASE + i, image + i))
            return 3;
    if (memcmp(s->internal, image, sizeof image))
        return 3;
    struct ubl_txn_snapshot j;
    if (!nor || !ubl_txn_load(&s->io, &j))
        return 4;
    if (j.valid && j.record.state == UBL_TXN_INSTALL) {
        j.record.sequence++;
        j.record.state = UBL_TXN_ROLLBACK;
        if (!ubl_txn_store(&s->io, &j.record))
            return 4;
    }
    struct ubl_record clear = {.sequence = j.valid ? j.record.sequence + 1 : 1};
    return ubl_txn_store(&s->io, &clear) ? 1 : 4;
}
// SAVE + SYSTEM are direct-to-ground keys.
bool rescue_keys(void) {
    RCU_APB2EN |= RCU_APB2_PC;
    gpio_config(GPIOC, GPIO_PIN_13 | GPIO_PIN_14, GPIO_IN_PULLUP);
    for (volatile unsigned i = 0; i < 20000; i++) {
    }
    return !gpio_read(GPIOC, GPIO_PIN_13 | GPIO_PIN_14);
}
static void arm(unsigned states) {
    PM[3] = 0x8400;
    EP = 0x8280 | ((EP ^ states) & 0x3030);
}
__attribute__((noreturn)) void rescue_usb(struct storage *s, bool nor) {
    board_run_led_init(true);
    RCU_APB2EN |= RCU_APB2_PB;
    gpio_set(GPIOB, GPIO_PIN_1);
    gpio_config(GPIOB, GPIO_PIN_1, GPIO_OUT_PP | GPIO_2MHZ);
    RCU_APB1EN &= ~RCU_APB1_USBD;
#if UBL_PROFILE == 4
    REG32(0x40021030) |= 1U << 25;
    CRM_MISC3 |= 1U << 8;
    RCU_APB2EN |= 1U << 22;
    REG32(0x40015804) |= 3U;
#else
    RCU_CFG0 = (RCU_CFG0 & ~RCU_CFG0_USBDPSC) | RCU_USBDPSC_DIV2_5;
#endif
    RCU_APB1EN |= RCU_APB1_USBD;
    RCU_APB1RST |= RCU_APB1_USBD;
    RCU_APB1RST &= ~RCU_APB1_USBD;
    USB(0x40) = 1;
    for (volatile unsigned i = 0; i < 600000; i++) {
    }
    USB(0x40) = 0;
    USB(0x44) = 0;
    gpio_clear(GPIOB, GPIO_PIN_1);
    unsigned pending = 0, left = 0;
    const uint8_t *data = 0;
    uint8_t configured = 0, zero[2] = {0}, info[8] = {'U', 'B', 'L', 'R', 1};
    enum { IDLE, WRITE, COMMIT } op = IDLE;
    bool released = false;
    for (;;) {
        board_watchdog_feed();
        if (!board_power_key()) released = true;
        else if (released) board_power_off();
        if (USB(0x44) & 0x400) {
            USB(0x44) = 0;
            USB(0x50) = 0;
            PM[0] = TX * 2;
            PM[2] = RX * 2;
            USB(0x4c) = 128;
            received = pending = left = configured = 0;
            op = IDLE;
            EP = 0x200;
            arm(0x3020);
            continue;
        }
        unsigned e = EP;
        if ((e & 0x8000) && !(e & 128)) {
            unsigned n = PM[3] & 1023;
            EP = 0x280;
            if (e & 0x800) {
                pending = left = 0;
                op = IDLE;
                if (n != 8)
                    goto stall;
                unsigned req = PM[RX] & 65535, v = PM[RX + 1] & 65535, idx = PM[RX + 2] & 65535,
                         len = PM[RX + 3] & 65535;
                data = zero;
                if (req == 0x0680) {
                    if (v == 256) {
                        data = device;
                        left = sizeof device;
                    } else if (v == 512) {
                        data = config;
                        left = sizeof config;
                    } else if (v == 0xf00) {
                        data = usbd_bos_desc;
                        left = 33;
                    } else
                        goto stall;
                } else if (req == 0x4dc0 && idx == 7) {
                    data = usbd_msos_desc;
                    left = sizeof usbd_msos_desc;
                } else if (req == 0x500 && !len && v < 128)
                    pending = v | 128;
                else if (req == 0x900 && !len && v <= 1) {
                    configured = v;
                    received = 0;
                } else if (req == 0x880) {
                    data = &configured;
                    left = 1;
                } else if (req >= 128 && req <= 130)
                    left = 2;
                else if (req == 0xa81)
                    left = 1;
                else if (req == 0xb01 && !v && !idx && !len) {
                } else if (!configured || idx)
                    goto stall;
                else if (req == 0x51c0) {
                    info[5] = result;
                    info[6] = received / 64;
                    info[7] = received / 16384;
                    data = info;
                    left = 8;
                } else if (req == 0x5240 && !len && !v) {
                    received = result = 0;
                } else if (req == 0x5340 && len == 64 && v == received / 64 && received < sizeof image) {
                    op = WRITE;
                    arm(0x3020);
                    continue;
                } else if (req == 0x5440 && !len && v == 0x5242 && received == sizeof image)
                    op = COMMIT;
                else
                    goto stall;
                if (left > len)
                    left = len;
            } else if (op == WRITE && n == 64) {
                for (unsigned i = 0; i < 32; i++) {
                    unsigned w = PM[RX + i];
                    image[received++] = w;
                    image[received++] = w >> 8;
                }
                op = IDLE;
            } else if (!n && op == IDLE) {
                left = 0;
                arm(0x3020);
                continue;
            } else
                goto stall;
        } else if (e & 128) {
            EP = 0x8200;
            if (pending) {
                USB(0x4c) = pending;
                pending = 0;
            }
            if (op == COMMIT) {
                op = IDLE;
                result = repair(s, nor);
                received = 0;
                board_run_led(result != 1);
            }
            if (e & 0x8000)
                continue; // keep the RX byte count until the next poll
            if (!left) {
                arm(0x3020);
                continue;
            }
        } else
            continue;
        unsigned count = left > 64 ? 64 : left;
        for (unsigned i = 0; i < count; i += 2)
            PM[TX + i / 2] = data[i] | (i + 1 < count ? data[i + 1] << 8 : 0);
        if (count) {
            data += count;
        }
        left -= count;
        PM[1] = count;
        arm(0x3030);
        continue;
    stall:
        op = IDLE;
        left = 0;
        arm(0x1010);
    }
}
