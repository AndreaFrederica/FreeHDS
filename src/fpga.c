#include "fpga.h"

#include "board.h"
#include "hw.h"

// Same pins and timing as stock (bringup-notes section 4): SRAM, 16 bit, async mode A,
// address setup 5, hold 2, data setup 10, turnaround 2 HCLK.
void fpga_bus_init(void) {
    RCU_APB2EN |= RCU_APB2_PD;
    RCU_APB2EN |= RCU_APB2_PE;
    RCU_AHBEN |= RCU_AHBEN_EXMC;
    // PD: D0-D3, D13-D15, A16-A18, NOE, NWE, NE0; PE: A19-A23, D4-D12
    gpio_config(GPIOD, 0xFFB3U, GPIO_AF_PP | GPIO_50MHZ);
    gpio_config(GPIOE, 0xFFFCU, GPIO_AF_PP | GPIO_50MHZ);
    EXMC_SNCTL0 = 0x00001091U;
    #if UBL_PROFILE == 4
    EXMC_SNTCFG0 = 0x00031329U;
#else
    EXMC_SNTCFG0 = 0x00010914U;
#endif
    EXMC_SNWTCFG0 = 0x0FFFFFFFU;
}

bool fpga_wait_ready(uint32_t timeout_ms) {
    uint32_t start = board_millis();
#ifdef UBL_BOOT_STATE
    uint32_t low = start;
    for (;;) {
        uint32_t now = board_millis();
        if (fpga_read(FPGA_READY) != 1U) low = now;
        if (now - low >= 5) break;
#else
    while (fpga_read(FPGA_READY) != 1U) {
#endif
        board_watchdog_feed();
        if (board_millis() - start > timeout_ms) {
            return false;
        }
    }
    return true;
}
