#include "packet_receiver.h"

int packet_receiver_push(struct packet_receiver *receiver,
                         const uint8_t frame[RADIO_FRAME_SIZE], int64_t now_ms,
                         uint8_t packet[LINK_MTU], uint16_t *length)
{
    (void)frame;
    (void)now_ms;
    (void)packet;
    (void)length;
    ++receiver->frames;
    /* TODO L2: разбор, проверка, сборка, дубликаты. Не отдавать неполный пакет. */
    return -1;
}

void packet_receiver_expire(struct packet_receiver *receiver, int64_t now_ms)
{
    (void)receiver;
    (void)now_ms;
    /* TODO L2: освобождение незавершённых сборок по таймауту. */
}
