#include "board.h"
#ifdef UBL_BOOT_STATE
#include "boot_state.h"
#endif
#include "flash.h"
#include "gd32f303.h"
#include "recovery.h"
extern uint32_t _sbss, _ebss;
void boot_reset(void);
static void halt(void) {
    for (;;)
        __WFI();
}
__attribute__((section(".vectors"), used)) static const void *const vec[] = {(void *)MAILBOX_ADDR, boot_reset, halt,
                                                                             halt};
static bool replace(uint32_t a, const void *p) {
    board_watchdog_feed();
    return flash_erase_page(a) && flash_program(a, p, FLASH_PAGE);
}
static bool ready(volatile uint32_t *p, uint32_t mask, uint32_t val) {
    for (unsigned i = 0; i < 2000000; i++)
        if ((*p & mask) == val)
            return true;
    return false;
}
static bool clocks(void) {
    if ((RCU_CFG0 & 12) == 8)
        return true;
    RCU_CTL |= 1 << 16;
    if (!ready(&RCU_CTL, 1 << 17, 1 << 17))
        return false;
#if defined(FREEHDS_AT32F403A)
    // 12 MHz HEXT / 2 x 20 (VG) or x 40 (VC, both APB buses at 120 MHz). The high PLL multiplier bits differ from GD32.
    CRM_MISC3 &= ~(3U << 12);
    RCU_CFG0 = UBL_PROFILE == 4 ? 0xc01f6400U : 0xa00f0400U;
#else
    RCU_APB1EN |= 1 << 28;
    REG32(0x40007000) |= 0xc000;
    RCU_CFG0 = 0x080f0400;
#endif
    RCU_CTL |= 1 << 24;
    if (!ready(&RCU_CTL, 1 << 25, 1 << 25))
        return false;
#ifndef FREEHDS_AT32F403A
    for (unsigned n = 16; n <= 17; n++) {
        REG32(0x40007000) |= 1U << n;
        if (!ready(&REG32(0x40007004), 1U << n, 1U << n))
            return false;
    }
#endif
#if defined(FREEHDS_AT32F403A)
    // AT32F403A RM 4.1.5, PLL above 108 MHz.
    CRM_MISC3 |= 3U << 4;
#endif
    RCU_CFG0 |= 2;
#if defined(FREEHDS_AT32F403A)
    __asm volatile(".rept 20\n nop\n .endr" ::: "memory");
#endif
    bool ok = ready(&RCU_CFG0, 12, 8);
#if defined(FREEHDS_AT32F403A)
    CRM_MISC3 &= ~(3U << 4);
#endif
    return ok;
}
void boot_reset(void) {
    __disable_irq();
    SysTick->CTRL = 0;
    board_power_hold();
#if UBL_PROFILE == 4
    RCU_APB1EN |= 1U << 28;
    REG32(0x40007000) |= 256;
    REG32(0x40021020) &= ~1U; // release PC14 for System
    REG32(0x40007000) &= ~256U;
#endif
    SCB->VTOR = 0x08000000;
    SCB->CPACR |= 15U << 20;
    __DSB();
    __ISB();
    for (uint32_t *p = &_sbss; p < &_ebss; p++)
        *p = 0;
    uint32_t id = REG32(0xe0042000U);
#if defined(FREEHDS_AT32F403A)
    if (id != (UBL_PROFILE == 4 ? 0x70050240U : 0x70050344U))
        halt();
#else
    if ((id & 4095) != (UBL_PROFILE == 1 ? 0x414 : 0x430))
        halt();
#endif
    if (*(volatile uint16_t *)0x1ffff7e0 != (UBL_PROFILE == 4 ? 256 : UBL_PROFILE == 1 ? 512 : 1024))
        halt();
    RCU_RSTSCK |= 1;
    if (!ready(&RCU_RSTSCK, 2, 2))
        halt();
    FWDGT_CTL = 0x5555;
    REG32(0x40003004) = 6;
    REG32(0x40003008) = 3000;
    if (!ready(&REG32(0x4000300c), 3, 0))
        halt();
    board_watchdog_feed();
    FWDGT_CTL = 0xcccc;
    if (!clocks())
        for (;;)
            board_watchdog_feed();
    struct storage s = {.internal = (const uint8_t *)SLOT_A_BASE, .replace = replace};
#ifdef STAGE_USB_RESCUE
    extern bool rescue_keys(void);
    extern void rescue_usb(struct storage *, bool) __attribute__((noreturn));
    if (rescue_keys()) rescue_usb(&s, nor_open(&s));
#endif
#ifdef UBL_BOOT_STATE
    enum action a = BOOT;
    bool nor = false;
    if (REG32(SLOT_A_BASE + 260) < 47 || !boot_normal(REG32(SLOT_A_BASE + SLOT_IMAGE_MAX)) || !intact(s.internal)) {
        nor = nor_open(&s);
        a = nor ? recover(&s) : (intact(s.internal) ? RESCUE : STOP);
        if (a == BOOT && REG32(SLOT_A_BASE + 260) >= 47)
            boot_confirmed(REG32(SLOT_A_BASE + SLOT_IMAGE_MAX));
    }
#else
    bool nor = nor_open(&s);
    enum action a = nor ? recover(&s) : (intact(s.internal) ? RESCUE : STOP);
#endif
#ifdef STAGE_USB_RESCUE
    if (a == STOP) rescue_usb(&s, nor);
#endif
    if (a == STOP) {
        board_run_led_init(true);
        for (;;)
            board_watchdog_feed();
    }
    if (a == RESCUE) {
        MAILBOX[0] = MAILBOX_LOADER;
        MAILBOX[1] = ~MAILBOX_LOADER;
    }
    MAILBOX[2] = a == TRIAL ? 0x55424c54 : 0;
    MAILBOX[3] = ~MAILBOX[2];
    __asm volatile("msr msp,%0\n bx %1" ::"r"(REG32(SLOT_A_BASE)), "r"(REG32(SLOT_A_BASE + 4)) : "memory");
    __builtin_unreachable();
}
