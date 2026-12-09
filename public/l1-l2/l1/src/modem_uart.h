#ifndef MODEM_UART_H
#define MODEM_UART_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool modem_uart_open(void);
bool modem_uart_send(uint8_t type, uint16_t sequence, const uint8_t *data, size_t length);
void modem_uart_hello(void);
/* data принадлежит парсеру и действителен только во время callback. */
typedef void (*modem_uart_handler)(uint8_t type, uint16_t sequence,
                                   const uint8_t *data, uint16_t length);
void modem_uart_poll(modem_uart_handler handler);

#endif
