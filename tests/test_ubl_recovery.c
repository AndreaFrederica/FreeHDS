#include "fake_ubl.h"
static uint8_t old[SLOT_BYTES], next[SLOT_BYTES];
static void init(void) {
    cut = 0;
    memset(nor, 255, sizeof nor);
    memcpy(flash, old, sizeof old);
    struct ubl_record normal = {.sequence = 1};
    assert(ubl_txn_store(&s.io, &normal));
    count = 0;
}
static void stage(void) {
    for (unsigned i = 0; i < SLOT_BYTES; i += 256) {
        if (i % 4096 == 0)
            erase(NULL, NEW_IMAGE + i, 4096);
        pg(NULL, NEW_IMAGE + i, next + i, 256);
    }
    assert(prepare(&s));
}
static int run(int point, bool crash) {
    init();
    cut = point;
    if (!setjmp(reboot)) {
        stage();
        assert(recover(&s) == TRIAL);
        assert(!memcmp(flash, next, sizeof flash));
        if (!crash)
            assert(confirm(&s));
        else
            assert(recover(&s) == BOOT);
    }
    cut = 0;
    enum action a = recover(&s);
    if (a == TRIAL)
        a = recover(&s);
    assert(a == BOOT && intact(flash));
    assert(!memcmp(flash, old, sizeof old) || (!crash && !memcmp(flash, next, sizeof next)));
    return count;
}
int main(void) {
    image(old, 29);
    image(next, 30);
    int cases = 0;
    for (int crash = 0; crash < 2; crash++) {
        int total = run(0, crash);
        for (tear = 0; tear < 3; tear++)
            for (int i = 1; i <= total; i++) {
                run(i, crash);
                cases++;
            }
    }
    init();
    stage();
    at(NEW_IMAGE, 1)[0] ^= 1;
    assert(recover(&s) == BOOT && !memcmp(old, flash, sizeof old));
    init();
    stage();
    at(OLD_IMAGE, 1)[0] ^= 1;
    assert(recover(&s) == RESCUE && !memcmp(old, flash, sizeof old));
    init();
    stage();
    assert(recover(&s) == TRIAL);
    tear = 1;
    for (int i = 0; i < 14; i++) {
        count = 0;
        cut = 5;
        if (!setjmp(reboot))
            recover(&s);
    }
    cut = 0;
    assert(recover(&s) == BOOT && !memcmp(old, flash, sizeof old));
    init();
    flash[256] ^= 1;
    assert(recover(&s) == STOP);
    init();
    image(next, 28);
    memcpy(at(NEW_IMAGE, sizeof next), next, sizeof next);
    assert(!prepare(&s));
    printf("%d cut cases plus repeated rollback and corruption passed", cases);
}
