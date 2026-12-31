// The two snapshot banks used by the generator tests.
#include <string.h>
#include "dataflash.h"
#include "res.h"
#include <assert.h>
static uint8_t flash[DF_ARB_END - DF_ARB_BASE];
static struct df_info info = {.state = DF_READY};
const struct df_info *df_info(void) { return &info; }
bool res_flash_may_write(void) { return true; }
static uint8_t *at(uint32_t addr, size_t n) {
    assert(addr >= DF_ARB_BASE && addr + n <= DF_ARB_END);
    return flash + (addr - DF_ARB_BASE);
}
bool df_erase(uint32_t addr) {
    memset(at(addr, DF_SECTOR), 255, DF_SECTOR);
    return true;
}
bool df_program(uint32_t addr, const void *p, size_t n) {
    memcpy(at(addr, n), p, n);
    return true;
}
void df_read(uint32_t addr, void *p, size_t n) { memcpy(p, at(addr, n), n); }
