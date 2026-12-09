#include <stdio.h>
#include <string.h>
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_support.h"
#include "nrf24_bus.h"
#include "nrf24_radio.h"
#include "nrf24_registers.h"

#define RADIO_BURST 12 /* Сохранённая длина серии исходного драйвера. */
static struct nrf24_diagnostics diagnostics;

const struct nrf24_diagnostics *nrf24_diagnostics(void)
{
    return &diagnostics;
}

bool nrf24_debug_registers(uint8_t *config, uint8_t *feature, uint8_t *dynpd)
{
    return nrf_bus_read_reg(REG_CONFIG, config) &&
           nrf_bus_read_reg(REG_FEATURE, feature) && nrf_bus_read_reg(REG_DYNPD, dynpd);
}

static bool check_reg(uint8_t reg, uint8_t expected)
{
    uint8_t actual;
    if (!nrf_bus_read_reg(reg, &actual))
        return false;
    if (actual != expected) {
        printf("ERROR: register 0x%02X: expected 0x%02X, got 0x%02X\n"
               "Check power, GPIO macros, CSN, MOSI, MISO and SCK.\n",
               reg, expected, actual);
        return false;
    }
    printf("OK: register 0x%02X = 0x%02X\n", reg, actual);
    return true;
}

static bool write_checked(uint8_t reg, uint8_t value)
{
    return nrf_bus_write_reg(reg, value) && check_reg(reg, value);
}

bool nrf24_init(void)
{
    puts("L1: nRF24L01 initialization");
    if (!nrf_bus_ce_init() || !nrf_bus_spi_open())
        return false;
    esp_sleep_ms(100); /* Запас на включение питания модуля. */

    const struct {
        uint8_t reg;
        uint8_t value;
    } config[] = {
        { REG_CONFIG,     0x0c }, /* PWR_UP=0, CRC включён, 2 байта. */
        { REG_RF_CH,      42   }, /* Два разных значения проверяют SPI. */
        { REG_RF_CH,      85   },
        { REG_EN_AA,      0x01 }, /* Auto ACK на pipe 0. */
        { REG_EN_RXADDR,  0x01 },
        { REG_SETUP_AW,   0x03 }, /* Адрес длиной 5 байт. */
        { REG_SETUP_RETR, RADIO_RETRY_SETUP },
        { REG_RF_CH,      RADIO_CHANNEL },
        { REG_RF_SETUP,   0x0e }, /* 2 Мбит/с, 0 dBm. */
        { REG_RX_PW_P0,   RADIO_FRAME_SIZE },
    };
    for (unsigned int i = 0; i < sizeof(config) / sizeof(config[0]); ++i) {
        if (!write_checked(config[i].reg, config[i].value))
            return false;
    }

    if (!nrf_bus_command(CMD_FLUSH_TX) || !nrf_bus_command(CMD_FLUSH_RX) ||
        !nrf_bus_write_reg(REG_STATUS, 0x70)) /* Сброс IRQ записью единиц. */
        return false;

    uint8_t tx[6];
    uint8_t rx[6];
    const uint8_t address_regs[] = { REG_TX_ADDR, REG_RX_ADDR_P0 };
    for (unsigned int i = 0; i < sizeof(address_regs); ++i) {
        tx[0] = CMD_W_REGISTER | address_regs[i];
        memcpy(tx + 1, RADIO_ADDRESS, sizeof(RADIO_ADDRESS));
        if (!nrf_bus_transfer(tx, rx, sizeof(tx)))
            return false;
        tx[0] = address_regs[i];
        memset(tx + 1, 0xff, sizeof(RADIO_ADDRESS));
        if (!nrf_bus_transfer(tx, rx, sizeof(tx)) || memcmp(rx + 1, RADIO_ADDRESS, sizeof(RADIO_ADDRESS))) {
            puts("ERROR: radio address readback failed");
            return false;
        }
    }

    if (!write_checked(REG_CONFIG, 0x0e)) /* PWR_UP=1, CE=0: standby-I. */
        return false;
    esp_sleep_ms(5); /* Запас относительно 1.5 мс запуска кварца. */
    if (!check_reg(REG_CONFIG, 0x0e) ||
        !check_reg(REG_STATUS, 0x0e) ||
        !check_reg(REG_FIFO_STATUS, 0x11)) /* Оба FIFO пусты. */
        return false;

    puts("OK: nRF24L01 initialized; register checks passed. Done.");
    return true;
}

bool nrf24_enter_rx(void)
{
    if (!nrf_bus_ce_set(0) ||
        !nrf_bus_write_reg(REG_CONFIG, 0x0f) ||
        !nrf_bus_ce_set(1))
        return false;
    esp_rom_delay_us(150);
    return true;
}

int nrf24_read_frame(uint8_t frame[RADIO_FRAME_SIZE])
{
    uint8_t fifo;
    if (!nrf_bus_read_reg(REG_FIFO_STATUS, &fifo) || (fifo & 3) == 3)
        return -1;
    if (fifo & 2)
        ++diagnostics.rx_full;
    if (fifo & 1) {
        if ((nrf_bus_status() & 0x40) && !nrf_bus_write_reg(REG_STATUS, 0x40))
            return -1;
        return 0;
    }
    uint8_t tx[RADIO_FRAME_SIZE + 1], rx[sizeof(tx)];
    memset(tx, 0xff, sizeof(tx));
    tx[0] = CMD_R_RX_PAYLOAD;
    if (!nrf_bus_transfer(tx, rx, sizeof(tx)))
        return -1;
    memcpy(frame, rx + 1, RADIO_FRAME_SIZE);
    return 1;
}


static bool queue_frame(nrf24_frame_source source, const void *context, uint8_t index)
{
    uint8_t tx[RADIO_FRAME_SIZE + 1] = { CMD_W_TX_PAYLOAD };
    uint8_t rx[sizeof(tx)];
    if (!source(context, index, tx + 1))
        return false;
    return nrf_bus_transfer(tx, rx, sizeof(tx));
}

/* FIFO вмещает три кадра. Поддерживаем его заполненным при CE=1,
   а не ждём TX_DS и не делаем новый импульс CE для каждого фрагмента. */
bool nrf24_send_frames(unsigned int fragments, nrf24_frame_source source,
                       const void *context, uint16_t *completed)
{
    *completed = 0;
    enum { OTHER, MAX_RT, TIMEOUT } error = OTHER;
    if (!nrf_bus_ce_set(0) || !nrf_bus_write_reg(REG_CONFIG, 0x0e))
        goto failed;
    for (unsigned int first = 0; first < fragments; first += RADIO_BURST) {
        unsigned int end = first + RADIO_BURST;
        if (end > fragments)
            end = fragments;
        if (!nrf_bus_write_reg(REG_STATUS, 0x30))
            goto failed;
        unsigned int queued = first;
        while (queued < end && queued < first + 3) {
            if (!queue_frame(source, context, (uint8_t)queued++))
                goto failed;
        }
        int64_t deadline = esp_timer_get_time() + RADIO_TX_TIMEOUT_US;
        if (!nrf_bus_ce_set(1))
            goto failed;
        for (;;) {
            uint8_t fifo;
            if (esp_timer_get_time() >= deadline) {
                error = TIMEOUT;
                goto failed;
            }
            if (!nrf_bus_read_reg(REG_FIFO_STATUS, &fifo) || (fifo & 0x30) == 0x30)
                goto failed;
            if (nrf_bus_status() & 0x10) {
                error = MAX_RT;
                goto failed;
            }
            if (queued < end && !(fifo & 0x20)) {
                if (!queue_frame(source, context, (uint8_t)queued++))
                    goto failed;
            } else if (queued == end && (fifo & 0x10)) {
                break;
            }
        }
        if (!nrf_bus_ce_set(0))
            goto failed;
        uint8_t status;
        if (!nrf_bus_read_reg(REG_STATUS, &status))
            goto failed;
        if (status & 0x10) {
            error = MAX_RT;
            goto failed;
        }
        if ((status & 0x80) || !(status & 0x20))
            goto failed;
        *completed = (uint16_t)end;
        esp_rom_delay_us(5); /* Standby-I между короткими сериями TX. */
    }
    if (nrf24_enter_rx())
        return true;
    ++diagnostics.other;
    diagnostics.last_status = nrf_bus_status();
    return false;

failed:
    diagnostics.last_status = nrf_bus_status();
    if (error == MAX_RT)
        ++diagnostics.max_rt;
    else if (error == TIMEOUT)
        ++diagnostics.timeouts;
    else
        ++diagnostics.other;
    nrf_bus_ce_set(0);
    nrf_bus_command(CMD_FLUSH_TX);
    nrf_bus_write_reg(REG_STATUS, 0x30);
    nrf24_enter_rx();
    return false;
}
