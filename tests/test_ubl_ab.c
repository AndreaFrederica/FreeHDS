#include "fake_ubl.h"
static uint8_t first[SLOT_BYTES], second[SLOT_BYTES], third[SLOT_BYTES];
static void init(void) {
    cut = 0;
    memset(nor, 255, sizeof nor);
    memcpy(flash, first, SLOT_BYTES);
    struct ubl_record r = {.sequence = 1};
    assert(ubl_txn_store(&s.io, &r));
    count = 0;
}
static void upload(uint32_t expected, const uint8_t *data) {
    uint32_t dest = inactive_slot(&s);
    assert(dest == expected);
    for (unsigned i = 0; i < SLOT_BYTES; i += 256) {
        if (!(i % 4096)) erase(NULL, dest+i, 4096);
        pg(NULL, dest+i, data+i, 256);
    }
    assert(prepare(&s));
}
static int cycle(int point) {
    init();
    cut = point;
    if (!setjmp(reboot)) {
        upload(EXT_B, second);
        assert(recover(&s) == TRIAL && confirm(&s));
        assert(!memcmp(at(EXT_A, SLOT_BYTES), first, SLOT_BYTES));
        upload(EXT_A, third);
        assert(!memcmp(at(EXT_B, SLOT_BYTES), second, SLOT_BYTES));
        assert(recover(&s) == TRIAL);
        assert(recover(&s) == BOOT && !memcmp(flash, second, SLOT_BYTES));
    }
    cut = 0;
    enum action a = recover(&s);
    if (a == TRIAL) a = recover(&s);
    assert(a == BOOT && intact(flash));
    assert(!memcmp(flash, first, SLOT_BYTES) || !memcmp(flash, second, SLOT_BYTES));
    return count;
}
int main(void) {
    image(first, 30); image(second, 31); image(third, 32);
    int total = cycle(0);
    for (tear = 0; tear < 3; tear++)
        for (int i = 1; i <= total; i++) cycle(i);
    cycle(0);
    flash[111] ^= 1;
    assert(recover(&s) == BOOT && !memcmp(flash, second, SLOT_BYTES));
    at(EXT_B, SLOT_BYTES)[111] ^= 1;
    assert(!inactive_slot(&s));
    init();
    upload(EXT_B, second);
    at(EXT_B, SLOT_BYTES)[170] ^= 1;
    assert(recover(&s) == BOOT && !memcmp(flash, first, SLOT_BYTES));
    printf("SPI1 A/B: %d cut cases, restore and bad slot checks passed", 3*total);
}
