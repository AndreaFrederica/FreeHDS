#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../boot/common/image.h"
#include "../boot/common/transaction.h"
#include "../src/crc32.h"

#define FLASH_SIZE 8192U
#define SECTOR_SIZE 4096U
struct fake_flash {
    uint8_t bytes[FLASH_SIZE];
    int fail_after;
    unsigned operations;
    size_t tear_bytes;
    bool read_failure;
};
static bool step(struct fake_flash *f) {
    f->operations++;
    if (f->fail_after < 0)
        return false;
    if (!f->fail_after)
        return true;
    f->fail_after--;
    return false;
}
static bool bounded(uint32_t a, size_t n) { return a <= FLASH_SIZE && n <= FLASH_SIZE - a; }
static bool read_mem(void *c, uint32_t a, void *d, size_t n) {
    struct fake_flash *f = c;
    if (f->read_failure || !bounded(a, n))
        return false;
    memcpy(d, f->bytes + a, n);
    return true;
}
static bool erase_mem(void *c, uint32_t a, uint32_t n) {
    struct fake_flash *f = c;
    if (!bounded(a, n) || a % SECTOR_SIZE || n != SECTOR_SIZE)
        return false;
    bool fail = step(f);
    size_t k = fail ? f->tear_bytes : n;
    if (k > n)
        k = n;
    memset(f->bytes + a, 0xFF, k);
    return !fail;
}
static bool program_mem(void *c, uint32_t a, const void *src, size_t n) {
    struct fake_flash *f = c;
    if (!bounded(a, n))
        return false;
    bool fail = step(f);
    size_t k = fail ? f->tear_bytes : n;
    if (k > n)
        k = n;
    const uint8_t *p = src;
    for (size_t i = 0; i < k; i++) {
        if ((f->bytes[a + i] & p[i]) != p[i])
            return false;
        f->bytes[a + i] &= p[i];
    }
    return !fail;
}
static struct ubl_txn_io make_io(struct fake_flash *f) {
    return (struct ubl_txn_io){f, {0, SECTOR_SIZE}, SECTOR_SIZE, read_mem, erase_mem, program_mem};
}
static struct ubl_record make_record(uint32_t q, enum ubl_txn_state s) {
    return (struct ubl_record){q,           s,           UBL_IMAGE_LOADER, 0x08002000U, 40000U,
                               0x12345678U, 0x00681000U, 40000U,           0x87654321U};
}
int main(void) {
    struct fake_flash f;
    memset(&f, 0xFF, sizeof f);
    f.fail_after = -1;
    f.read_failure = false;
    struct ubl_txn_io io = make_io(&f);
    struct ubl_txn_snapshot snap;
    struct ubl_record a = make_record(0, UBL_TXN_INSTALL);
    assert(ubl_txn_store(&io, &a));
    assert(ubl_txn_load(&io, &snap) && snap.valid && snap.record.sequence == 1 && snap.record.state == UBL_TXN_INSTALL);
    struct ubl_record b = make_record(2, UBL_TXN_TRYING);
    assert(ubl_txn_store(&io, &b));
    assert(ubl_txn_load(&io, &snap) && snap.record.sequence == 2);
    for (int cut = 0; cut < 3; cut++)
        for (size_t tear = 0; tear <= SECTOR_SIZE; tear++) {
            struct fake_flash t = f;
            t.fail_after = cut;
            t.operations = 0;
            t.tear_bytes = tear;
            struct ubl_txn_io ti = make_io(&t);
            struct ubl_record n = {.sequence = 3, .state = UBL_TXN_NORMAL, .type = UBL_IMAGE_NONE};
            (void)ubl_txn_store(&ti, &n);
            t.fail_after = -1;
            assert(ubl_txn_load(&ti, &snap) && snap.valid);
            assert(snap.record.sequence == 2 || (snap.record.sequence == 3 && snap.record.state == UBL_TXN_NORMAL));
        }
    assert(ubl_txn_load(&io, &snap) && snap.valid);
    unsigned latest = snap.sector * SECTOR_SIZE + 8;
    f.bytes[latest] ^= 1;
    assert(ubl_txn_load(&io, &snap) && snap.valid && snap.record.sequence == 1);
    f.bytes[snap.sector * SECTOR_SIZE + 8] ^= 1;
    assert(ubl_txn_load(&io, &snap) && !snap.valid);
    f.bytes[latest] ^= 1;
    assert(ubl_txn_load(&io, &snap) && snap.valid && snap.record.sequence == 2);
    struct ubl_record bad = make_record(2, UBL_TXN_INSTALL);
    bad.type = UBL_IMAGE_NONE;
    assert(!ubl_record_valid(&bad));
    bad = make_record(2, UBL_TXN_NORMAL);
    assert(!ubl_record_valid(&bad));
    bad = make_record(2, UBL_TXN_ROLLBACK);
    bad.state = (enum ubl_txn_state) - 1;
    assert(!ubl_record_valid(&bad));
    bad = make_record(3, UBL_TXN_INSTALL);
    assert(!ubl_txn_store(&io, &bad)); /* TRYING cannot be replaced by INSTALL */
    struct ubl_txn_io bad_io = io;
    bad_io.sector[1] = 0;
    struct ubl_record n = make_record(3, UBL_TXN_TRYING);
    assert(!ubl_txn_store(&bad_io, &n));
    struct fake_flash absent = f;
    absent.read_failure = true;
    struct ubl_txn_io absent_io = make_io(&absent);
    assert(!ubl_txn_load(&absent_io, &snap));
    assert(!ubl_txn_store(&absent_io, &n));
    struct fake_flash wrap;
    memset(&wrap, 0xFF, sizeof wrap);
    wrap.fail_after = -1;
    wrap.read_failure = false;
    struct ubl_txn_io wi = make_io(&wrap);
    struct ubl_record w = {.sequence = 0xFFFFFFFEU, .state = UBL_TXN_NORMAL, .type = UBL_IMAGE_NONE};
    assert(ubl_txn_store(&wi, &w));
    w = make_record(0xFFFFFFFFU, UBL_TXN_INSTALL);
    assert(ubl_txn_store(&wi, &w));
    w = make_record(0U, UBL_TXN_TRYING);
    assert(ubl_txn_store(&wi, &w));
    assert(ubl_txn_load(&wi, &snap) && snap.valid && snap.record.sequence == 0U);
    struct fake_flash conflict;
    memset(&conflict, 0xFF, sizeof conflict);
    conflict.fail_after = -1;
    conflict.read_failure = false;
    struct ubl_txn_io ci = make_io(&conflict);
    struct ubl_record cr = make_record(42U, UBL_TXN_INSTALL);
    assert(ubl_txn_store(&ci, &cr));
    memcpy(conflict.bytes + SECTOR_SIZE, conflict.bytes, UBL_TXN_RECORD_SIZE);
    uint32_t trying = UBL_TXN_TRYING;
    memcpy(conflict.bytes + SECTOR_SIZE + 12, &trying, 4);
    uint32_t csum = crc32(0, conflict.bytes + SECTOR_SIZE, 44);
    memcpy(conflict.bytes + SECTOR_SIZE + 44, &csum, 4);
    assert(!ubl_txn_load(&ci, &snap));
    uint8_t image[16] = {0};
    const uint32_t sp = 0x20002000U, reset = 0x08000109U;
    memcpy(image, &sp, 4);
    memcpy(image + 4, &reset, 4);
    uint32_t crc = crc32(0, image, sizeof image);
    assert(ubl_image_check(image, sizeof image, 0x08000100U, 0x08001000U, 0x20000000U, 0x20004000U, crc) ==
           UBL_IMAGE_OK);
    uint8_t saved[8];
    memcpy(saved, image, 8);
    memset(image, 0, 8);
    uint32_t badsp = 0x20004008U;
    memcpy(image, &badsp, 4);
    memcpy(image + 4, &reset, 4);
    crc = crc32(0, image, sizeof image);
    assert(ubl_image_check(image, sizeof image, 0x08000100U, 0x08001000U, 0x20000000U, 0x20004000U, crc) ==
           UBL_IMAGE_BAD_MSP);
    uint32_t unaligned = 0x20002004U;
    memcpy(image, &unaligned, 4);
    memcpy(image + 4, &reset, 4);
    crc = crc32(0, image, sizeof image);
    assert(ubl_image_check(image, sizeof image, 0x08000100U, 0x08001000U, 0x20000000U, 0x20004000U, crc) ==
           UBL_IMAGE_BAD_MSP);
    memcpy(image, &sp, 4);
    uint32_t arm_reset = 0x08000108U;
    memcpy(image + 4, &arm_reset, 4);
    crc = crc32(0, image, sizeof image);
    assert(ubl_image_check(image, sizeof image, 0x08000100U, 0x08001000U, 0x20000000U, 0x20004000U, crc) ==
           UBL_IMAGE_BAD_RESET);
    uint32_t out_reset = 0x08001001U;
    memcpy(image + 4, &out_reset, 4);
    crc = crc32(0, image, sizeof image);
    assert(ubl_image_check(image, sizeof image, 0x08000100U, 0x08001000U, 0x20000000U, 0x20004000U, crc) ==
           UBL_IMAGE_BAD_RESET);
    memcpy(image + 4, &reset, 4);
    crc = crc32(0, image, sizeof image);
    assert(ubl_image_check(image, sizeof image, 0x08000100U, 0x08001000U, 0x20000000U, 0x20004000U, crc ^ 1U) ==
           UBL_IMAGE_BAD_CRC);
    assert(ubl_image_check(image, sizeof image, 0x08000FF8U, 0x08001000U, 0x20000000U, 0x20004000U, crc) ==
           UBL_IMAGE_BAD_RANGE);
    assert(ubl_image_check(image, 7, 0x08000100U, 0x08001000U, 0x20000000U, 0x20004000U, crc) ==
           UBL_IMAGE_BAD_ARGUMENT);
    memcpy(image, saved, sizeof saved);
    puts("ubl transaction tests passed");
    return 0;
}
