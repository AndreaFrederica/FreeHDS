// Inject halfword power cuts, including the last record and page recycling.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
static uint32_t page[512];
#define STATE_PTR ((const volatile struct entry *)page)
#include "../boot/common/boot_state.c"
static int budget, erases;
bool flash_program(uint32_t a, const void *p, size_t n) {
    assert(a >= STATE_PAGE && a + n <= STATE_PAGE + sizeof page && !(n % 2));
    unsigned char *d = (unsigned char *)page + (a - STATE_PAGE);
    for (unsigned i = 0; i < n; i += 2) {
        if (budget-- <= 0) return false;
        assert(d[i] == 255 && d[i+1] == 255);
        memcpy(d+i, (const unsigned char *)p+i, 2);
    }
    return true;
}
bool flash_erase_page(uint32_t a) {
    assert(a == STATE_PAGE);
    erases++;
    for (unsigned i = 0; i < sizeof page; i += 2) {
        if (budget-- <= 0) return false;
        memset((unsigned char *)page+i, 255, 2);
    }
    return true;
}
int main(void) {
    const unsigned a = 0x12345678, b = 0x87654321;
    for (int cut = 0; cut <= 2; cut++) {
        memset(page, 255, sizeof page);
        assert(!boot_normal(a));
        budget = 4; boot_confirmed(a);
        assert(boot_normal(a) && !boot_normal(b));
        budget = cut;
        assert(boot_interlock() == (cut == 2));
        assert(boot_normal(a) == (cut == 0));
    }
    for (int cut = 0; cut <= 4; cut++) {
        memset(page, 255, sizeof page); budget = 6;
        boot_confirmed(a); assert(boot_interlock());
        budget = cut; boot_confirmed(b);
        assert(!boot_normal(a) && boot_normal(b) == (cut == 4));
        budget = 6; boot_confirmed(b); assert(boot_normal(b));
        assert(boot_interlock() && !boot_normal(b));
    }
    memset(page, 255, sizeof page); budget = 10000;
    for (unsigned i = 0; i < COUNT; ++i) {
        boot_confirmed(a+i); assert(boot_normal(a+i));
        assert(boot_interlock() && !boot_normal(a+i));
    }
    assert(!erases);
    uint32_t saved[512]; memcpy(saved, page, sizeof page);
    for (int cut = 0; cut <= 1028; ++cut) {
        memcpy(page, saved, sizeof page); budget = cut;
        boot_confirmed(b);
        assert(boot_normal(b) == (cut == 1028));
        budget = 4096; boot_confirmed(b); assert(boot_normal(b));
        int left = budget; boot_confirmed(b); assert(left == budget);
    }
    puts("PASS: pending, torn append, 128 records, 1029 page recycle cuts, no normal boot writes");
}
