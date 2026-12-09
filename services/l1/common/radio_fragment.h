#ifndef RADIO_FRAGMENT_H
#define RADIO_FRAGMENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "link_config.h"
#include "wire_bytes.h"

static inline bool radio_fragment(uint8_t frame[RADIO_FRAME_SIZE], uint16_t sequence,
                                  const uint8_t *packet, uint16_t length, uint8_t index)
{
    size_t offset = (size_t)index * RADIO_DATA_SIZE;
    if (!length || length > LINK_MTU || offset >= length)
        return false;
    size_t count = length - offset;
    if (count > RADIO_DATA_SIZE)
        count = RADIO_DATA_SIZE;
    memset(frame, 0, RADIO_FRAME_SIZE);
    link_put16(frame, sequence);
    link_put16(frame + 2, length);
    frame[4] = index;
    memcpy(frame + RADIO_HEADER_SIZE, packet + offset, count);
    return true;
}

#endif
