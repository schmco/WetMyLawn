#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "io.h"
#include "pwm_led.h"
#include "esp_log.h"
#include "esp_check.h"


static uint8_t s_pin_owner[SOC_GPIO_PIN_COUNT];
static const *TAG = test_app_main;


// ESP_IDF defines main elsewhere. The application is expected to be named
// app_main
extern "C" void app_main(void)
{
    if (io_init() != ESP_OK) {
        ESP_LOGE(TAG, "io_init failed, exit application");
        return;
    }

    if (pwm_led_init() != ESP_OK) {
        ESP_LOGE(TAG, "pwm_led_init failed, exit application");
        return;
    }

}