#include <stdio.h>
#include "esp_support.h"
#include "nrf24_bus.h"
#include "nrf24_registers.h"
#include "spi_probe.h"

bool spi_probe_run(void)
{
    if (!nrf_bus_ce_init() || !nrf_bus_spi_open())
        return false;
    esp_sleep_ms(100);
    uint8_t original;
    if (!nrf_bus_read_reg(REG_RF_CH, &original))
        return false;
    const uint8_t patterns[] = {0x2a, 0x55};
    bool ok = true;
    for (unsigned int i = 0; i < sizeof(patterns); ++i) {
        uint8_t actual;
        if (!nrf_bus_write_reg(REG_RF_CH, patterns[i]) ||
            !nrf_bus_read_reg(REG_RF_CH, &actual) || actual != patterns[i]) {
            ok = false;
            break;
        }
    }
    bool restored = nrf_bus_write_reg(REG_RF_CH, original);
    ok = ok && restored;
    puts(ok ? "SPI probe: OK; register read/write works."
            : "SPI probe: FAILED; check wiring and power.");
    return ok;
}
