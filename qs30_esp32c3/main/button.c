#include "button.h"

#include "board_config.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "settings.h"

#define BUTTON_SAMPLE_MS 20
#define BUTTON_DEBOUNCE_SAMPLES 3
#define FACTORY_RESET_HOLD_MS 8000

static const char *TAG = "button";

static void button_task(void *argument)
{
    (void)argument;
    bool stable_pressed = false;
    bool reset_triggered = false;
    int stable_samples = 0;
    TickType_t pressed_at = 0;

    while (true) {
        bool pressed = gpio_get_level(BOARD_BUTTON_GPIO) == 0;
        if (pressed == stable_pressed) {
            stable_samples = 0;
        } else if (++stable_samples >= BUTTON_DEBOUNCE_SAMPLES) {
            stable_pressed = pressed;
            stable_samples = 0;
            if (stable_pressed) {
                pressed_at = xTaskGetTickCount();
                reset_triggered = false;
            } else {
                pressed_at = 0;
                reset_triggered = false;
            }
        }

        if (stable_pressed && !reset_triggered && pressed_at != 0 &&
            (xTaskGetTickCount() - pressed_at) >= pdMS_TO_TICKS(FACTORY_RESET_HOLD_MS)) {
            reset_triggered = true;
            ESP_LOGW(TAG, "8-second hold detected; restoring default AP name/password and rebooting");
            esp_err_t reset_err = settings_set_ap_ssid("");
            if (reset_err == ESP_OK) {
                reset_err = settings_clear_ap_password();
            }
            if (reset_err == ESP_OK) {
                vTaskDelay(pdMS_TO_TICKS(250));
                esp_restart();
            } else {
                ESP_LOGE(TAG, "failed to reset AP settings");
            }
        }
        vTaskDelay(pdMS_TO_TICKS(BUTTON_SAMPLE_MS));
    }
}

esp_err_t button_start(void)
{
    gpio_config_t config = {
        .pin_bit_mask = 1ULL << BOARD_BUTTON_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&config);
    if (err != ESP_OK) {
        return err;
    }
    return xTaskCreate(button_task, "button", 2048, NULL, 5, NULL) == pdPASS ?
           ESP_OK : ESP_ERR_NO_MEM;
}

