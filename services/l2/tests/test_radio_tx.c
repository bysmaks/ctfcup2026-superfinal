#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "esp_support.h"
#include "nrf24_bus.h"
#include "nrf24_radio.h"
#include "nrf24_registers.h"
#include "radio_fragment.h"
#include "radio_link.h"
#include "radio_turn.h"

static uint8_t fifo[3][RADIO_FRAME_SIZE], sent[64][RADIO_FRAME_SIZE];
static unsigned int queued, delivered, flushed, fail_after;
static uint8_t status, config;
static bool ce, stall;
static int64_t clock_us;

int64_t esp_timer_get_time(void) { clock_us += 50; return clock_us; }
void esp_rom_delay_us(uint32_t us) { clock_us += us; }
void esp_sleep_ms(uint32_t ms) { clock_us += ms * 1000; }
bool nrf_bus_ce_init(void) { return true; }
bool nrf_bus_spi_open(void) { return true; }
bool nrf_bus_ce_set(int high) { ce = high != 0; return true; }
uint8_t nrf_bus_status(void) { return status; }

bool nrf_bus_write_reg(uint8_t reg, uint8_t value)
{
    if (reg == REG_CONFIG)
        config = value;
    else if (reg == REG_STATUS)
        status &= (uint8_t)~value;
    return true;
}

bool nrf_bus_command(uint8_t cmd)
{
    assert(cmd == CMD_FLUSH_TX);
    queued = 0;
    ++flushed;
    return true;
}

bool nrf_bus_read_reg(uint8_t reg, uint8_t *value)
{
    if (reg == REG_CONFIG || reg == REG_FEATURE || reg == REG_DYNPD) {
        *value = reg == REG_CONFIG ? config : 0;
        return true;
    }
    if (reg == REG_STATUS) {
        *value = status;
        return true;
    }
    assert(reg == REG_FIFO_STATUS);
    if (ce && config == 0x0e && queued && !stall) {
        if (delivered >= fail_after) {
            status |= 0x10; /* MAX_RT */
        } else {
            memcpy(sent[delivered++], fifo[0], RADIO_FRAME_SIZE);
            --queued;
            memmove(fifo[0], fifo[1], queued * RADIO_FRAME_SIZE);
            status |= 0x20; /* TX_DS */
        }
    }
    *value = (queued == 0 ? 0x10 : 0) | (queued == 3 ? 0x20 : 0) | 1;
    return true;
}

bool nrf_bus_transfer(const uint8_t *tx, uint8_t *rx, unsigned int length)
{
    assert(length == RADIO_FRAME_SIZE + 1 && tx[0] == CMD_W_TX_PAYLOAD);
    assert(queued < 3);
    memcpy(fifo[queued++], tx + 1, RADIO_FRAME_SIZE);
    memset(rx, 0, length);
    rx[0] = status;
    return true;
}

static void reset(void)
{
    queued = delivered = flushed = 0;
    fail_after = 64;
    status = 0x0e;
    config = 0x0f;
    ce = true;
    stall = false;
    clock_us = 0;
}

int main(void)
{
    uint8_t packet[LINK_MTU], expected[RADIO_FRAME_SIZE];
    for (unsigned int i = 0; i < sizeof(packet); ++i)
        packet[i] = (uint8_t)i;
    const uint16_t sizes[] = {1, 27, 28, 324, 325, 1280, LINK_MTU};
    for (unsigned int n = 0; n < sizeof(sizes) / sizeof(sizes[0]); ++n) {
        reset();
        uint16_t completed;
        unsigned int count = (sizes[n] + RADIO_DATA_SIZE - 1) / RADIO_DATA_SIZE;
        assert(radio_link_send_packet(0x1234, packet, sizes[n], &completed));
        assert(completed == count && delivered == count && queued == 0);
        assert(ce && config == 0x0f && flushed == 0);
        for (unsigned int i = 0; i < count; ++i) {
            assert(radio_fragment(expected, 0x1234, packet, sizes[n], i));
            assert(memcmp(expected, sent[i], sizeof(expected)) == 0);
        }
    }

    reset();
    assert(radio_link_send_control(123, RADIO_TURN_GRANT));
    radio_turn_frame(expected, 123, RADIO_TURN_GRANT);
    assert(delivered == 1 && memcmp(expected, sent[0], sizeof(expected)) == 0);

    uint16_t completed;
    reset();
    fail_after = 12;
    assert(!radio_link_send_packet(1, packet, sizeof(packet), &completed));
    assert(completed == 12 && delivered == 12 && flushed == 1 && queued == 0);
    assert(ce && config == 0x0f && !(status & 0x10));
    assert(nrf24_diagnostics()->max_rt == 1 && nrf24_diagnostics()->timeouts == 0);
    assert(nrf24_diagnostics()->last_status & 0x10);

    reset();
    stall = true;
    assert(!radio_link_send_packet(1, packet, 27, &completed));
    assert(completed == 0 && flushed == 1 && queued == 0);
    assert(clock_us >= RADIO_TX_TIMEOUT_US && ce && config == 0x0f);
    assert(nrf24_diagnostics()->max_rt == 1 && nrf24_diagnostics()->timeouts == 1);
    uint8_t read_config, feature, dynpd;
    assert(nrf24_debug_registers(&read_config, &feature, &dynpd));
    assert(read_config == 0x0f && feature == 0 && dynpd == 0);
    puts("Radio TX bytes, burst boundaries, MAX_RT and timeout recovery: OK");
}
