#include <stdio.h>
#include "nrf24_radio.h"

bool nrf24_init(void)
{
    /* TODO: настройка nRF, адресов, FIFO/IRQ и проверка результата. */
    puts("TODO L1: implement nrf24_init()");
    return false;
}

bool nrf24_enter_rx(void)
{
    /* TODO: перевод радио в приём. */
    return false;
}

int nrf24_read_frame(uint8_t frame[RADIO_FRAME_SIZE])
{
    (void)frame;
    /* TODO: 1 — кадр прочитан, 0 — данных нет, -1 — ошибка. */
    return -1;
}

bool nrf24_send_frames(unsigned int count, nrf24_frame_source source,
                       const void *context, uint16_t *completed)
{
    (void)count;
    (void)source;
    (void)context;
    *completed = 0;
    /* TODO: получить кадры из source(context, index, frame), передать,
       проверить результат, ограничить ожидание и восстановить RX при ошибке.
       completed — число успешно переданных кадров. Достаточна простая
       последовательная передача; оптимизация заполнения FIFO необязательна. */
    return false;
}
