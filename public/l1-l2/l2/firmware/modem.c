#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "modem.h"
#include "modem_uart.h"
#include "nrf24_radio.h"
#include "radio_link.h"
#include "packet_receiver.h"
#include "radio_turn.h"
#include "turn_scheduler.h"
#include "uart_protocol.h"

static struct packet_receiver radio_receiver;
static struct turn_scheduler scheduler;
static uint8_t incoming_packet[LINK_MTU];
static uint32_t uart_rx_drops;
static bool connected;
static struct {
    uint16_t sequence, length;
    uint8_t packet[LINK_MTU];
} uplink[LINK_WINDOW];
static unsigned int uplink_head, uplink_count;

static void handle_uart(uint8_t type, uint16_t sequence, const uint8_t *data, uint16_t length)
{
    if (type == LINK_PING) {
        modem_uart_hello();
        connected = true;
    } else if (type == LINK_PACKET) {
        if (!length || uplink_count == LINK_WINDOW) {
            uint8_t error[3] = { LINK_BAD_PACKET, 0, 0 };
            modem_uart_send(LINK_RESULT, sequence, error, sizeof(error));
            return;
        }
        unsigned int slot = (uplink_head + uplink_count++) % LINK_WINDOW;
        uplink[slot].sequence = sequence;
        uplink[slot].length = length;
        memcpy(uplink[slot].packet, data, length);
        connected = true;
    }
}

void modem_run(void)
{
    if (!nrf24_init() || !modem_uart_open() || !nrf24_enter_rx())
        return;
    modem_uart_hello();

    int64_t last_stats = esp_timer_get_time();
    int64_t last_idle = esp_timer_get_time();
    for (;;) {
        modem_uart_poll(handle_uart);

        for (unsigned int budget = 0; budget < 64; ++budget) {
            uint8_t frame[RADIO_FRAME_SIZE], kind;
            uint16_t received_turn, length;
            int result = nrf24_read_frame(frame);
            if (result < 0)
                return;
            if (!result)
                break;
            if (radio_turn_parse(frame, &received_turn, &kind)) {
                turn_scheduler_receive(&scheduler, received_turn, kind, esp_timer_get_time());
            } else if (packet_receiver_push(&radio_receiver, frame, esp_timer_get_time() / 1000,
                                     incoming_packet, &length) == 1) {
                if (!modem_uart_send(LINK_RX_PACKET, link_u16(frame), incoming_packet, length))
                    ++uart_rx_drops;
            }
        }
        int64_t now = esp_timer_get_time();
        packet_receiver_expire(&radio_receiver, now / 1000);
        turn_scheduler_tick(&scheduler, now);
        if (connected && turn_scheduler_ready(&scheduler, now)) {
            if (now - last_idle >= 500000) {
                vTaskDelay(1);
                last_idle = esp_timer_get_time();
            }
            if (uplink_count) {
                uint16_t frames = 0;
                bool ok = radio_link_send_packet(uplink[uplink_head].sequence,
                                                  uplink[uplink_head].packet,
                                                  uplink[uplink_head].length, &frames);
                uint8_t result[3] = { ok ? LINK_TX_OK : LINK_TX_ERROR, 0, 0 };
                link_put16(result + 1, frames);
                if (!modem_uart_send(LINK_RESULT, uplink[uplink_head].sequence, result, sizeof(result)))
                    return;
                uplink_head = (uplink_head + 1) % LINK_WINDOW;
                --uplink_count;
            }
            turn_scheduler_grant(&scheduler);
        }
        if (!connected)
            vTaskDelay(1);
        if (now - last_stats >= 1000000) {
            uint8_t stats[20];
            link_put32(stats, (uint32_t)radio_receiver.frames);
            link_put32(stats + 4, (uint32_t)radio_receiver.expired);
            link_put32(stats + 8, (uint32_t)radio_receiver.invalid);
            link_put32(stats + 12, uart_rx_drops);
            link_put32(stats + 16, scheduler.timeouts);
            modem_uart_send(LINK_STATS, 0, stats, sizeof(stats));
            last_stats = now;
        }
    }
}
