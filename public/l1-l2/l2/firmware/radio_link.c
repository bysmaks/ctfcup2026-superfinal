#include "radio_link.h"

bool radio_link_send_packet(uint16_t sequence, const uint8_t *packet,
                            uint16_t length, uint16_t *completed)
{
    (void)sequence;
    (void)packet;
    (void)length;
    *completed = 0;
    /* TODO L2: восстановить формат, сформировать DATA-кадры и передать
       через nrf24_send_frames(). Успех возвращать только после передачи. */
    return false;
}
