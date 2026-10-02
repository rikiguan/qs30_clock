#include "app_clock.h"

#include <string.h>

#include "display.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "settings.h"

#define CLOCK_POLL_MS 250
#define DISPLAY_TASK_MS 50
/* 特效动画播放期间加快渲染节拍，让最短时长下每帧都能点亮 */
#define EFFECT_ANIM_TASK_MS 10
#define SELF_TEST_FRAME_MS 350

static const char *TAG = "clock";
static bool s_rtc_initialized;
static volatile bool s_output_enabled;
static volatile bool s_presence_enabled;
static volatile bool s_person_present;
static volatile bool s_rtc_valid;
static volatile app_clock_effect_t s_effect = APP_CLOCK_EFFECT_NONE;
static volatile bool s_effect_enabled;
static volatile app_clock_effect_t s_effect_active;
static uint16_t s_effect_durations[APP_CLOCK_EFFECT_SLOT_MACHINE + 1] = {
    0, 1000, 400, 600
};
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

static uint8_t effect_frame_count(app_clock_effect_t effect)
{
    switch (effect) {
    case APP_CLOCK_EFFECT_ANTI_POISON:
        return 10;
    case APP_CLOCK_EFFECT_NIGHT_WALK:
        return 4;
    case APP_CLOCK_EFFECT_SLOT_MACHINE:
        return 6;
    default:
        return 0;
    }
}

static uint32_t effect_frame_ms(app_clock_effect_t effect)
{
    uint8_t frames = effect_frame_count(effect);
    if (frames == 0) {
        return 1;
    }
    uint32_t frame_ms = s_effect_durations[effect] / frames;
    return frame_ms > 0 ? frame_ms : 1;
}

static bool start_effect_animation(app_clock_effect_t effect, const uint8_t to_digits[4])
{
    if (effect < APP_CLOCK_EFFECT_ANTI_POISON || effect > APP_CLOCK_EFFECT_SLOT_MACHINE) {
        return false;
    }
    if (s_display_mode != APP_CLOCK_DISPLAY_NORMAL || !s_rtc_valid || !s_have_clock_digits) {
        return false;
    }
    memcpy(s_effect_from, s_clock_digits, sizeof(s_effect_from));
    memcpy(s_effect_to, to_digits, sizeof(s_effect_to));
    s_effect_active = effect;
    s_effect_animation_active = true;
    s_effect_frame = UINT8_MAX;
    s_effect_frame_tick = xTaskGetTickCount();
    return true;
}

static void apply_output_state(void)
{
    bool enabled = output_should_be_enabled();
    if (s_display_mode == APP_CLOCK_DISPLAY_OFF) {
        enabled = false;
    } else if (s_display_mode != APP_CLOCK_DISPLAY_NORMAL) {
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
        start_effect_animation(s_effect, digits);
    }

    memcpy(s_clock_digits, digits, sizeof(s_clock_digits));
    s_have_clock_digits = true;
    s_display_datetime = *datetime;
    s_rtc_valid = true;
}

static void render_effect_frame(TickType_t now)
{
    uint32_t frame_ms = effect_frame_ms(s_effect_active);
    uint8_t frame_count = effect_frame_count(s_effect_active);
    uint8_t frame = (uint8_t)((uint32_t)(now - s_effect_frame_tick) * portTICK_PERIOD_MS /
                              frame_ms);
    uint8_t digits[4];

    switch (s_effect_active) {
    case APP_CLOCK_EFFECT_ANTI_POISON:
        if (frame < frame_count) {
            for (int i = 0; i < 4; ++i) digits[i] = frame;
        }
        break;
    case APP_CLOCK_EFFECT_NIGHT_WALK:
        if (frame < frame_count) {
            for (int i = 0; i < 4; ++i) {
                digits[i] = i <= frame ? s_effect_to[i] : s_effect_from[i];
            }
        }
        break;
    case APP_CLOCK_EFFECT_SLOT_MACHINE:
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
    if (s_display_mode == APP_CLOCK_DISPLAY_OFF) {
        return; /* stay blank; HV is forced off on entry */
    }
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
        uint32_t frame_ms = effect_frame_ms(s_effect_active);
        uint8_t current_frame = (uint8_t)((uint32_t)(now - s_effect_frame_tick) *
                                          portTICK_PERIOD_MS / frame_ms);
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
        vTaskDelay(pdMS_TO_TICKS(s_effect_animation_active ? EFFECT_ANIM_TASK_MS
                                                           : DISPLAY_TASK_MS));
    }
}

esp_err_t app_clock_start(void)
{
    uint8_t saved_effect = 0;
    bool saved_enabled = false;
    if (settings_get_display_effect(&saved_effect, &saved_enabled) == ESP_OK) {
        app_clock_set_effect((app_clock_effect_t)saved_effect, saved_enabled);
    }
    uint16_t saved_durations[SETTINGS_EFFECT_DURATION_COUNT] = { 0 };
    if (settings_get_effect_durations(saved_durations) == ESP_OK) {
        for (int i = 0; i < SETTINGS_EFFECT_DURATION_COUNT; ++i) {
            uint16_t duration = saved_durations[i];
            if (duration >= APP_CLOCK_EFFECT_DURATION_MIN_MS &&
                duration <= APP_CLOCK_EFFECT_DURATION_MAX_MS) {
                s_effect_durations[i + 1] = duration;
            }
        }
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

bool app_clock_set_effect_duration(app_clock_effect_t effect, uint16_t duration_ms)
{
    if (effect < APP_CLOCK_EFFECT_ANTI_POISON || effect > APP_CLOCK_EFFECT_SLOT_MACHINE ||
        duration_ms < APP_CLOCK_EFFECT_DURATION_MIN_MS ||
        duration_ms > APP_CLOCK_EFFECT_DURATION_MAX_MS) {
        return false;
    }
    s_effect_durations[effect] = duration_ms;
    return true;
}

uint16_t app_clock_get_effect_duration(app_clock_effect_t effect)
{
    if (effect < APP_CLOCK_EFFECT_ANTI_POISON || effect > APP_CLOCK_EFFECT_SLOT_MACHINE) {
        return 0;
    }
    return s_effect_durations[effect];
}

esp_err_t app_clock_trigger_effect(app_clock_effect_t effect)
{
    if (effect < APP_CLOCK_EFFECT_ANTI_POISON || effect > APP_CLOCK_EFFECT_SLOT_MACHINE) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_display_mode != APP_CLOCK_DISPLAY_NORMAL || !s_rtc_valid || !s_have_clock_digits) {
        return ESP_ERR_INVALID_STATE;
    }
    /* 预览目标取每位数字 +5，保证逐位漫游里有可见变化；播完仍写回真实走时 */
    uint8_t to_digits[4];
    for (int i = 0; i < 4; ++i) {
        to_digits[i] = (uint8_t)((s_clock_digits[i] + 5) % 10);
    }
    start_effect_animation(effect, to_digits);
    return ESP_OK;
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

void app_clock_set_display_off(bool enabled)
{
    if (enabled && s_display_mode != APP_CLOCK_DISPLAY_OFF) {
        s_effect_animation_active = false;
        s_display_mode = APP_CLOCK_DISPLAY_OFF;
        display_set_high_voltage(false);
        display_blank();
        /* 下次恢复正常显示时强制重写数字，否则同样的分钟数不会点亮 */
        s_rendered_valid = false;
    } else if (!enabled && s_display_mode == APP_CLOCK_DISPLAY_OFF) {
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
