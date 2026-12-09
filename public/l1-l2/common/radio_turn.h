#ifndef RADIO_TURN_H
#define RADIO_TURN_H

#include "link_config.h"
#include "wire_bytes.h"
#include <stdbool.h>
#include <string.h>

/* ESP32 — ведущий. По одному IP-пакету в каждую сторону за один ход.
   Orange Pi передаёт только после GRANT. Потерянный END восстанавливается
   таймаутом; запас по времени не даёт сторонам одновременно начать TX. */
#define RADIO_TURN_GRANT 0xf0
#define RADIO_TURN_END 0xf1
#define RADIO_TURN_GUARD_US 5000 /* Покрывает также повторы управляющего кадра при потере ACK. */
#define RADIO_TURN_WAIT_US 2000
#define RADIO_TURN_LATEST_START_US 20000
#define RADIO_TURN_PEER_LIMIT_US 500000
#define RADIO_TURN_TIMEOUT_US 650000

static inline void radio_turn_frame(uint8_t frame[RADIO_FRAME_SIZE], uint16_t turn, uint8_t kind)
{
    memset(frame, 0, RADIO_FRAME_SIZE);
    link_put16(frame, turn);
    frame[4] = kind;
    memcpy(frame + 5, "TURN", 4);
    frame[9] = 1;
}

static inline bool radio_turn_parse(const uint8_t frame[RADIO_FRAME_SIZE],
                                    uint16_t *turn, uint8_t *kind)
{
    if (link_u16(frame + 2) != 0 || memcmp(frame + 5, "TURN", 4) || frame[9] != 1 ||
        (frame[4] != RADIO_TURN_GRANT && frame[4] != RADIO_TURN_END))
        return false;
    *turn = link_u16(frame);
    *kind = frame[4];
    return true;
}

#endif
