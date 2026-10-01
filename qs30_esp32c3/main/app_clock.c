#include "app_clock.h"

#include "display.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "settings.h"

static const char *TAG = "clock";
static bool s_rtc_initialized;
static volatile bool s_output_enabled;
static volatile bool s_presence_enabled;
static volatile bool s_person_present;
static volatile bool s_rtc_valid;
static volatile app_clock_effect_t s_effect = APP_CLOCK_EFFECT_NONE;
static volatile bool s_effect_enabled;
static volatile app_clock_display_mode_t s_display_mode = APP_CLOCK_DISPLAY_NORMAL;
static volatile bool s_test_colon;
static uint8_t s_test_digits[4];
static uint8_t s_self_test_digit;
static uint8_t s_effect_step;

static bool output_should_be_enabled(void)
{
    return s_rtc_valid && s_output_enabled &&
           (!s_presence_enabled || s_person_present);
}

static void apply_output_state(void)
{
    bool enabled = output_should_be_enabled();
    if (s_display_mode != APP_CLOCK_DISPLAY_NORMAL) {
        enabled = s_output_enabled;
    }
    display_set_high_voltage(enabled);
}

static void show_invalid_time(void)
{
    s_rtc_valid = false;
    if (s_display_mode == APP_CLOCK_DISPLAY_TEST) {
        display_set_digits(s_test_digits, s_test_colon);
        apply_output_state();
    } else if (s_display_mode == APP_CLOCK_DISPLAY_SELF_TEST) {
        const uint8_t digits[4] = { s_self_test_digit, s_self_test_digit,
                                    s_self_test_digit, s_self_test_digit };
        display_set_digits(digits, true);
        apply_output_state();
    } else {
        display_set_high_voltage(false);
        display_blank();
    }
}

static void show_datetime(const pcf8563_datetime_t *datetime)
{
    s_rtc_valid = true;
    if (s_display_mode == APP_CLOCK_DISPLAY_TEST) {
        display_set_digits(s_test_digits, s_test_colon);
    } else if (s_display_mode == APP_CLOCK_DISPLAY_SELF_TEST) {
        const uint8_t digits[4] = { s_self_test_digit, s_self_test_digit,
                                    s_self_test_digit, s_self_test_digit };
        display_set_digits(digits, true);
    } else if (!s_effect_enabled || s_effect == APP_CLOCK_EFFECT_NONE) {
        display_set_time(datetime->hour, datetime->minute, (datetime->second % 2) == 0);
    } else {
        const uint8_t clock_digits[4] = {
            (uint8_t)(datetime->hour / 10), (uint8_t)(datetime->hour % 10),
            (uint8_t)(datetime->minute / 10), (uint8_t)(datetime->minute % 10),
        };
        uint8_t effect_digits[4];
        if (s_effect == APP_CLOCK_EFFECT_ANTI_POISON) {
            for (int i = 0; i < 4; ++i) {
                effect_digits[i] = s_effect_step % 10;
            }
        } else if (s_effect == APP_CLOCK_EFFECT_NIGHT_WALK) {
            for (int i = 0; i < 4; ++i) {
                effect_digits[i] = (uint8_t)((clock_digits[i] + s_effect_step + i) % 10);
            }
        } else {
            effect_digits[0] = (uint8_t)((s_effect_step * 3U) % 10U);
            effect_digits[1] = (uint8_t)((s_effect_step * 5U + 2U) % 10U);
            effect_digits[2] = (uint8_t)((s_effect_step * 7U + 4U) % 10U);
            effect_digits[3] = (uint8_t)((s_effect_step * 9U + 6U) % 10U);
        }
        display_set_digits(effect_digits, (datetime->second % 2) == 0);
    }
    apply_output_state();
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
        if (s_display_mode == APP_CLOCK_DISPLAY_SELF_TEST) {
            if (++s_self_test_digit >= 10) {
                s_self_test_digit = 0;
                s_display_mode = APP_CLOCK_DISPLAY_NORMAL;
                ESP_LOGI(TAG, "display self-test complete");
            }
        } else if (s_effect_enabled) {
            ++s_effect_step;
        }
        vTaskDelay(pdMS_TO_TICKS(250));
    }
}

esp_err_t app_clock_start(void)
{
    uint8_t saved_effect = 0;
    bool saved_enabled = false;
    if (settings_get_display_effect(&saved_effect, &saved_enabled) == ESP_OK) {
        app_clock_set_effect((app_clock_effect_t)saved_effect, saved_enabled);
    }
    esp_err_t err = pcf8563_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "PCF8563 initialization failed: %s", esp_err_to_name(err));
        show_invalid_time();
    } else {
        s_rtc_initialized = true;
    }

    if (xTaskCreate(clock_task, "clock", 3072, NULL, 5, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return err;
}

void app_clock_set_output_enabled(bool enabled)
{
    s_output_enabled = enabled;
    apply_output_state();
}

void app_clock_set_presence_enabled(bool enabled)
{
    s_presence_enabled = enabled;
    apply_output_state();
}

void app_clock_set_person_present(bool present)
{
    s_person_present = present;
    apply_output_state();
}

void app_clock_set_effect(app_clock_effect_t effect, bool enabled)
{
    if (effect < APP_CLOCK_EFFECT_NONE || effect > APP_CLOCK_EFFECT_SLOT_MACHINE) {
        effect = APP_CLOCK_EFFECT_NONE;
        enabled = false;
    }
    s_effect = effect;
    s_effect_enabled = enabled && effect != APP_CLOCK_EFFECT_NONE;
    s_effect_step = 0;
    apply_output_state();
}

app_clock_effect_t app_clock_get_effect(void)
{
    return s_effect_enabled ? s_effect : APP_CLOCK_EFFECT_NONE;
}

void app_clock_set_test_mode(bool enabled, const uint8_t digits[4], bool colon_on)
{
    if (enabled && digits != NULL) {
        for (int i = 0; i < 4; ++i) {
            if (digits[i] > 9) {
                return;
            }
            s_test_digits[i] = digits[i];
        }
        s_test_colon = colon_on;
        s_display_mode = APP_CLOCK_DISPLAY_TEST;
        apply_output_state();
    } else if (!enabled && s_display_mode != APP_CLOCK_DISPLAY_NORMAL) {
        s_display_mode = APP_CLOCK_DISPLAY_NORMAL;
        apply_output_state();
    }
}

bool app_clock_get_test_mode(uint8_t digits[4], bool *colon_on)
{
    if (digits != NULL) {
        for (int i = 0; i < 4; ++i) {
            digits[i] = s_test_digits[i];
        }
    }
    if (colon_on != NULL) {
        *colon_on = s_test_colon;
    }
    return s_display_mode == APP_CLOCK_DISPLAY_TEST;
}

esp_err_t app_clock_start_self_test(void)
{
    s_self_test_digit = 0;
    s_display_mode = APP_CLOCK_DISPLAY_SELF_TEST;
    apply_output_state();
    return ESP_OK;
}

app_clock_display_mode_t app_clock_get_display_mode(void)
{
    return s_display_mode;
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
