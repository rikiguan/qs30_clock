#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

/* Must be called after esp_wifi_start(). */
esp_err_t csi_presence_start(void);
esp_err_t csi_presence_set_enabled(bool enabled);
void csi_presence_set_peer_mac(const uint8_t *mac);
bool csi_presence_is_enabled(void);
bool csi_presence_is_present(void);
bool csi_presence_is_ready(void);
uint32_t csi_presence_sample_count(void);
