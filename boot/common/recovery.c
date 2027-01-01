#include "recovery.h"
#include "crc32.h"
#ifdef UBL_BOOT_STATE
#include "boot_state.h"
#endif
#include <string.h>
static uint32_t word(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}
static bool header(const uint8_t *p) {
    uint32_t sp = word(p), pc = word(p + 4);
    return sp == MAILBOX_ADDR && (pc & 1) && pc >= SLOT_A_BASE + 264 && pc < SLOT_A_BASE + SLOT_IMAGE_MAX &&
           word(p + 256) == LOADER_TAG_MAGIC && word(p + 260) > 0;
}
bool intact(const uint8_t *p) { return header(p) && word(p + SLOT_IMAGE_MAX) == crc32(0, p, SLOT_IMAGE_MAX); }
static bool valid(struct storage *s, uint32_t off, uint32_t *crc, uint32_t *ver) {
    uint8_t buf[512];
    uint32_t sum = 0;
    for (unsigned i = 0; i < SLOT_BYTES; i += sizeof buf) {
        if (!s->io.read(s->io.context, off + i, buf, sizeof buf))
            return false;
        if (!i) {
            if (!header(buf))
                return false;
            *ver = word(buf + 260);
        }
        bool last = i + sizeof buf == SLOT_BYTES;
        sum = crc32(sum, buf, sizeof buf - (last ? 4 : 0));
        if (last && sum != word(buf + sizeof buf - 4))
            return false;
    }
    *crc = sum;
    return true;
}
static bool install(struct storage *s, uint32_t off, uint32_t expected) {
    uint8_t page[FLASH_PAGE];
    for (unsigned i = 0; i < SLOT_BYTES; i += FLASH_PAGE) {
        if (!s->io.read(s->io.context, off + i, page, sizeof page))
            return false;
        if (memcmp(s->internal + i, page, sizeof page) && !s->replace(SLOT_A_BASE + i, page))
            return false;
    }
    return intact(s->internal) && word(s->internal + SLOT_IMAGE_MAX) == expected;
}
#ifdef UBL_SPI1_AB
static uint32_t other(uint32_t slot) {
    return slot == EXT_A ? EXT_B : slot == EXT_B ? EXT_A : 0;
}
static bool normal(struct storage *s, uint32_t seq, uint32_t slot, uint32_t sum) {
    struct ubl_record r = {seq + 1, UBL_TXN_NORMAL, UBL_IMAGE_LOADER, slot, SLOT_BYTES, sum, 0, 0, 0};
    return ubl_txn_store(&s->io, &r);
}
static bool active(struct storage *s, struct ubl_record *r) {
    uint32_t sum, version;
    return r->state == UBL_TXN_NORMAL && r->type == UBL_IMAGE_LOADER && other(r->target) &&
           valid(s, r->target, &sum, &version) && sum == r->image_crc && intact(s->internal) &&
           word(s->internal + SLOT_IMAGE_MAX) == sum;
}
// Seed A once. All subsequent uploads go directly to the opposite slot.
uint32_t inactive_slot(struct storage *s) {
    struct ubl_txn_snapshot j;
    if (!ubl_txn_load(&s->io, &j) || !j.valid || !intact(s->internal)) return 0;
    if (j.record.state == UBL_TXN_NORMAL && j.record.type == UBL_IMAGE_NONE) {
        for (unsigned i = 0; i < SLOT_BYTES; i += 256) {
            if (!(i % 4096) && !s->io.erase(s->io.context, EXT_A + i, 4096)) return 0;
            if (!s->io.program(s->io.context, EXT_A + i, s->internal + i, 256)) return 0;
        }
        uint32_t sum, v;
        if (!valid(s, EXT_A, &sum, &v) || sum != word(s->internal + SLOT_IMAGE_MAX) ||
            !normal(s, j.record.sequence, EXT_A, sum) || !ubl_txn_load(&s->io, &j) || !j.valid) return 0;
    }
    return active(s, &j.record) ? other(j.record.target) : 0;
}
bool prepare(struct storage *s) {
    struct ubl_txn_snapshot j;
    uint32_t sum, v;
    if (!ubl_txn_load(&s->io, &j) || !j.valid || !active(s, &j.record)) return false;
    uint32_t slot = other(j.record.target);
    if (!valid(s, slot, &sum, &v) || v <= word(s->internal + 260)) return false;
#ifdef UBL_BOOT_STATE
    if (!boot_interlock()) return false;
#endif
    struct ubl_record r = {j.record.sequence + 1, UBL_TXN_INSTALL, UBL_IMAGE_LOADER, slot, SLOT_BYTES,
                           sum, j.record.target, SLOT_BYTES, j.record.image_crc};
    return ubl_txn_store(&s->io, &r);
}
static bool pair(const struct ubl_record *r) {
    return r->type == UBL_IMAGE_LOADER && r->length == SLOT_BYTES && r->backup_length == SLOT_BYTES &&
           other(r->target) && other(r->target) == r->backup_offset;
}
enum action recover(struct storage *s) {
    struct ubl_txn_snapshot j;
    bool good = intact(s->internal);
    enum action bad = good ? RESCUE : STOP;
    if (!ubl_txn_load(&s->io, &j)) return bad;
    if (!j.valid || j.record.type == UBL_IMAGE_NONE) return good ? BOOT : STOP;
    struct ubl_record r = j.record;
    uint32_t sum, v, previous;
    if (r.state == UBL_TXN_NORMAL) {
        if (!other(r.target)) return bad;
        if (good && word(s->internal + SLOT_IMAGE_MAX) == r.image_crc) return BOOT;
        if (!valid(s, r.target, &sum, &v) || sum != r.image_crc) return bad;
        return install(s, r.target, sum) ? BOOT : STOP;
    }
    if (!pair(&r) || !valid(s, r.backup_offset, &sum, &previous) || sum != r.backup_crc) return bad;
    if (r.state == UBL_TXN_INSTALL && valid(s, r.target, &sum, &v) && sum == r.image_crc && v > previous &&
        install(s, r.target, sum)) {
        r.sequence++;
        r.state = UBL_TXN_TRYING;
        return ubl_txn_store(&s->io, &r) ? TRIAL : STOP;
    }
    if (r.state != UBL_TXN_ROLLBACK) {
        r.sequence++;
        r.state = UBL_TXN_ROLLBACK;
        if (!ubl_txn_store(&s->io, &r)) return STOP;
    }
    return install(s, r.backup_offset, r.backup_crc) && normal(s, r.sequence, r.backup_offset, r.backup_crc) ? BOOT : STOP;
}
bool confirm(struct storage *s) {
    struct ubl_txn_snapshot j;
    uint32_t sum, v;
    return ubl_txn_load(&s->io, &j) && j.valid && j.record.state == UBL_TXN_TRYING && pair(&j.record) &&
           intact(s->internal) && word(s->internal + SLOT_IMAGE_MAX) == j.record.image_crc &&
           valid(s, j.record.target, &sum, &v) && sum == j.record.image_crc && normal(s, j.record.sequence, j.record.target, sum);
}
#else
static bool change(struct storage *s, struct ubl_record r, enum ubl_txn_state state) {
    if (state == UBL_TXN_NORMAL)
        r = (struct ubl_record){.sequence = r.sequence};
    r.state = state;
    r.sequence++;
    return ubl_txn_store(&s->io, &r);
}
static bool matches(const struct ubl_record *r) {
    return r->type == UBL_IMAGE_LOADER && r->target == SLOT_A_BASE && r->length == SLOT_BYTES &&
           r->backup_offset == OLD_IMAGE && r->backup_length == SLOT_BYTES;
}
bool prepare(struct storage *s) {
    struct ubl_txn_snapshot j;
    uint32_t sum, v, old, ov;
    if (!intact(s->internal) || !ubl_txn_load(&s->io, &j) || !j.valid || j.record.state != UBL_TXN_NORMAL ||
        !valid(s, NEW_IMAGE, &sum, &v) || v <= word(s->internal + 260))
        return false;
    for (unsigned i = 0; i < SLOT_BYTES; i += 256) {
        if (!(i % 4096) && !s->io.erase(s->io.context, OLD_IMAGE + i, 4096))
            return false;
        if (!s->io.program(s->io.context, OLD_IMAGE + i, s->internal + i, 256))
            return false;
    }
    if (!valid(s, OLD_IMAGE, &old, &ov) || old != word(s->internal + SLOT_IMAGE_MAX))
        return false;
    struct ubl_record r = {
        j.record.sequence, UBL_TXN_INSTALL, UBL_IMAGE_LOADER, SLOT_A_BASE, SLOT_BYTES, sum, OLD_IMAGE, SLOT_BYTES, old};
    return change(s, r, UBL_TXN_INSTALL);
}
enum action recover(struct storage *s) {
    struct ubl_txn_snapshot j;
    uint32_t old, ov, sum, v;
    bool good = intact(s->internal);
    if (!ubl_txn_load(&s->io, &j))
        return good ? RESCUE : STOP;
    if (!j.valid || j.record.state == UBL_TXN_NORMAL)
        return good ? BOOT : STOP;
    struct ubl_record r = j.record;
    if (!matches(&r) || !valid(s, OLD_IMAGE, &old, &ov) || old != r.backup_crc)
        return good ? RESCUE : STOP;
    if (r.state == UBL_TXN_INSTALL && valid(s, NEW_IMAGE, &sum, &v) && sum == r.image_crc && v > ov &&
        install(s, NEW_IMAGE, sum)) {
        return change(s, r, UBL_TXN_TRYING) ? TRIAL : STOP;
    }
    if (r.state != UBL_TXN_ROLLBACK) {
        if (!change(s, r, UBL_TXN_ROLLBACK))
            return STOP;
        r.sequence++;
    }
    return install(s, OLD_IMAGE, old) && change(s, r, UBL_TXN_NORMAL) ? BOOT : STOP;
}
bool confirm(struct storage *s) {
    struct ubl_txn_snapshot j;
    return ubl_txn_load(&s->io, &j) && j.valid && j.record.state == UBL_TXN_TRYING && matches(&j.record) &&
           intact(s->internal) && word(s->internal + SLOT_IMAGE_MAX) == j.record.image_crc &&
           change(s, j.record, UBL_TXN_NORMAL);
}
#endif
