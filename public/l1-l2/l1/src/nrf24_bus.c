#include <stdio.h>
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "board_config.h"
#include "esp_support.h"
#include "link_config.h"
#include "nrf24_bus.h"
#include "nrf24_registers.h"

static spi_device_handle_t radio;
static uint8_t last_radio_status;

bool nrf_bus_ce_init(void)
{
    if (!esp_driver_ok(gpio_set_level(NRF_PIN_CE, 0), "CE level"))
        return false;

    gpio_config_t config = {
        .pin_bit_mask = 1ULL << NRF_PIN_CE,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    if (!esp_driver_ok(gpio_config(&config), "CE output"))
        return false;

    printf("OK: CE = LOW (GPIO%d)\n", NRF_PIN_CE);
    return true;
}

bool nrf_bus_spi_open(void)
{
    spi_bus_config_t bus = {
        .mosi_io_num = NRF_PIN_MOSI,
        .miso_io_num = NRF_PIN_MISO,
        .sclk_io_num = NRF_PIN_SCK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = RADIO_FRAME_SIZE + 1,
    };
    spi_device_interface_config_t device = {
        .clock_speed_hz = NRF_SPI_HZ,
        .mode = 0, /* CPOL=0, CPHA=0; MSB first, CSN active low. */
        .spics_io_num = NRF_PIN_CSN,
        .queue_size = 1,
    };

    if (!esp_driver_ok(spi_bus_initialize(NRF_SPI_HOST, &bus, SPI_DMA_DISABLED),
                   "SPI bus initialize"))
        return false;
    return esp_driver_ok(spi_bus_add_device(NRF_SPI_HOST, &device, &radio),
                     "SPI add device");
}

bool nrf_bus_transfer(const uint8_t *tx, uint8_t *rx, unsigned int length)
{
    /* Одна транзакция: аппаратный SPI держит CSN=0 на команде и данных. */
    spi_transaction_t transaction = {
        .length = length * 8,
        .tx_buffer = tx,
        .rx_buffer = rx,
    };
    if (!esp_driver_ok(spi_device_polling_transmit(radio, &transaction), "SPI transfer"))
        return false;
    last_radio_status = rx[0];
    return !(last_radio_status & 0x80);
}

bool nrf_bus_read_reg(uint8_t reg, uint8_t *value)
{
    uint8_t tx[] = { reg, 0xff }; /* R_REGISTER = 0x00 | reg. */
    uint8_t rx[2];
    if (!nrf_bus_transfer(tx, rx, sizeof(tx)))
        return false;
    *value = rx[1]; /* rx[0] — STATUS, rx[1] — значение регистра. */
    return true;
}

bool nrf_bus_write_reg(uint8_t reg, uint8_t value)
{
    uint8_t tx[] = { CMD_W_REGISTER | reg, value };
    uint8_t rx[2];
    return nrf_bus_transfer(tx, rx, sizeof(tx));
}


bool nrf_bus_command(uint8_t cmd)
{
    uint8_t status;
    return nrf_bus_transfer(&cmd, &status, 1);
}


bool nrf_bus_ce_set(int high)
{
    return esp_driver_ok(gpio_set_level(NRF_PIN_CE, high), high ? "CE high" : "CE low");
}

uint8_t nrf_bus_status(void)
{
    return last_radio_status;
}
