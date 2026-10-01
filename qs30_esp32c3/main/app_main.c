#include "app_clock.h"
#include "button.h"
#include "display.h"
#include "esp_log.h"
#include "esp_err.h"
#include "driver/gpio.h"
#include "board_config.h"
#include "nvs_flash.h"
#include "network_portal.h"

static const char *TAG = "main";

void app_main(void)
{
    ESP_LOGI(TAG, "QS30 clock firmware starting");
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    gpio_set_level(BOARD_STATUS_LED_GPIO, BOARD_STATUS_LED_OFF_LEVEL);
    gpio_config_t led_config = {
        .pin_bit_mask = 1ULL << BOARD_STATUS_LED_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&led_config));
    gpio_set_level(BOARD_STATUS_LED_GPIO, BOARD_STATUS_LED_OFF_LEVEL);

    /* display_init() makes HV inactive before any 595 update or RTC access. */
    ESP_ERROR_CHECK(display_init());
    app_clock_set_output_enabled(false);
    err = app_clock_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "clock service did not start: %s", esp_err_to_name(err));
    }

    err = button_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "button service did not start: %s", esp_err_to_name(err));
    }

    err = network_portal_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "network portal did not start: %s", esp_err_to_name(err));
    } else {
        gpio_set_level(BOARD_STATUS_LED_GPIO, BOARD_STATUS_LED_ON_LEVEL);
        ESP_LOGI(TAG, "status LED on; AP portal ready");
    }
}
