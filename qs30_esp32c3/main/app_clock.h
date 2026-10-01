#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "pcf8563.h"

esp_err_t app_clock_start(void);
void app_clock_set_output_enabled(bool enabled);
void app_clock_set_presence_enabled(bool enabled);
void app_clock_set_person_present(bool present);
esp_err_t app_clock_get(pcf8563_datetime_t *datetime, bool *valid);
esp_err_t app_clock_set(const pcf8563_datetime_t *datetime);
