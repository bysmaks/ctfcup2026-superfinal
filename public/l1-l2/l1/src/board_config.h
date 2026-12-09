#ifndef BOARD_CONFIG_H
#define BOARD_CONFIG_H

/* Подключение nRF24L01 к ESP32 по фактической пайке.
   Здесь номера GPIO, а не порядковые номера контактов на плате. */
#define NRF_SPI_HOST  SPI3_HOST /* Аппаратный VSPI. */
#define NRF_PIN_SCK   18
#define NRF_PIN_MOSI  23
#define NRF_PIN_MISO  19
#define NRF_PIN_CSN   5
#define NRF_PIN_CE    17
#define NRF_SPI_HZ    8000000 /* Максимум SPI для исходного nRF24L01. */


#endif
