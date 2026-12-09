#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_support.h"

static bool binary_mode;

bool esp_driver_ok(esp_err_t result, const char *operation)
{
    if (result != ESP_OK) {
        if (!binary_mode)
            printf("ERROR: %s: %s\n", operation, esp_err_to_name(result));
        return false;
    }
    return true;
}

void esp_sleep_ms(uint32_t ms)
{
    /* Дополнительный тик гарантирует минимальную задержку при любом tick rate. */
    vTaskDelay(pdMS_TO_TICKS(ms) + 1);
}

void esp_binary_mode(void)
{
    binary_mode = true;
}
