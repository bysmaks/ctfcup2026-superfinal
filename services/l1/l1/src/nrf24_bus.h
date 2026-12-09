#ifndef NRF24_BUS_H
#define NRF24_BUS_H

#include <stdbool.h>
#include <stdint.h>

bool nrf_bus_ce_init(void);
bool nrf_bus_spi_open(void);
bool nrf_bus_ce_set(int high);
bool nrf_bus_transfer(const uint8_t *tx, uint8_t *rx, unsigned int length);
bool nrf_bus_read_reg(uint8_t reg, uint8_t *value);
bool nrf_bus_write_reg(uint8_t reg, uint8_t value);
bool nrf_bus_command(uint8_t cmd);
uint8_t nrf_bus_status(void);

#endif
