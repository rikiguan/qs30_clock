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

/* 特效一次播放的总时长范围（毫秒） */
#define APP_CLOCK_EFFECT_DURATION_MIN_MS 100
#define APP_CLOCK_EFFECT_DURATION_MAX_MS 5000

typedef enum {
    APP_CLOCK_DISPLAY_NORMAL = 0,
    APP_CLOCK_DISPLAY_TEST,
    APP_CLOCK_DISPLAY_SELF_TEST,
    APP_CLOCK_DISPLAY_OFF,
} app_clock_display_mode_t;

esp_err_t app_clock_start(void);
void app_clock_set_output_enabled(bool enabled);
void app_clock_set_presence_enabled(bool enabled);
void app_clock_set_person_present(bool present);
void app_clock_set_effect(app_clock_effect_t effect, bool enabled);
app_clock_effect_t app_clock_get_effect(void);
bool app_clock_set_effect_duration(app_clock_effect_t effect, uint16_t duration_ms);
uint16_t app_clock_get_effect_duration(app_clock_effect_t effect);
/* 立即在辉光管上播放一次特效（预览），播完自动恢复走时显示。
 * ESP_OK 成功；ESP_ERR_INVALID_ARG 特效编号无效；
 * ESP_ERR_INVALID_STATE 当前非正常显示模式或 RTC 时间无效。 */
esp_err_t app_clock_trigger_effect(app_clock_effect_t effect);
void app_clock_set_test_mode(bool enabled, const uint8_t digits[4], bool colon_on);
bool app_clock_get_test_mode(uint8_t digits[4], bool *colon_on);
/* 关闭/点亮辉光管：关闭时数码全灭并切断高压，"恢复正常显示"退出。 */
void app_clock_set_display_off(bool enabled);
esp_err_t app_clock_start_self_test(void);
app_clock_display_mode_t app_clock_get_display_mode(void);
esp_err_t app_clock_get(pcf8563_datetime_t *datetime, bool *valid);
esp_err_t app_clock_set(const pcf8563_datetime_t *datetime);
