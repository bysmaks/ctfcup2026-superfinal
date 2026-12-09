#ifndef RADIO_LINK_H
#define RADIO_LINK_H

#include <stdbool.h>
#include <stdint.h>

/* L2: пакет → последовательность радиокадров. RX-сборщик — common/radio_reassembly.h. */
bool radio_link_send_packet(uint16_t sequence, const uint8_t *packet,
                            uint16_t length, uint16_t *completed);
bool radio_link_send_control(uint16_t turn, uint8_t kind);

#endif
