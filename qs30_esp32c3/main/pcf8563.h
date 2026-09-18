#pragma once

#include <stdbool.h>
#include "esp_err.h"

typedef struct {
    int year;
    int month;
    int day;
    int weekday; /* 0 = Sunday, 6 = Saturday */
    int hour;
    int minute;
    int second;
} pcf8563_datetime_t;

esp_err_t pcf8563_init(void);
esp_err_t pcf8563_get_datetime(pcf8563_datetime_t *datetime, bool *valid);
esp_err_t pcf8563_set_datetime(const pcf8563_datetime_t *datetime);
bool pcf8563_datetime_is_valid(const pcf8563_datetime_t *datetime);

