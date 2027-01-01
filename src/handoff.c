#include "handoff.h"

#include "board.h"
#include "gd32f303.h"
#include "hw.h"
#include "layout.h"
#include "usb.h"

bool handoff_vectors_ok(uint32_t base, uint32_t limit) {
    uint32_t sp = REG32(base), reset = REG32(base + 4U);
    return sp > 0x20000000U && sp <= (uint32_t)(uintptr_t)MAILBOX && sp % 8U == 0 && (reset & 1U) &&
           reset - 1U >= base && reset - 1U < limit;
}

void handoff_jump(uint32_t base, uint32_t mailbox) {
    __disable_irq();
    SysTick->CTRL = 0;
#if defined(UBL_PROFILE) && defined(FLASH_FOR_LOADER)
    // The recovery UART ring lives in RAM that the next image immediately reuses.
    if (RCU_AHBEN & RCU_AHBEN_DMA0) DMA_CHCTL(DMA0, 4) = 0;
#endif
    bool was_attached = usb_detach();
    for (int i = 0; i < 8; i++) {
        NVIC->ICER[i] = 0xFFFFFFFFU;
        NVIC->ICPR[i] = 0xFFFFFFFFU;
    }
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk;
    MAILBOX[0] = mailbox;
    MAILBOX[1] = ~mailbox;
    // 100 ms detached, so the host notices: timed by the cycle counter; a pass takes over a cycle, so the cap of
    // n passes ends it (about 1 s) should the counter not run
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    uint32_t t0 = DWT->CYCCNT, n = was_attached ? rcu_ck_ahb() / 10U : 0U;
    for (uint32_t pass = 0; pass < n && DWT->CYCCNT - t0 < n; pass++) board_watchdog_feed();
    board_watchdog_feed();
    uint32_t sp = REG32(base), entry = REG32(base + 4U);
#if defined(UBL_PROFILE) && UBL_PROFILE == 1 && defined(FLASH_FOR_LOADER)
    if (base == APP_LINK_BASE && entry == 0x0800C945 && (sp == 0x2000FFD8 || sp == 0x2000FDE8) && !mailbox) {
        SCB->VTOR = base;
        __DSB();
        __ISB();
        __asm volatile("msr msp, %0\n\tcpsie i\n\tbx %1" : : "r"(sp), "r"(entry) : "memory");
        __builtin_unreachable();
    }
#endif
    __asm volatile("msr msp, %0\n\tbx %1" : : "r"(sp), "r"(entry) : "memory");  // nothing may touch the stack between
    __builtin_unreachable();
}
