#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "pcf8563.h"

typedef enum {
    APP_CLOCK_EFFECT_NONE = 0,
    APP_CLOCK_EFFECT_ANTI_POISON,
    APP_CLOCK_EFFECT_NIGHT_WALK,
    APP_CLOCK_EFFECT_SLOT_MACHINE,
} app_clock_effect_t;

typedef enum {
    APP_CLOCK_DISPLAY_NORMAL = 0,
    APP_CLOCK_DISPLAY_TEST,
    APP_CLOCK_DISPLAY_SELF_TEST,
} app_clock_display_mode_t;

esp_err_t app_clock_start(void);
void app_clock_set_output_enabled(bool enabled);
void app_clock_set_presence_enabled(bool enabled);
void app_clock_set_person_present(bool present);
void app_clock_set_effect(app_clock_effect_t effect, bool enabled);
app_clock_effect_t app_clock_get_effect(void);
void app_clock_set_test_mode(bool enabled, const uint8_t digits[4], bool colon_on);
bool app_clock_get_test_mode(uint8_t digits[4], bool *colon_on);
esp_err_t app_clock_start_self_test(void);
app_clock_display_mode_t app_clock_get_display_mode(void);
esp_err_t app_clock_get(pcf8563_datetime_t *datetime, bool *valid);
esp_err_t app_clock_set(const pcf8563_datetime_t *datetime);
