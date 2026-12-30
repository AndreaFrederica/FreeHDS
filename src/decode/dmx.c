// Idle-high receiver output, 250 kbaud 8N2. Slot zero after BREAK selects
// ordinary DMX or RDM. Discovery replies have a separate masked preamble and checksum.
#include "decode.h"

int dmx_decode(const struct dig *d, float spus, struct dec_result *r) {
    dec_reset(r);
    float bit = 4 * spus;
    // Exact bit strides also fit a full universe in a stock 8K capture.
    if (bit < UART_MIN_SPB && bit != 1 && bit != 2 && bit != 3) return -1;
    unsigned slot = 0, length = 0, sum = 0, check = 0;
    bool packet = false, rdm = false;
    unsigned preamble = 0, encoded = 0, high = 0;
    uint32_t begin = 0, previous_break = 0;
    bool have_break = false;
    uint32_t fall = dig_find(d, 0, 0);
    while (fall < d->n) {
        uint32_t rise = dig_find(d, fall, 1);
        if (rise == d->n) break;
        if ((float)(rise - fall) >= 60 * spus) {
            uint32_t start = dig_find(d, rise, 0);
            unsigned flags = DEC_F_START;
            if ((float)(rise - fall) + 1 < 88 * spus || (float)(start - rise) + 1 < 8 * spus)
                flags |= DEC_F_FRAMING;
            if (have_break && !rdm && (float)(fall - previous_break) + 1 < 1196 * spus) flags |= DEC_F_FRAMING;
            have_break = true;
            previous_break = fall;
            // The BREAK row carries its low duration in samples. Its end
            // includes the following mark, so the receiver can recover both.
            dec_push(r, fall, start - 1, rise - fall, flags);
            preamble = encoded = 0;
            packet = true;
            slot = length = sum = 0;
            fall = start;
            continue;
        }
        uint32_t last = fall + (uint32_t)(10.5f * bit);
        if (last >= d->n) {
            if (packet || encoded) dec_push(r, fall, d->n - 1, 0, DEC_F_FRAMING);
            break;
        }
        unsigned value = 0;
        for (unsigned i = 0; i < 8; i++) {
            uint32_t sample = fall + (uint32_t)(((float)i + 1.5f) * bit);
            value |= (unsigned)dig_at(d, sample) << i;
        }
        unsigned flags = 0;
        if (!dig_at(d, fall + (uint32_t)(9.5f * bit)) || !dig_at(d, last)) flags |= DEC_F_FRAMING;
        if (!packet) {
            // E1.20 DISC_UNIQUE_BRANCH response: FE x 7, AA, then six UID
            // and two checksum bytes, each sent as (v | AA), (v | 55).
            if (!encoded) {
                if (!flags && value == 0xFE) preamble++;
                else {
                    if (!flags && preamble >= 7 && value == 0xAA) {
                        dec_push(r, fall, last, value, DEC_F_ADDR | DEC_F_READ);
                        encoded = 1;
                        sum = check = 0;
                    }
                    preamble = 0;
                }
            } else {
                if (encoded <= 12) sum += value;
                if (encoded & 1) {
                    begin = fall;
                    high = value;
                    if (flags || (high & 0xAA) != 0xAA) high |= 256;
                } else {
                    if (high > 255 || (value & 0x55) != 0x55) flags |= DEC_F_FRAMING;
                    value &= high;
                    if (encoded == 14) check = value << 8;
                    if (encoded == 16) {
                        flags |= DEC_F_STOP;
                        if ((check | value) != sum) flags |= DEC_F_PARITY;
                    }
                    dec_push(r, begin, last, value, flags);
                }
                if (++encoded > 16) encoded = 0;
            }
            fall = dig_find(d, last, 0);
            continue;
        }
        if (!slot) {
            flags |= DEC_F_ADDR;
            rdm = value == 0xCC;
        }
        if (rdm) {
            if (slot == 2) length = value;
            if ((slot == 1 && value != 1) || (slot == 2 && length < 24) ||
                (slot == 23 && value + 24 != length)) flags |= DEC_F_FRAMING;
            if (slot < 3 || slot < length) sum += value;
            else if (slot == length) check = value << 8;
            else if (slot == length + 1) {
                flags |= DEC_F_STOP;
                if ((check | value) != (sum & 0xFFFF)) flags |= DEC_F_PARITY;
                packet = false;
            }
        }
        if (slot > 512) flags |= DEC_F_FRAMING;
        dec_push(r, fall, last, value, flags);
        slot++;
        fall = dig_find(d, last, 0);
    }
    return r->n;
}
