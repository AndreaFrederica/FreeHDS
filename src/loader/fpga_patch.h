#pragma once
#include <stdbool.h>
#include <stdint.h>

// Read-only preflight. Slot contents, the running FPGA and the OWON window are independent.
#define OWON864_SPI_BYTES 0x177000U
#define OWON864_SPI_CRC 0xbe5be167U
struct patch_report {
    uint32_t primary, golden, window;
    bool running, complete;
};
const struct patch_report *patch_report(void);
void patch_scan(void);
bool patch_poll(void);
bool patch_freehds(void);
uint32_t stock_layout(uint32_t primary, uint32_t golden, uint32_t window);
uint32_t stock_slot(void);
const char *patch_running(void);
enum patch_action { PATCH_NONE, PATCH_STOCK, PATCH_FREEHDS_COLD };
enum patch_action patch_target(void);
void patch_reload(enum patch_action confirmed);
// Call only for a validated, committed application at the final handoff.
const char *patch_prepare_app(void);
