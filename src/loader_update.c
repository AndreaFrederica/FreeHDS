#include "loader_update.h"

#include <string.h>

#include "crc32.h"
#include "hot.h"

// Decode one page or its prefix (the vectors and tag during planning).
static bool unpack(const struct lu_blob *b, uint32_t off, uint8_t *out, uint32_t n) {
    unsigned page = off / FLASH_PAGE;
    if (page >= SLOT_IMAGE_MAX / FLASH_PAGE || off % FLASH_PAGE || n > FLASH_PAGE) return false;
    unsigned start = b->pack->offsets[page], finish = b->pack->offsets[page + 1];
    if (start >= finish || finish > b->pack->packed_size) return false;
    const uint8_t *p = b->img[0] + start;
    const uint8_t *end = b->img[0] + finish;
    unsigned pos = 0;
    while (pos < n) {
        if (p >= end) return false;
        unsigned flags = *p++;
        for (int i = 0; i < 8 && pos < n; i++, flags >>= 1) {
            if (p >= end) return false;
            if (!(flags & 1)) {
                out[pos++] = *p++;
                continue;
            }
            if (end - p < 2) return false;
            unsigned token = p[0] | (p[1] << 8);
            p += 2;
            unsigned distance = (token & 2047) + 1, count = (token >> 11) + 3;
            if (distance > pos) return false;
            while (count-- && pos < n) {
                out[pos] = out[pos - distance];
                pos++;
            }
        }
    }
    return true;
}

static bool patched(const struct lu_blob *b, int slot) { return slot == 1 && b->patch; }

// The slot never to write: the one whose loader started this boot, else (an older loader) the one stage 0 prefers
static int kept_slot(const struct lu_flash *f, const struct slots *s) {
    return f->booted == LU_BOOTED_A ? 0 : f->booted == LU_BOOTED_B ? 1 : s->active;
}

// Bytes [off, off + n) of the image linked for SLOT, with the patch applied when it has one
static bool blob_read(const struct lu_blob *b, int slot, uint32_t off, uint8_t *out, uint32_t n) {
    bool pat = patched(b, slot);
    if (b->pack) {
        if (!unpack(b, off, out, n)) return false;
    } else memcpy(out, b->img[pat ? 0 : slot] + off, n);
    if (!pat) return true;
    const uint8_t *p = b->patch, *end = p + b->patch_len;
    uint32_t pos = 0;
    while (end - p >= 3 && pos < off + n) {
        pos += (uint32_t)(p[0] | p[1] << 8);
        uint32_t len = p[2];
        p += 3;
        if (len > (uint32_t)(end - p)) return false;  // malformed (mkslots.py never writes one): stop
        for (uint32_t k = 0; k < len; k++) {
            if (pos + k >= off && pos + k < off + n) out[pos + k - off] = p[k];
        }
        p += len;
        pos += len;
    }
    return true;
}

void lu_plan(const struct lu_flash *f, const struct lu_blob *b, struct lu_plan *p) {
    p->status = LU_BAD_BLOB;
    p->blob_version = 0;
    p->target = 0;
    slots_scan(f->mem, &p->slots);
    uint32_t v[2] = {0, 0};
    for (int i = 0; i < 2; i++) {
        const uint8_t *img = b->img[patched(b, i) ? 0 : i];
        uint8_t head[LOADER_TAG_OFF + sizeof(struct loader_tag)];  // all slots_image_ok reads of a patched image
        if (!img) return;
        if (b->pack || patched(b, i)) {
            if (b->length[i] < sizeof head) return;
            if (!blob_read(b, i, 0, head, sizeof head)) return;
            img = head;
        }
        if (!slots_image_ok(img, b->length[i], i, &v[i])) return;
    }
    if (v[0] != v[1]) return;  // the two links of one build
    p->blob_version = v[0];
    int act = p->slots.active;
    p->status = LU_CURRENT;
    if (act < 0) {  // neither slot boots: A first, as stage 0 prefers it
        p->status = LU_NEEDED;
        return;
    }
    p->target = 1 - kept_slot(f, &p->slots);  // after a rollback boot (F2) the newer, rolled-back slot (C9)
    uint32_t have = p->slots.slot[act].version;
    // Newer than what boots, or the same with the other slot gone (restores the spare)
    if (v[0] > have || (v[0] == have && !p->slots.slot[p->target].valid)) p->status = LU_NEEDED;
}

static bool program_chunk(const struct lu_flash *f, uint32_t addr, const uint8_t *p, uint32_t n) {
    uint32_t even = n & ~1U;
    if (even && !f->program(addr, p, even)) return false;
    if (n & 1U) {
        const uint8_t last[2] = {p[n - 1U], 0xFF};
        return f->program(addr + even, last, 2);
    }
    return true;
}

// The CRC-32 of the whole image, as it will be programmed
static bool blob_crc(const struct lu_blob *b, int slot, uint32_t len, uint32_t *crc) {
    uint8_t buf[FLASH_PAGE];
    *crc = 0;
    for (uint32_t off = 0; off < len; off += FLASH_PAGE) {
        uint32_t n = len - off < FLASH_PAGE ? len - off : FLASH_PAGE;
        if (!blob_read(b, slot, off, buf, n)) return false;
        *crc = crc32(*crc, buf, n);
    }
    return !b->pack || *crc == b->pack->crc[slot];
}

static bool program_page(const struct lu_flash *f, const struct lu_blob *b, int slot, uint32_t base, uint32_t off,
                         uint32_t n) {
    uint8_t buf[FLASH_PAGE];
    return blob_read(b, slot, off, buf, n) && program_chunk(f, base + off, buf, n);
}

CODE_PATH(COLD) bool lu_write(const struct lu_flash *f, const struct lu_blob *b, const struct lu_plan *p) {
    if (p->status != LU_NEEDED) return false;
    // Never the slot that started this boot (or, not knowing it, the active one); A when none boots
    int slot = p->target, kept = kept_slot(f, &p->slots);
    if (p->slots.active >= 0 && slot == kept) return false;
    uint32_t len = b->length[slot], base = SLOT_BASE(slot), crc;
    if (!blob_crc(b, slot, len, &crc)) return false;
    if (f->arm) f->arm(slot);
    bool ok = true;
    f->feed();
    ok = f->erase(base + SLOT_HEADER_OFF);  // invalid from here on
    for (uint32_t off = 0; ok && off < len; off += FLASH_PAGE) {
        f->feed();
        ok = f->erase(base + off);
        f->feed();
        ok = ok && program_page(f, b, slot, base, off, len - off < FLASH_PAGE ? len - off : FLASH_PAGE);
    }
    f->feed();
    ok = ok && crc32(0, f->mem + (base - OURS_BASE), len) == crc;  // what the CPU reads back
    if (ok) {
        struct slot_header h;
        slots_make_header(&h, p->blob_version, len, crc);
        ok = f->program(base + SLOT_HEADER_OFF, &h, sizeof h);
    }
    if (f->arm) f->arm(-1);
    if (!ok) return false;
    struct slots after;
    slots_scan(f->mem, &after);
    return after.slot[slot].valid && after.slot[slot].version == p->blob_version;
}
