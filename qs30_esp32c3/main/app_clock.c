#include "app_clock.h"

#include "display.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "clock";
static bool s_rtc_initialized;
static bool s_output_enabled;

static void show_invalid_time(void)
{
    display_set_high_voltage(false);
    display_blank();
}

static void show_datetime(const pcf8563_datetime_t *datetime)
{
    display_set_time(datetime->hour, datetime->minute, (datetime->second % 2) == 0);
    display_set_high_voltage(s_output_enabled);
}

static void clock_task(void *argument)
{
    (void)argument;
    bool previously_healthy = false;

    while (true) {
        pcf8563_datetime_t datetime;
        bool valid = false;
        esp_err_t err = pcf8563_get_datetime(&datetime, &valid);
        if (err == ESP_OK && valid) {
            show_datetime(&datetime);
            if (!previously_healthy) {
                ESP_LOGI(TAG, "RTC time is valid; display and high voltage enabled");
            }
            previously_healthy = true;
        } else {
            show_invalid_time();
            if (previously_healthy) {
                ESP_LOGW(TAG, "RTC unavailable or invalid: %s", esp_err_to_name(err));
            }
            previously_healthy = false;
        }
        vTaskDelay(pdMS_TO_TICKS(250));
    }
}

esp_err_t app_clock_start(void)
{
    esp_err_t err = pcf8563_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "PCF8563 initialization failed: %s", esp_err_to_name(err));
        show_invalid_time();
        return err;
    }
    s_rtc_initialized = true;

    if (xTaskCreate(clock_task, "clock", 3072, NULL, 5, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void app_clock_set_output_enabled(bool enabled)
{
    s_output_enabled = enabled;
    if (!enabled) {
        display_set_high_voltage(false);
    }
}

esp_err_t app_clock_get(pcf8563_datetime_t *datetime, bool *valid)
{
    if (!s_rtc_initialized) {
        if (valid != NULL) {
            *valid = false;
        }
        return ESP_ERR_INVALID_STATE;
    }
    return pcf8563_get_datetime(datetime, valid);
}

esp_err_t app_clock_set(const pcf8563_datetime_t *datetime)
{
    if (!s_rtc_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = pcf8563_set_datetime(datetime);
    if (err == ESP_OK) {
        show_datetime(datetime);
        ESP_LOGI(TAG, "RTC synchronized: %04d-%02d-%02d %02d:%02d:%02d",
                 datetime->year, datetime->month, datetime->day,
                 datetime->hour, datetime->minute, datetime->second);
    }
    return err;
}
