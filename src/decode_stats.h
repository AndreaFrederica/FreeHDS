#ifndef FREEHDS_DECODE_STATS_H
#define FREEHDS_DECODE_STATS_H
#include "decode_scpi.h"

// Event boundaries, inclusive in sample coordinates. No second copy of the record.
static inline bool packet_begin(enum decode_proto p, const struct dec_item *it, unsigned i) {
    if (!i) return true;
    unsigned f = it[i].flags;
    switch (p) {
    case DECODE_WS2812: return (it[i].value >> 24) == 1;
    case DECODE_DMX: return (f & DEC_F_START) || (f & DEC_F_READ);
    case DECODE_ONEWIRE: case DECODE_IR: case DECODE_I2C: return f & DEC_F_START;
    case DECODE_LIN: case DECODE_CAN: case DECODE_MODBUS: case DECODE_MDIO: return f & DEC_F_ADDR;
    default: {
        // On unframed streams a gap of one previous word separates bursts.
        const struct dec_item *prev = it + i - 1;
        return it[i].start > prev->end + 1 + (prev->end - prev->start);
    }
    }
}

static inline bool missing_ack(enum decode_proto p, unsigned f) {
    if (f & (DEC_F_ACK | DEC_F_FRAMING)) return false;
    if (p == DECODE_ONEWIRE) return f & DEC_F_START;
    if (p == DECODE_CAN || p == DECODE_MDIO) return f & DEC_F_STOP;
    return p == DECODE_I2C;
}

static inline bool event_alert(enum decode_proto p, unsigned f) {
    return (f & (DEC_F_FRAMING | DEC_F_PARITY | DEC_F_GAP)) || missing_ack(p, f);
}

enum decode_metric {
    DM_EVENTS, DM_PACKETS, DM_ALERTS, DM_FRAME, DM_CHECK, DM_ACK, DM_NACK, DM_GAPS,
    DM_SHORTEST, DM_LONGEST, DM_MAX_IDLE, DM_SPAN, DM_SPECIAL, DM_SECOND, DM_COUNT
};
struct decode_stats { unsigned value[DM_COUNT]; };

static inline struct decode_stats decode_summarize(enum decode_proto p, const struct dec_item *it, unsigned n) {
    struct decode_stats result = {0};
    unsigned *v = result.value;
    v[DM_EVENTS] = n;
    for (unsigned i = 0; i < n; ++i) {
        const struct dec_item *d = it + i;
        unsigned f = d->flags, width = d->end - d->start + 1U;
        v[DM_PACKETS] += packet_begin(p, it, i);
        v[DM_ALERTS] += event_alert(p, f);
        v[DM_FRAME] += !!(f & DEC_F_FRAMING);
        v[DM_CHECK] += !!(f & DEC_F_PARITY);
        v[DM_ACK] += !!(f & DEC_F_ACK);
        v[DM_NACK] += missing_ack(p, f);
        v[DM_GAPS] += !!(f & DEC_F_GAP);
        if (!i || width < v[DM_SHORTEST]) v[DM_SHORTEST] = width;
        if (width > v[DM_LONGEST]) v[DM_LONGEST] = width;
        if (i && d->start > it[i - 1].end) {
            unsigned idle = d->start - it[i - 1].end - 1U;
            if (idle > v[DM_MAX_IDLE]) v[DM_MAX_IDLE] = idle;
        }
        if (p == DECODE_DMX) {
            v[DM_SPECIAL] += (f & DEC_F_ADDR) && d->value == 0xCC;
            v[DM_SECOND] += !!(f & DEC_F_READ);
        } else if (p == DECODE_WS2812) {
            unsigned rgb = d->value & 0xFFFFFFU;
            v[DM_SPECIAL] += rgb == 0xFFFFFFU;
            v[DM_SECOND] += !rgb;
        } else if (p == DECODE_CAN) {
            v[DM_SPECIAL] += (f & DEC_F_ADDR) && (f & DEC_F_FD);
            v[DM_SECOND] += (f & DEC_F_ADDR) && (f & DEC_F_EXT);
        } else if (p == DECODE_I2C || p == DECODE_MDIO) {
            v[DM_SPECIAL] += (f & DEC_F_ADDR) && (f & DEC_F_READ);
            v[DM_SECOND] += (f & DEC_F_ADDR) && !(f & DEC_F_READ);
        } else {
            v[DM_SPECIAL] += d->value >= 32 && d->value < 127;
            v[DM_SECOND] += d->value == 0;
        }
    }
    if (n) v[DM_SPAN] = it[n - 1].end - it[0].start + 1U;
    return result;
}
#endif
