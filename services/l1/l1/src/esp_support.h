#ifndef ESP_SUPPORT_H
#define ESP_SUPPORT_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

bool esp_driver_ok(esp_err_t result, const char *operation);
void esp_sleep_ms(uint32_t ms);
/* После смены baud запрещаем текст ошибок в бинарном UART-потоке. */
void esp_binary_mode(void);

#endif
