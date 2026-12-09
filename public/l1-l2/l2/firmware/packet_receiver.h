#ifndef PACKET_RECEIVER_H
#define PACKET_RECEIVER_H

#include <stdint.h>
#include "link_config.h"

struct packet_receiver {
    /* Публичные счётчики использует готовый modem.c. */
    uint64_t frames, expired, invalid;
    /* TODO L2: добавить состояние частичных и уже доставленных сообщений. */
};

/* 1 — полный IP-пакет записан в packet, 0 — ждём данные/дубликат,
   -1 — некорректный кадр. length заполняется только при результате 1.
   now_ms — монотонное время, длина packet-буфера равна LINK_MTU. */
int packet_receiver_push(struct packet_receiver *receiver,
                         const uint8_t frame[RADIO_FRAME_SIZE], int64_t now_ms,
                         uint8_t packet[LINK_MTU], uint16_t *length);
void packet_receiver_expire(struct packet_receiver *receiver, int64_t now_ms);

#endif
