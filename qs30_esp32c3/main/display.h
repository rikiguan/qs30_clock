#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

esp_err_t display_init(void);
void display_set_digits(const uint8_t digits[4], bool colon_on);
void display_set_time(int hour, int minute, bool colon_on);
void display_blank(void);
void display_set_high_voltage(bool enabled);
