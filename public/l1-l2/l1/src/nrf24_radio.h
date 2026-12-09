#ifndef NRF24_RADIO_H
#define NRF24_RADIO_H

#include <stdbool.h>
#include <stdint.h>
#include "link_config.h"

bool nrf24_init(void);
bool nrf24_enter_rx(void);
/* 1: кадр прочитан, 0: FIFO пуст, -1: ошибка. */
int nrf24_read_frame(uint8_t frame[RADIO_FRAME_SIZE]);

/* Драйвер не знает заголовков L2: источник заполняет очередной сырой кадр.
   Вызывается синхронно; context должен жить до возврата функции. */
typedef bool (*nrf24_frame_source)(const void *context, uint8_t index,
                                  uint8_t frame[RADIO_FRAME_SIZE]);
bool nrf24_send_frames(unsigned int count, nrf24_frame_source source,
                       const void *context, uint16_t *completed);

#endif
