#include "fontstore.h"
#include <string.h>
#include "crc32.h"
#include "dataflash.h"

static const uint8_t owner[8] = {'F', 'H', 'D', 'F', 'O', 'N', 'T', '1'};
static const uint32_t header[] = {0x31544E46U, FONT_BYTES, FONT_CRC};
#define PAYLOAD (DF_FONT_BASE + sizeof header)
_Static_assert(DF_REF_END <= DF_FONT_MARK && PAYLOAD + FONT_BYTES <= DF_SIZE, "font partition");
static bool ready, receiving;
static unsigned next;

bool fontstore_ready(void) { return ready; }

void fontstore_read(unsigned offset, uint8_t *data, unsigned length) {
    if (offset <= FONT_BYTES && length <= FONT_BYTES - offset) df_read(PAYLOAD + offset, data, length);
}

static bool verified(void) {
    uint8_t buf[64];
    uint32_t crc = 0;
    for (unsigned i = 0; i < FONT_BYTES; i += sizeof buf) {
        unsigned n = FONT_BYTES - i;
        if (n > sizeof buf) n = sizeof buf;
        fontstore_read(i, buf, n);
        crc = crc32(crc, buf, n);
    }
    return crc == FONT_CRC;
}

void fontstore_open(void) {
    ready = receiving = false;
    if (df_info()->state != DF_READY) return;
    uint32_t stored[3];
    df_read(DF_FONT_BASE, stored, sizeof stored);
    ready = !memcmp(stored, header, sizeof header) && verified();
}

// Claim only a blank region. The marker survives all payload erases, so an
// interrupted transfer can restart without treating foreign bytes as ours.
static bool claim(void) {
    uint8_t buf[64];
    df_read(DF_FONT_MARK, buf, sizeof owner);
    if (!memcmp(buf, owner, sizeof owner)) return true;
    for (unsigned i = 0; i < sizeof owner; i++) {
        if ((buf[i] & owner[i]) != owner[i]) return false;
    }
    for (uint32_t a = DF_FONT_MARK; a < DF_SIZE; a += sizeof buf) {
        df_read(a, buf, sizeof buf);
        for (unsigned i = a == DF_FONT_MARK ? sizeof owner : 0; i < sizeof buf; i++) {
            if (buf[i] != 0xFF) return false;
        }
    }
    return df_program(DF_FONT_MARK, owner, sizeof owner);
}

bool fontstore_begin(uint32_t length, uint32_t crc) {
    if (ready || length != FONT_BYTES || crc != FONT_CRC || df_info()->state != DF_READY || df_busy()) return false;
    receiving = false;
    if (!claim()) return false;
    for (uint32_t a = DF_FONT_BASE; a < DF_SIZE; a += DF_SECTOR) {
        if (!df_erase(a)) return false;
    }
    next = 0;
    receiving = true;
    return true;
}

bool fontstore_put(uint32_t offset, const uint8_t *data, unsigned length) {
    if (!receiving || !length || length > FONT_BYTES || offset > FONT_BYTES - length || df_busy()) return false;
    if (offset != next) {
        // A reply may have been lost. Only acknowledge an identical repeat.
        if (offset + length != next) return false;
        uint8_t buf[32];
        while (length) {
            unsigned n = length < sizeof buf ? length : sizeof buf;
            fontstore_read(offset, buf, n);
            if (memcmp(buf, data, n)) return false;
            offset += n;
            data += n;
            length -= n;
        }
        return true;
    }
    if (!df_program(PAYLOAD + offset, data, length)) return false;
    next += length;
    return true;
}

bool fontstore_finish(void) {
    if (!receiving || next != FONT_BYTES || df_busy()) return false;
    receiving = false;
    ready = verified() && df_program(DF_FONT_BASE, header, sizeof header);
    return ready;
}

// A torn record consumes just its own slot. A scan after a reset or write
// failure finds the newest good entry and never programs a used byte twice.
struct theme_entry {
    uint16_t palette[13], slot;
    uint32_t crc;
};
_Static_assert(sizeof(struct theme_entry) == 32, "palette record size");

static uint32_t theme_scan(unsigned slot, struct theme_entry *latest) {
    uint32_t next_addr = DF_THEME_BASE;
    for (uint32_t a = DF_THEME_BASE; a < DF_FONT_BASE; a += sizeof *latest) {
        struct theme_entry e;
        df_read(a, &e, sizeof e);
        const uint8_t *bytes = (const uint8_t *)&e;
        for (unsigned i = 0; i < sizeof e; i++) {
            if (bytes[i] == 0xff) continue;
            next_addr = a + sizeof e;
            if (e.slot == slot && e.crc == crc32(0, bytes, sizeof e - sizeof e.crc)) *latest = e;
            break;
        }
    }
    return next_addr;
}

bool fontstore_theme(unsigned slot, uint16_t palette[13]) {
    if (!ready || slot < 1 || slot > 8 || df_busy()) return false;
    struct theme_entry latest = {0};
    theme_scan(slot, &latest);
    if (!latest.slot) return false;
    memcpy(palette, latest.palette, sizeof latest.palette);
    return true;
}

bool fontstore_save_theme(unsigned slot, const uint16_t palette[13]) {
    if (!ready || slot < 1 || slot > 8 || df_busy()) return false;
    uint8_t marker[sizeof owner];
    df_read(DF_FONT_MARK, marker, sizeof marker);
    if (memcmp(marker, owner, sizeof owner)) return false;
    struct theme_entry entry = {0};
    uint32_t addr = theme_scan(slot, &entry);
    if (entry.slot && !memcmp(entry.palette, palette, sizeof entry.palette)) return true;
    if (addr == DF_FONT_BASE) return false;
    entry.slot = (uint16_t)slot;
    memcpy(entry.palette, palette, sizeof entry.palette);
    entry.crc = crc32(0, (const uint8_t *)&entry, sizeof entry - sizeof entry.crc);
    if (!df_program(addr, &entry, sizeof entry)) return false;
    struct theme_entry check;
    df_read(addr, &check, sizeof check);
    return !memcmp(&entry, &check, sizeof entry);
}
