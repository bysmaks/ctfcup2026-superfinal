#ifndef MODEM_DEBUG_H
#define MODEM_DEBUG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "wire_bytes.h"

#define MODEM_DEBUG_SIZE 52
struct modem_debug {
    bool waiting;
    uint16_t turn, last_end;
    uint8_t status, config, feature, dynpd;
    uint32_t grants, grant_failed, ends, ignored_ends;
    uint32_t max_rt, tx_timeout, tx_other;
    uint32_t last_grant_us, max_grant_us, rx_full;
};

static inline void modem_debug_encode(uint8_t data[MODEM_DEBUG_SIZE], const struct modem_debug *s)
{
    data[0] = 1;
    data[1] = s->waiting ? 1 : 0;
    link_put16(data + 2, s->turn);
    link_put16(data + 4, s->last_end);
    data[6] = s->status;
    data[7] = s->config;
    data[8] = s->feature;
    data[9] = s->dynpd;
    data[10] = data[11] = 0;
    const uint32_t counters[] = {
        s->grants, s->grant_failed, s->ends, s->ignored_ends,
        s->max_rt, s->tx_timeout, s->tx_other, s->last_grant_us, s->max_grant_us, s->rx_full,
    };
    for (unsigned int i = 0; i < sizeof(counters) / sizeof(counters[0]); ++i)
        link_put32(data + 12 + i * 4, counters[i]);
}

static inline bool modem_debug_decode(struct modem_debug *s, const uint8_t *data, size_t length)
{
    if (length != MODEM_DEBUG_SIZE || data[0] != 1 || data[1] > 1 || data[10] || data[11])
        return false;
    *s = (struct modem_debug) {
        .waiting = data[1] != 0, .turn = link_u16(data + 2), .last_end = link_u16(data + 4),
        .status = data[6], .config = data[7], .feature = data[8], .dynpd = data[9],
        .grants = link_u32(data + 12), .grant_failed = link_u32(data + 16),
        .ends = link_u32(data + 20), .ignored_ends = link_u32(data + 24),
        .max_rt = link_u32(data + 28), .tx_timeout = link_u32(data + 32),
        .tx_other = link_u32(data + 36), .last_grant_us = link_u32(data + 40),
        .max_grant_us = link_u32(data + 44), .rx_full = link_u32(data + 48),
    };
    return true;
}

#endif
