#include "app_clock.h"

#include <string.h>

#include "display.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "settings.h"

#define CLOCK_POLL_MS 250
#define DISPLAY_TASK_MS 50
#define EFFECT_FRAME_MS 100
#define SELF_TEST_FRAME_MS 350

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
static TickType_t s_self_test_frame_tick;
static pcf8563_datetime_t s_display_datetime;
static uint8_t s_clock_digits[4];
static bool s_have_clock_digits;
static uint8_t s_effect_from[4];
static uint8_t s_effect_to[4];
static bool s_effect_animation_active;
static TickType_t s_effect_frame_tick;
static uint8_t s_effect_frame;
static uint8_t s_rendered_digits[4];
static bool s_rendered_colon;
static bool s_rendered_valid;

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
    s_effect_animation_active = false;
    s_have_clock_digits = false;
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
        s_rendered_valid = false;
    }
}

static void write_digits_if_changed(const uint8_t digits[4], bool colon_on)
{
    if (!s_rendered_valid || memcmp(digits, s_rendered_digits, 4) != 0 ||
        colon_on != s_rendered_colon) {
        display_set_digits(digits, colon_on);
        memcpy(s_rendered_digits, digits, sizeof(s_rendered_digits));
        s_rendered_colon = colon_on;
        s_rendered_valid = true;
    }
}

static void update_clock_time(const pcf8563_datetime_t *datetime)
{
    uint8_t digits[4] = {
        (uint8_t)(datetime->hour / 10), (uint8_t)(datetime->hour % 10),
        (uint8_t)(datetime->minute / 10), (uint8_t)(datetime->minute % 10),
    };

    if (s_display_mode == APP_CLOCK_DISPLAY_NORMAL && s_effect_enabled &&
        s_effect != APP_CLOCK_EFFECT_NONE && s_have_clock_digits &&
        memcmp(s_clock_digits, digits, sizeof(digits)) != 0) {
        memcpy(s_effect_from, s_clock_digits, sizeof(s_effect_from));
        memcpy(s_effect_to, digits, sizeof(s_effect_to));
        s_effect_animation_active = true;
        s_effect_frame = UINT8_MAX;
        s_effect_frame_tick = xTaskGetTickCount();
    }

    memcpy(s_clock_digits, digits, sizeof(s_clock_digits));
    s_have_clock_digits = true;
    s_display_datetime = *datetime;
    s_rtc_valid = true;
}

static void render_effect_frame(TickType_t now)
{
    uint32_t elapsed_ms = (uint32_t)(now - s_effect_frame_tick) * portTICK_PERIOD_MS;
    uint8_t frame = elapsed_ms / EFFECT_FRAME_MS;
    uint8_t digits[4];
    uint8_t frame_count;

    switch (s_effect) {
    case APP_CLOCK_EFFECT_ANTI_POISON:
        frame_count = 10;
        if (frame < frame_count) {
            for (int i = 0; i < 4; ++i) digits[i] = frame;
        }
        break;
    case APP_CLOCK_EFFECT_NIGHT_WALK:
        frame_count = 4;
        if (frame < frame_count) {
            for (int i = 0; i < 4; ++i) {
                digits[i] = i <= frame ? s_effect_to[i] : s_effect_from[i];
            }
        }
        break;
    case APP_CLOCK_EFFECT_SLOT_MACHINE:
        frame_count = 6;
        if (frame < frame_count) {
            for (int i = 0; i < 4; ++i) {
                digits[i] = (uint8_t)((frame * (i * 2U + 3U) + i * 5U) % 10U);
            }
        }
        break;
    default:
        frame_count = 0;
        break;
    }

    if (frame >= frame_count) {
        s_effect_animation_active = false;
        memcpy(digits, s_clock_digits, sizeof(digits));
        write_digits_if_changed(digits, (s_display_datetime.second % 2) == 0);
    } else {
        s_effect_frame = frame;
        write_digits_if_changed(digits, (s_display_datetime.second % 2) == 0);
    }
}

static void render_display(TickType_t now)
{
    if (s_display_mode == APP_CLOCK_DISPLAY_TEST) {
        write_digits_if_changed(s_test_digits, s_test_colon);
        apply_output_state();
        return;
    }
    if (s_display_mode == APP_CLOCK_DISPLAY_SELF_TEST) {
        const uint8_t digits[4] = { s_self_test_digit, s_self_test_digit,
                                    s_self_test_digit, s_self_test_digit };
        write_digits_if_changed(digits, true);
        apply_output_state();
        return;
    }
    if (!s_rtc_valid) {
        return;
    }
    if (s_effect_animation_active) {
        uint8_t current_frame = (uint32_t)(now - s_effect_frame_tick) * portTICK_PERIOD_MS /
                                EFFECT_FRAME_MS;
        if (current_frame != s_effect_frame || s_effect_frame_tick == now) {
            render_effect_frame(now);
        }
    } else {
        write_digits_if_changed(s_clock_digits, (s_display_datetime.second % 2) == 0);
    }
    apply_output_state();
}

static void clock_task(void *argument)
{
    (void)argument;
    bool previously_healthy = false;
    TickType_t last_clock_poll = 0;

    while (true) {
        TickType_t now = xTaskGetTickCount();
        if (last_clock_poll == 0 || (now - last_clock_poll) >= pdMS_TO_TICKS(CLOCK_POLL_MS)) {
            pcf8563_datetime_t datetime;
            bool valid = false;
            esp_err_t err = pcf8563_get_datetime(&datetime, &valid);
            if (err == ESP_OK && valid) {
                update_clock_time(&datetime);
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
            last_clock_poll = now;
        }

        now = xTaskGetTickCount();
        if (s_display_mode == APP_CLOCK_DISPLAY_SELF_TEST &&
            (now - s_self_test_frame_tick) >= pdMS_TO_TICKS(SELF_TEST_FRAME_MS)) {
            s_self_test_frame_tick = now;
            if (++s_self_test_digit >= 10) {
                s_self_test_digit = 0;
                s_display_mode = APP_CLOCK_DISPLAY_NORMAL;
                s_effect_animation_active = false;
                ESP_LOGI(TAG, "display self-test complete");
            }
        }
        render_display(now);
        vTaskDelay(pdMS_TO_TICKS(DISPLAY_TASK_MS));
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
    s_effect_animation_active = false;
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
        s_effect_animation_active = false;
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
    s_self_test_frame_tick = xTaskGetTickCount();
    s_effect_animation_active = false;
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
        update_clock_time(datetime);
        ESP_LOGI(TAG, "RTC synchronized: %04d-%02d-%02d %02d:%02d:%02d",
                 datetime->year, datetime->month, datetime->day,
                 datetime->hour, datetime->minute, datetime->second);
    }
    return err;
}
