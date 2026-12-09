idf_component_register(
    SRCS "main.c" "esp_support.c" "nrf24_bus.c" "nrf24_radio.c"
         "radio_link.c" "modem_uart.c" "turn_scheduler.c" "modem.c"
    INCLUDE_DIRS "." "../../common"
    PRIV_REQUIRES esp_driver_spi esp_driver_gpio esp_driver_uart esp_timer freertos
)
