#include <stdio.h>
#include <string.h>
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "esp_support.h"
#include "modem_uart.h"
#include "uart_protocol.h"

static struct link_reader reader;
static uint8_t received[LINK_RAW_MAX], reply_raw[LINK_RAW_MAX], reply_wire[LINK_WIRE_MAX];

bool modem_uart_open(void)
{
    printf("Switching UART0 to %d baud, binary modem protocol.\n", LINK_BAUD);
    fflush(stdout);
    if (!esp_driver_ok(uart_driver_install(UART_NUM_0, 16384, 32768, 0, NULL, 0), "UART driver") ||
        !esp_driver_ok(uart_wait_tx_done(UART_NUM_0, pdMS_TO_TICKS(100)), "UART drain") ||
        !esp_driver_ok(uart_set_baudrate(UART_NUM_0, LINK_BAUD), "UART baud"))
        return false;
    uart_flush_input(UART_NUM_0);
    esp_binary_mode();
    return true;
}

bool modem_uart_send(uint8_t type, uint16_t sequence, const uint8_t *data, size_t length)
{
    size_t size = link_frame(reply_raw, reply_wire, type, sequence, data, length);
    if (type == LINK_RX_PACKET) {
        size_t free_bytes = 0;
        if (uart_get_tx_buffer_free_size(UART_NUM_0, &free_bytes) != ESP_OK ||
            free_bytes < size + 512)
            return false; /* Не блокируем RX из-за UART; оставляем место служебным ответам. */
    }
    return uart_write_bytes(UART_NUM_0, reply_wire, size) == (int)size;
}

void modem_uart_hello(void)
{
    uint8_t data[LINK_HELLO_SIZE];
    link_put16(data, LINK_MTU);
    data[2] = LINK_WINDOW;
    data[3] = RADIO_FRAME_SIZE;
    data[4] = RADIO_CHANNEL;
    data[5] = RADIO_RATE_MBPS;
    data[6] = (uint8_t)((uint32_t)LINK_BAUD >> 24);
    data[7] = (uint8_t)((uint32_t)LINK_BAUD >> 16);
    data[8] = (uint8_t)((uint32_t)LINK_BAUD >> 8);
    data[9] = (uint8_t)LINK_BAUD;
    memcpy(data + 10, RADIO_ADDRESS, sizeof(RADIO_ADDRESS));
    data[15] = LINK_CAP_DUPLEX | LINK_CAP_AUTO_ACK;
    modem_uart_send(LINK_HELLO, 0, data, sizeof(data));
}


void modem_uart_poll(modem_uart_handler handler)
{
    uint8_t chunk[256];
    int size = uart_read_bytes(UART_NUM_0, chunk, sizeof(chunk), 0);
    for (int i = 0; i < size; ++i) {
        if (link_feed(&reader, chunk[i], received) != 1)
            continue;
        handler(received[1], link_u16(received + 2), received + LINK_HEADER_SIZE,
                link_u16(received + 4));
    }
}
