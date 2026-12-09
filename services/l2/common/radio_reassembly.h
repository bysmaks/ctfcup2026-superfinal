#ifndef RADIO_REASSEMBLY_H
#define RADIO_REASSEMBLY_H

#include "radio_fragment.h"
#include "ip_packet.h"

#define RADIO_RX_SLOTS 8
#define RADIO_RX_TIMEOUT_MS 500
#define RADIO_MAX_FRAGMENTS ((LINK_MTU + RADIO_DATA_SIZE - 1) / RADIO_DATA_SIZE)
_Static_assert(RADIO_MAX_FRAGMENTS <= 64, "fragment bitmap is too small");

struct radio_rx_slot {
    bool used;
    uint16_t sequence, length;
    uint64_t bitmap;
    int64_t updated_ms;
    uint8_t packet[LINK_MTU];
};

struct radio_reassembly {
    struct radio_rx_slot slots[RADIO_RX_SLOTS];
    struct {
        bool used;
        uint16_t sequence, length;
        int64_t completed_ms;
    } recent[16];
    unsigned int recent_next;
    uint64_t frames, completed, invalid, duplicates, expired, evicted;
};

static inline void radio_rx_expire(struct radio_reassembly *rx, int64_t now_ms)
{
    for (unsigned int i = 0; i < RADIO_RX_SLOTS; ++i) {
        if (rx->slots[i].used && now_ms - rx->slots[i].updated_ms >= RADIO_RX_TIMEOUT_MS) {
            rx->slots[i].used = false;
            ++rx->expired;
        }
    }
}

static inline int radio_rx_push(struct radio_reassembly *rx, const uint8_t frame[32],
                                int64_t now_ms, uint8_t packet[LINK_MTU], uint16_t *length)
{
    ++rx->frames;
    radio_rx_expire(rx, now_ms);
    uint16_t sequence = link_u16(frame);
    uint16_t size = link_u16(frame + 2);
    unsigned int count = (size + RADIO_DATA_SIZE - 1) / RADIO_DATA_SIZE;
    unsigned int index = frame[4];
    if (!size || size > LINK_MTU || index >= count) {
        ++rx->invalid;
        return -1;
    }
    for (unsigned int i = 0; i < 16; ++i) {
        if (rx->recent[i].used && rx->recent[i].sequence == sequence &&
            rx->recent[i].length == size &&
            now_ms - rx->recent[i].completed_ms < RADIO_RX_TIMEOUT_MS) {
            ++rx->duplicates;
            return 0;
        }
    }

    struct radio_rx_slot *slot = NULL, *empty = NULL, *oldest = &rx->slots[0];
    for (unsigned int i = 0; i < RADIO_RX_SLOTS; ++i) {
        struct radio_rx_slot *candidate = &rx->slots[i];
        if (candidate->used && candidate->sequence == sequence)
            slot = candidate;
        if (!candidate->used && !empty)
            empty = candidate;
        if (candidate->updated_ms < oldest->updated_ms)
            oldest = candidate;
    }
    if (!slot) {
        slot = empty ? empty : oldest;
        if (slot->used)
            ++rx->evicted;
        *slot = (struct radio_rx_slot) {
            .used = true, .sequence = sequence, .length = size, .updated_ms = now_ms,
        };
    }
    if (slot->length != size) {
        ++rx->invalid;
        return -1;
    }

    uint64_t bit = UINT64_C(1) << index;
    size_t offset = (size_t)index * RADIO_DATA_SIZE;
    size_t bytes = size - offset;
    if (bytes > RADIO_DATA_SIZE)
        bytes = RADIO_DATA_SIZE;
    if (slot->bitmap & bit) {
        ++rx->duplicates;
        if (memcmp(slot->packet + offset, frame + RADIO_HEADER_SIZE, bytes)) {
            slot->used = false; 
            ++rx->invalid;
            return -1;
        }
        return 0;
    }
    memcpy(slot->packet + offset, frame + RADIO_HEADER_SIZE, bytes);
    slot->bitmap |= bit;
    slot->updated_ms = now_ms;
    uint64_t complete = count == 64 ? UINT64_MAX : (UINT64_C(1) << count) - 1;
    if (slot->bitmap != complete)
        return 0;

    slot->used = false;
    if (!radio_ip_valid(slot->packet, size)) {
        ++rx->invalid;
        return -1;
    }
    memcpy(packet, slot->packet, size);
    *length = size;
    unsigned int recent = rx->recent_next++ % 16;
    rx->recent[recent].used = true;
    rx->recent[recent].sequence = sequence;
    rx->recent[recent].length = size;
    rx->recent[recent].completed_ms = now_ms;
    ++rx->completed;
    return 1;
}

#endif
