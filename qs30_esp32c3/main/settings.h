#pragma once

#include <stddef.h>
#include "esp_err.h"

#define SETTINGS_AP_PASSWORD_MAX_BYTES 63

esp_err_t settings_get_ap_password(char *password, size_t buffer_size);
esp_err_t settings_set_ap_password(const char *password);
esp_err_t settings_clear_ap_password(void);

