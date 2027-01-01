// An internal fast-boot record is valid only for the exact confirmed Loader.
// The external A/B journal survives page recycling and owns all pending states.
#include "boot_state.h"
#include "flash.h"
#include "layout.h"
struct entry { uint32_t crc, inverse, pending, reserved; };
#define COUNT (FLASH_PAGE / sizeof(struct entry))
#ifndef STATE_PTR
#define STATE_PTR ((const volatile struct entry *)STATE_PAGE)
#endif
_Static_assert(STATE_PAGE + FLASH_PAGE == SLOT_A_BASE, "state page bounds");

// Scan backwards so a torn append cannot expose an older valid record.
static unsigned used(void) {
    unsigned n = COUNT;
    while (n) {
        const volatile struct entry *r = STATE_PTR + n - 1;
        if ((r->crc & r->inverse & r->pending & r->reserved) != UINT32_MAX) break;
        n--;
    }
    return n;
}

bool boot_normal(uint32_t crc) {
    unsigned n = used();
    if (!n) return false;
    const volatile struct entry *r = STATE_PTR + n - 1;
    return r->crc == crc && r->inverse == ~crc && (r->pending & r->reserved) == UINT32_MAX;
}

// Must be durable BEFORE publishing INSTALL on SPI1. A partially programmed
// pending field also blocks the fast path. Never erase here.
bool boot_interlock(void) {
    unsigned n = used();
    if (!n) return true;
    const volatile struct entry *r = STATE_PTR + n - 1;
    if (r->pending != UINT32_MAX) return true;
    uint32_t zero = 0;
    return flash_program(STATE_PAGE + (n - 1) * sizeof(*r) + 8, &zero, sizeof zero);
}

// Called only after the external journal has reached NORMAL. An interrupted
// erase/append can always be retried from the journal on the next boot.
void boot_confirmed(uint32_t crc) {
    if (boot_normal(crc)) return;
    unsigned n = used();
    if (n == COUNT) {
        if (!flash_erase_page(STATE_PAGE)) return;
        n = 0;
    }
    uint32_t pair[] = {crc, ~crc};
    (void)flash_program(STATE_PAGE + n * sizeof(struct entry), pair, sizeof pair);
}
