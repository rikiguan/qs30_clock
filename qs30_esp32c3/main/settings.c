#include "settings.h"

#include <string.h>

#include "nvs.h"

#define SETTINGS_NAMESPACE "qs30"
#define SETTINGS_PASSWORD_KEY "ap_pass"
#define SETTINGS_CSI_PRESENCE_KEY "csi_presence"
#define SETTINGS_DISPLAY_EFFECT_KEY "display_effect"
#define SETTINGS_EFFECT_DURATIONS_KEY "effect_dur"
#define SETTINGS_STA_SSID_KEY "sta_ssid"
#define SETTINGS_STA_PASSWORD_KEY "sta_pass"

esp_err_t settings_get_ap_password(char *password, size_t buffer_size)
{
    if (password == NULL || buffer_size == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    password[0] = '\0';

    nvs_handle_t handle;
    esp_err_t err = nvs_open(SETTINGS_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }

    size_t required_size = buffer_size;
    err = nvs_get_str(handle, SETTINGS_PASSWORD_KEY, password, &required_size);
    nvs_close(handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        password[0] = '\0';
        return ESP_OK;
    }
    return err;
}

esp_err_t settings_set_ap_password(const char *password)
{
    if (password == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    size_t length = strlen(password);
    if (length != 0 && (length < 8 || length > SETTINGS_AP_PASSWORD_MAX_BYTES)) {
        return ESP_ERR_INVALID_ARG;
    }

    nvs_handle_t handle;
    esp_err_t err = nvs_open(SETTINGS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }
    if (length == 0) {
        err = nvs_erase_key(handle, SETTINGS_PASSWORD_KEY);
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            err = ESP_OK;
        }
    } else {
        err = nvs_set_str(handle, SETTINGS_PASSWORD_KEY, password);
    }
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

esp_err_t settings_clear_ap_password(void)
{
    return settings_set_ap_password("");
}

esp_err_t settings_get_csi_presence_enabled(bool *enabled)
{
    if (enabled == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *enabled = false;

    nvs_handle_t handle;
    esp_err_t err = nvs_open(SETTINGS_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }

    uint8_t value = 0;
    err = nvs_get_u8(handle, SETTINGS_CSI_PRESENCE_KEY, &value);
    nvs_close(handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err == ESP_OK) {
        *enabled = value != 0;
    }
    return err;
}

esp_err_t settings_set_csi_presence_enabled(bool enabled)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(SETTINGS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u8(handle, SETTINGS_CSI_PRESENCE_KEY, enabled ? 1 : 0);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

esp_err_t settings_get_display_effect(uint8_t *effect, bool *enabled)
{
    if (effect == NULL || enabled == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *effect = 0;
    *enabled = false;
    nvs_handle_t handle;
    esp_err_t err = nvs_open(SETTINGS_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }
    uint8_t value = 0;
    err = nvs_get_u8(handle, SETTINGS_DISPLAY_EFFECT_KEY, &value);
    nvs_close(handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err == ESP_OK) {
        *enabled = (value & 1U) != 0;
        *effect = (uint8_t)(value >> 1);
    }
    return err;
}

esp_err_t settings_set_display_effect(uint8_t effect, bool enabled)
{
    if (effect > 3) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t handle;
    esp_err_t err = nvs_open(SETTINGS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }
    uint8_t value = (uint8_t)((effect << 1) | (enabled ? 1U : 0U));
    err = nvs_set_u8(handle, SETTINGS_DISPLAY_EFFECT_KEY, value);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

esp_err_t settings_get_effect_durations(uint16_t durations[SETTINGS_EFFECT_DURATION_COUNT])
{
    if (durations == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    /* 键不存在时保持调用方填入的默认值 */
    nvs_handle_t handle;
    esp_err_t err = nvs_open(SETTINGS_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }
    size_t required_size = SETTINGS_EFFECT_DURATION_COUNT * sizeof(uint16_t);
    err = nvs_get_blob(handle, SETTINGS_EFFECT_DURATIONS_KEY, durations, &required_size);
    nvs_close(handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err == ESP_OK && required_size != SETTINGS_EFFECT_DURATION_COUNT * sizeof(uint16_t)) {
        return ESP_ERR_INVALID_SIZE;
    }
    return err;
}

esp_err_t settings_set_effect_durations(const uint16_t durations[SETTINGS_EFFECT_DURATION_COUNT])
{
    if (durations == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t handle;
    esp_err_t err = nvs_open(SETTINGS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_blob(handle, SETTINGS_EFFECT_DURATIONS_KEY, durations,
                       SETTINGS_EFFECT_DURATION_COUNT * sizeof(uint16_t));
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

esp_err_t settings_get_sta_credentials(char *ssid, size_t ssid_buffer_size,
                                       char *password, size_t password_buffer_size)
{
    if (ssid == NULL || ssid_buffer_size == 0 || password == NULL || password_buffer_size == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    ssid[0] = '\0';
    password[0] = '\0';

    nvs_handle_t handle;
    esp_err_t err = nvs_open(SETTINGS_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }

    size_t required_size = ssid_buffer_size;
    err = nvs_get_str(handle, SETTINGS_STA_SSID_KEY, ssid, &required_size);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    }
    if (err == ESP_OK) {
        required_size = password_buffer_size;
        err = nvs_get_str(handle, SETTINGS_STA_PASSWORD_KEY, password, &required_size);
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            err = ESP_OK;
        }
    }
    nvs_close(handle);
    return err;
}

esp_err_t settings_set_sta_credentials(const char *ssid, const char *password)
{
    if (ssid == NULL || password == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    size_t ssid_length = strlen(ssid);
    size_t password_length = strlen(password);
    if (ssid_length > SETTINGS_STA_SSID_MAX_BYTES ||
        password_length > SETTINGS_STA_PASSWORD_MAX_BYTES ||
        (ssid_length == 0 && password_length != 0) ||
        (password_length != 0 && password_length < 8)) {
        return ESP_ERR_INVALID_ARG;
    }

    nvs_handle_t handle;
    esp_err_t err = nvs_open(SETTINGS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }
    if (ssid_length == 0) {
        err = nvs_erase_key(handle, SETTINGS_STA_SSID_KEY);
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            err = ESP_OK;
        }
        if (err == ESP_OK) {
            err = nvs_erase_key(handle, SETTINGS_STA_PASSWORD_KEY);
            if (err == ESP_ERR_NVS_NOT_FOUND) {
                err = ESP_OK;
            }
        }
    } else {
        err = nvs_set_str(handle, SETTINGS_STA_SSID_KEY, ssid);
        if (err == ESP_OK) {
            err = nvs_set_str(handle, SETTINGS_STA_PASSWORD_KEY, password);
        }
    }
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

esp_err_t settings_clear_sta_credentials(void)
{
    return settings_set_sta_credentials("", "");
}
