#include "settings.h"

#include <string.h>

#include "nvs.h"

#define SETTINGS_NAMESPACE "qs30"
#define SETTINGS_PASSWORD_KEY "ap_pass"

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

