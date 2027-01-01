#include "transaction.h"

#include <string.h>

#ifdef UBL_SPI1_AB
#define UBL_TXN_MAGIC 0x324C4255U /* UBL2 */
#else
#define UBL_TXN_MAGIC 0x314C4255U /* UBL1 */
#endif
#define UBL_TXN_VERSION 1U
#define UBL_TXN_BODY_SIZE 48U

extern uint32_t crc32(uint32_t previous, const void *data, size_t length);

static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

bool ubl_record_valid(const struct ubl_record *r) {
    if (!r || r->state > UBL_TXN_ROLLBACK || r->type > UBL_IMAGE_FPGA)
        return false;
#ifdef UBL_SPI1_AB
    if (r->state == UBL_TXN_NORMAL && r->type == UBL_IMAGE_LOADER)
        return r->length == 40960 && !r->backup_offset && !r->backup_length && !r->backup_crc;
#endif
    if (r->state == UBL_TXN_NORMAL)
        return r->type == UBL_IMAGE_NONE && r->target == 0U && r->length == 0U && r->image_crc == 0U &&
               r->backup_offset == 0U && r->backup_length == 0U && r->backup_crc == 0U;
    if (r->type == UBL_IMAGE_NONE || r->length == 0U)
        return false;
    if (r->type == UBL_IMAGE_LOADER && r->backup_length == 0U)
        return false;
    if (r->type != UBL_IMAGE_LOADER && r->backup_length != 0U)
        return false;
    return true;
}

static void encode(const struct ubl_record *r, uint8_t raw[UBL_TXN_RECORD_SIZE]) {
    memset(raw, 0xFF, UBL_TXN_RECORD_SIZE);
    put32(raw + 0, UBL_TXN_MAGIC);
    put32(raw + 4, UBL_TXN_VERSION);
    put32(raw + 8, r->sequence);
    put32(raw + 12, (uint32_t)r->state);
    put32(raw + 16, (uint32_t)r->type);
    put32(raw + 20, r->target);
    put32(raw + 24, r->length);
    put32(raw + 28, r->image_crc);
    put32(raw + 32, r->backup_offset);
    put32(raw + 36, r->backup_length);
    put32(raw + 40, r->backup_crc);
    put32(raw + 44, crc32(0, raw, 44));
}

static bool decode(const uint8_t raw[UBL_TXN_RECORD_SIZE], struct ubl_record *r) {
    if (get32(raw) != UBL_TXN_MAGIC || get32(raw + 4) != UBL_TXN_VERSION || get32(raw + 48) != UBL_TXN_COMMIT)
        return false;
    if (get32(raw + 44) != crc32(0, raw, 44))
        return false;
    if (get32(raw + 12) > UBL_TXN_ROLLBACK || get32(raw + 16) > UBL_IMAGE_FPGA)
        return false;
    r->sequence = get32(raw + 8);
    r->state = (enum ubl_txn_state)get32(raw + 12);
    r->type = (enum ubl_image_type)get32(raw + 16);
    r->target = get32(raw + 20);
    r->length = get32(raw + 24);
    r->image_crc = get32(raw + 28);
    r->backup_offset = get32(raw + 32);
    r->backup_length = get32(raw + 36);
    r->backup_crc = get32(raw + 40);
    return ubl_record_valid(r);
}

static int read_one(const struct ubl_txn_io *io, unsigned sector, struct ubl_record *r) {
    uint8_t raw[UBL_TXN_RECORD_SIZE];
    if (!io->read(io->context, io->sector[sector], raw, sizeof raw))
        return -1;
    return decode(raw, r) ? 1 : 0;
}

static bool newer(uint32_t a, uint32_t b) { return (int32_t)(a - b) > 0; }

static bool io_valid(const struct ubl_txn_io *io, bool write) {
    if (!io || !io->read || (write && (!io->erase || !io->program)) || io->sector_size < UBL_TXN_RECORD_SIZE ||
        io->sector[0] > UINT32_MAX - io->sector_size || io->sector[1] > UINT32_MAX - io->sector_size ||
        io->sector[0] % io->sector_size || io->sector[1] % io->sector_size)
        return false;
    return !(io->sector[0] < io->sector[1] + io->sector_size && io->sector[1] < io->sector[0] + io->sector_size);
}

static bool same_record(const struct ubl_record *a, const struct ubl_record *b) {
    return a->sequence == b->sequence && a->state == b->state && a->type == b->type && a->target == b->target &&
           a->length == b->length && a->image_crc == b->image_crc && a->backup_offset == b->backup_offset &&
           a->backup_length == b->backup_length && a->backup_crc == b->backup_crc;
}

static bool transition_ok(enum ubl_txn_state from, enum ubl_txn_state to) {
    switch (from) {
    case UBL_TXN_NORMAL:
        return to == UBL_TXN_NORMAL || to == UBL_TXN_INSTALL;
    case UBL_TXN_INSTALL:
        return to == UBL_TXN_TRYING || to == UBL_TXN_ROLLBACK;
    case UBL_TXN_TRYING:
        return to == UBL_TXN_NORMAL || to == UBL_TXN_ROLLBACK;
    case UBL_TXN_ROLLBACK:
        return to == UBL_TXN_NORMAL || to == UBL_TXN_ROLLBACK;
    default:
        return false;
    }
}

bool ubl_txn_load(const struct ubl_txn_io *io, struct ubl_txn_snapshot *out) {
    if (!out)
        return false;
    memset(out, 0, sizeof *out);
    if (!io_valid(io, false))
        return false;
    struct ubl_record a, b;
    int ra = read_one(io, 0, &a), rb = read_one(io, 1, &b);
    if (ra < 0 || rb < 0)
        return false;
    bool va = ra != 0, vb = rb != 0;
    if (!va && !vb)
        return true;
    if (va && vb) {
        uint32_t distance = a.sequence - b.sequence;
        if (distance == 0U && !same_record(&a, &b))
            return false;
        if (distance == 0x80000000U)
            return false; // half-range ordering is ambiguous
    }
    out->valid = true;
    out->sector = vb && (!va || newer(b.sequence, a.sequence)) ? 1U : 0U;
    out->record = out->sector ? b : a;
    return true;
}

bool ubl_txn_store(const struct ubl_txn_io *io, const struct ubl_record *record) {
    if (!record || !io_valid(io, true) || !ubl_record_valid(record))
        return false;
    struct ubl_txn_snapshot current;
    if (!ubl_txn_load(io, &current))
        return false;
    unsigned target = current.valid ? 1U - current.sector : 0U;
    struct ubl_record next = *record;
    if (current.valid) {
        if (next.sequence != current.record.sequence + 1U || !transition_ok(current.record.state, next.state))
            return false;
    } else if (next.sequence == 0U) {
        next.sequence = 1U;
    }
    uint8_t raw[UBL_TXN_RECORD_SIZE];
    encode(&next, raw);
    put32(raw + 48, UBL_TXN_COMMIT);
    if (!io->erase(io->context, io->sector[target], io->sector_size))
        return false;
    if (!io->program(io->context, io->sector[target], raw, UBL_TXN_BODY_SIZE))
        return false;
    if (!io->program(io->context, io->sector[target] + UBL_TXN_BODY_SIZE, raw + UBL_TXN_BODY_SIZE, 4U))
        return false;
    struct ubl_record verify;
    return read_one(io, target, &verify) == 1 && verify.sequence == next.sequence && verify.state == next.state &&
           verify.type == next.type && verify.target == next.target && verify.length == next.length &&
           verify.image_crc == next.image_crc && verify.backup_offset == next.backup_offset &&
           verify.backup_length == next.backup_length && verify.backup_crc == next.backup_crc;
}
