#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#define SETTINGS_AP_PASSWORD_MAX_BYTES 63
#define SETTINGS_STA_SSID_MAX_BYTES 32
#define SETTINGS_STA_PASSWORD_MAX_BYTES 63
/* 特效时长按 APP_CLOCK_EFFECT_ANTI_POISON..SLOT_MACHINE 存为一组，不含 NONE */
#define SETTINGS_EFFECT_DURATION_COUNT 3

esp_err_t settings_get_ap_password(char *password, size_t buffer_size);
esp_err_t settings_set_ap_password(const char *password);
esp_err_t settings_clear_ap_password(void);
esp_err_t settings_get_csi_presence_enabled(bool *enabled);
esp_err_t settings_set_csi_presence_enabled(bool enabled);
esp_err_t settings_get_display_effect(uint8_t *effect, bool *enabled);
esp_err_t settings_set_display_effect(uint8_t effect, bool enabled);
esp_err_t settings_get_effect_durations(uint16_t durations[SETTINGS_EFFECT_DURATION_COUNT]);
esp_err_t settings_set_effect_durations(const uint16_t durations[SETTINGS_EFFECT_DURATION_COUNT]);
esp_err_t settings_get_sta_credentials(char *ssid, size_t ssid_buffer_size,
                                       char *password, size_t password_buffer_size);
esp_err_t settings_set_sta_credentials(const char *ssid, const char *password);
esp_err_t settings_clear_sta_credentials(void);
