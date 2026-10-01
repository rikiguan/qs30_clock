#include "csi_presence.h"

#include <stdlib.h>
#include <string.h>

#include "app_clock.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "settings.h"

#define CSI_MAX_SUBCARRIERS 64
#define CSI_NORMALIZATION_SCALE 1000U
#define CSI_CALIBRATION_SAMPLES 30U
#define CSI_ACTIVITY_THRESHOLD 120U
#define CSI_BASELINE_UPDATE_THRESHOLD 60U
#define CSI_ACTIVITY_SAMPLES 3U
#define CSI_PRESENCE_HOLD_MS 30000U
#define CSI_SAMPLE_TIMEOUT_MS 5000U

static const char *TAG = "csi";

static volatile bool s_started;
static volatile bool s_enabled;
static volatile bool s_present;
static volatile bool s_calibrated;
static volatile uint16_t s_calibration_samples;
static volatile uint32_t s_sample_count;
static volatile TickType_t s_last_sample_tick;
static volatile TickType_t s_last_activity_tick;
static volatile uint16_t s_last_metric;
static volatile bool s_peer_valid;
static uint8_t s_peer_mac[6];
static uint16_t s_baseline[CSI_MAX_SUBCARRIERS];
static size_t s_baseline_count;
static uint16_t s_high_metric_samples;

static void reset_measurement(void)
{
    memset(s_baseline, 0, sizeof(s_baseline));
    s_calibrated = false;
    s_calibration_samples = 0;
    s_last_sample_tick = 0;
    s_last_activity_tick = 0;
    s_last_metric = 0;
    s_baseline_count = 0;
    s_high_metric_samples = 0;
}

static void set_present(bool present)
{
    if (s_present == present) {
        return;
    }
    s_present = present;
    app_clock_set_person_present(present);
    ESP_LOGI(TAG, "presence: %s", present ? "person detected" : "no person");
}

static void csi_rx_callback(void *context, wifi_csi_info_t *data)
{
    (void)context;
    if (!s_enabled || !s_peer_valid || data == NULL || data->buf == NULL) {
        return;
    }
    if (memcmp(data->mac, s_peer_mac, sizeof(s_peer_mac)) != 0 &&
        memcmp(data->dmac, s_peer_mac, sizeof(s_peer_mac)) != 0) {
        return;
    }

    size_t offset = data->first_word_invalid ? 4U : 0U;
    if (data->len <= offset + 1U) {
        return;
    }

    size_t pair_count = (data->len - offset) / 2U;
    if (pair_count > CSI_MAX_SUBCARRIERS) {
        pair_count = CSI_MAX_SUBCARRIERS;
    }

    uint16_t amplitudes[CSI_MAX_SUBCARRIERS];
    uint32_t amplitude_sum = 0;
    for (size_t i = 0; i < pair_count; ++i) {
        int real = data->buf[offset + i * 2U];
        int imag = data->buf[offset + i * 2U + 1U];
        uint16_t amplitude = (uint16_t)(abs(real) + abs(imag));
        amplitudes[i] = amplitude;
        amplitude_sum += amplitude;
    }
    if (pair_count == 0 || amplitude_sum == 0) {
        return;
    }

    const uint32_t mean = amplitude_sum / pair_count;
    uint16_t normalized[CSI_MAX_SUBCARRIERS];
    for (size_t i = 0; i < pair_count; ++i) {
        normalized[i] = (uint16_t)((amplitudes[i] * CSI_NORMALIZATION_SCALE + mean / 2U) / mean);
    }

    if (s_baseline_count == 0) {
        s_baseline_count = pair_count;
    }
    size_t sample_count = pair_count < s_baseline_count ? pair_count : s_baseline_count;

    TickType_t now = xTaskGetTickCount();
    s_last_sample_tick = now;
    ++s_sample_count;

    if (!s_calibrated) {
        if (s_calibration_samples == 0) {
            memcpy(s_baseline, normalized, sample_count * sizeof(normalized[0]));
        } else {
            for (size_t i = 0; i < sample_count; ++i) {
                s_baseline[i] = (uint16_t)((s_baseline[i] * 3U + normalized[i]) / 4U);
            }
        }
        ++s_calibration_samples;
        if (s_calibration_samples >= CSI_CALIBRATION_SAMPLES) {
            s_calibrated = true;
            ESP_LOGI(TAG, "CSI baseline calibrated");
        }
        return;
    }

    uint32_t difference_sum = 0;
    for (size_t i = 0; i < sample_count; ++i) {
        difference_sum += (uint32_t)abs((int)normalized[i] - (int)s_baseline[i]);
    }
    uint16_t metric = (uint16_t)(difference_sum / sample_count);
    s_last_metric = metric;

    if (!s_present && metric < CSI_BASELINE_UPDATE_THRESHOLD) {
        for (size_t i = 0; i < sample_count; ++i) {
            s_baseline[i] = (uint16_t)((s_baseline[i] * 63U + normalized[i]) / 64U);
        }
    }

    if (metric >= CSI_ACTIVITY_THRESHOLD) {
        s_last_activity_tick = now;
        if (++s_high_metric_samples >= CSI_ACTIVITY_SAMPLES) {
            set_present(true);
        }
    } else {
        s_high_metric_samples = 0;
        if (s_present &&
            (now - s_last_activity_tick) >= pdMS_TO_TICKS(CSI_PRESENCE_HOLD_MS)) {
            set_present(false);
        }
    }
}

static void presence_task(void *argument)
{
    (void)argument;
    while (true) {
        if (s_enabled && s_last_sample_tick != 0) {
            TickType_t now = xTaskGetTickCount();
            if ((now - s_last_sample_tick) >= pdMS_TO_TICKS(CSI_SAMPLE_TIMEOUT_MS)) {
                reset_measurement();
                set_present(false);
            } else if (s_present && s_last_activity_tick != 0 &&
                       (now - s_last_activity_tick) >= pdMS_TO_TICKS(CSI_PRESENCE_HOLD_MS)) {
                set_present(false);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

esp_err_t csi_presence_start(void)
{
    if (s_started) {
        return ESP_OK;
    }

    esp_err_t err = esp_wifi_set_csi_rx_cb(csi_rx_callback, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "register CSI callback failed: %s", esp_err_to_name(err));
        return err;
    }
    reset_measurement();
    s_sample_count = 0;
    s_present = false;

    if (xTaskCreate(presence_task, "csi_presence", 3072, NULL, 4, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    s_started = true;

    bool enabled = false;
    err = settings_get_csi_presence_enabled(&enabled);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "could not read CSI setting: %s; keeping it disabled", esp_err_to_name(err));
        enabled = false;
    }
    if (enabled) {
        err = csi_presence_set_enabled(true);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "could not enable CSI: %s", esp_err_to_name(err));
        }
    }
    return ESP_OK;
}

esp_err_t csi_presence_set_enabled(bool enabled)
{
    if (!s_started) {
        return ESP_ERR_INVALID_STATE;
    }
    if (enabled == s_enabled) {
        return ESP_OK;
    }

    if (enabled) {
        wifi_promiscuous_filter_t filter = {
            .filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA,
        };
        esp_err_t err = esp_wifi_set_promiscuous_filter(&filter);
        if (err == ESP_OK) {
            err = esp_wifi_set_promiscuous(true);
        }
        if (err == ESP_OK) {
            wifi_csi_config_t config = {
                .lltf_en = true,
                .htltf_en = true,
                .stbc_htltf2_en = true,
                .ltf_merge_en = true,
                .channel_filter_en = false,
                .manu_scale = false,
                .shift = 0,
                .dump_ack_en = false,
            };
            err = esp_wifi_set_csi_config(&config);
        }
        if (err == ESP_OK) {
            err = esp_wifi_set_csi(true);
        }
        if (err != ESP_OK) {
            esp_wifi_set_csi(false);
            esp_wifi_set_promiscuous(false);
            return err;
        }
        reset_measurement();
        s_sample_count = 0;
        s_present = false;
        s_enabled = true;
        app_clock_set_presence_enabled(true);
        ESP_LOGI(TAG, "CSI presence detection enabled");
        return ESP_OK;
    }

    esp_err_t err = esp_wifi_set_csi(false);
    esp_err_t promiscuous_err = esp_wifi_set_promiscuous(false);
    if (err == ESP_OK) {
        err = promiscuous_err;
    }
    s_enabled = false;
    reset_measurement();
    s_present = false;
    app_clock_set_presence_enabled(false);
    app_clock_set_person_present(false);
    ESP_LOGI(TAG, "CSI presence detection disabled");
    return err;
}

void csi_presence_set_peer_mac(const uint8_t *mac)
{
    s_peer_valid = false;
    if (mac != NULL) {
        memcpy(s_peer_mac, mac, sizeof(s_peer_mac));
        s_peer_valid = true;
    }
    reset_measurement();
    set_present(false);
}

bool csi_presence_is_enabled(void)
{
    return s_enabled;
}

bool csi_presence_is_present(void)
{
    return s_present;
}

bool csi_presence_is_ready(void)
{
    return s_enabled && s_peer_valid && s_calibrated && s_last_sample_tick != 0 &&
           (xTaskGetTickCount() - s_last_sample_tick) < pdMS_TO_TICKS(CSI_SAMPLE_TIMEOUT_MS);
}

uint32_t csi_presence_sample_count(void)
{
    return s_sample_count;
}
