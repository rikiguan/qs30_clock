#include "csi_presence.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include "app_clock.h"
#include "esp_mac.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "settings.h"

#define CSI_MAX_SUBCARRIERS 64
#define CSI_NORMALIZATION_SCALE 1000U
#define CSI_CALIBRATION_SAMPLES 30U
#define CSI_ACTIVITY_THRESHOLD 100U
#define CSI_CLEAR_THRESHOLD 35U
#define CSI_ACTIVITY_SAMPLES 5U
#define CSI_PRESENCE_HOLD_MS 8000U
#define CSI_SAMPLE_TIMEOUT_MS 5000U
#define CSI_FILTER_SHIFT 2U
#define CSI_BASELINE_UPDATE_SHIFT 5U
#define CSI_CALIBRATION_WARMUP_MS 3000U
#define CSI_DEBUG_SAMPLE_INTERVAL_MS 1000U
#define CSI_DEBUG_STATUS_INTERVAL_MS 5000U
#define CSI_DEBUG_FILTER_INTERVAL_MS 2000U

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
static volatile uint16_t s_last_raw_mean;
static volatile uint16_t s_last_profile_metric;
static volatile uint16_t s_last_level_metric;
static volatile uint16_t s_last_pair_count;
static volatile uint16_t s_last_filtered_mean;
static volatile int8_t s_last_rssi;
static volatile bool s_peer_valid;
static uint8_t s_peer_mac[6];
static uint16_t s_baseline[CSI_MAX_SUBCARRIERS];
static uint16_t s_filtered[CSI_MAX_SUBCARRIERS];
static uint16_t s_baseline_mean;
static size_t s_baseline_count;
static uint16_t s_high_metric_samples;
static TickType_t s_calibration_complete_tick;
static volatile uint32_t s_callback_count;
static volatile uint32_t s_peer_match_count;
static volatile uint32_t s_peer_mismatch_count;
static volatile uint32_t s_invalid_frame_count;
static volatile TickType_t s_last_sample_log_tick;
static volatile TickType_t s_last_status_log_tick;
static volatile TickType_t s_last_filter_log_tick;

static void reset_measurement(void)
{
    memset(s_baseline, 0, sizeof(s_baseline));
    memset(s_filtered, 0, sizeof(s_filtered));
    s_calibrated = false;
    s_calibration_samples = 0;
    s_last_sample_tick = 0;
    s_last_activity_tick = 0;
    s_last_metric = 0;
    s_last_raw_mean = 0;
    s_last_profile_metric = 0;
    s_last_level_metric = 0;
    s_last_pair_count = 0;
    s_last_filtered_mean = 0;
    s_last_rssi = 0;
    s_baseline_mean = 0;
    s_baseline_count = 0;
    s_high_metric_samples = 0;
    s_calibration_complete_tick = 0;
    s_last_sample_log_tick = 0;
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
    if (!s_enabled || data == NULL || data->buf == NULL) {
        return;
    }
    ++s_callback_count;
    if (!s_peer_valid) {
        return;
    }
    if (memcmp(data->mac, s_peer_mac, sizeof(s_peer_mac)) != 0 &&
        memcmp(data->dmac, s_peer_mac, sizeof(s_peer_mac)) != 0) {
        ++s_peer_mismatch_count;
        TickType_t filter_now = xTaskGetTickCount();
        if (s_last_filter_log_tick == 0 ||
            (filter_now - s_last_filter_log_tick) >=
                pdMS_TO_TICKS(CSI_DEBUG_FILTER_INTERVAL_MS)) {
            s_last_filter_log_tick = filter_now;
            ESP_LOGI(TAG, "CSI filtered: src=" MACSTR " dst=" MACSTR
                     " peer=" MACSTR " callbacks=%" PRIu32 " matched=%" PRIu32
                     " mismatch=%" PRIu32,
                     MAC2STR(data->mac), MAC2STR(data->dmac), MAC2STR(s_peer_mac),
                     s_callback_count, s_peer_match_count, s_peer_mismatch_count);
        }
        return;
    }
    ++s_peer_match_count;

    size_t offset = data->first_word_invalid ? 4U : 0U;
    if (data->len <= offset + 1U) {
        ++s_invalid_frame_count;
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
        ++s_invalid_frame_count;
        return;
    }

    const uint32_t mean = amplitude_sum / pair_count;
    s_last_raw_mean = (uint16_t)mean;
    s_last_pair_count = (uint16_t)pair_count;
    s_last_rssi = data->rx_ctrl.rssi;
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
            memcpy(s_filtered, normalized, sample_count * sizeof(normalized[0]));
            s_baseline_mean = (uint16_t)mean;
            s_last_filtered_mean = (uint16_t)mean;
        } else {
            uint32_t calibration_count = (uint32_t)s_calibration_samples + 1U;
            for (size_t i = 0; i < sample_count; ++i) {
                s_filtered[i] = (uint16_t)((s_filtered[i] * ((1U << CSI_FILTER_SHIFT) - 1U) +
                                            normalized[i] + (1U << (CSI_FILTER_SHIFT - 1U))) >>
                                           CSI_FILTER_SHIFT);
                s_baseline[i] = (uint16_t)((s_baseline[i] * s_calibration_samples +
                                            normalized[i] + calibration_count / 2U) /
                                           calibration_count);
            }
            s_last_filtered_mean = (uint16_t)((s_last_filtered_mean *
                                               ((1U << CSI_FILTER_SHIFT) - 1U) + mean +
                                               (1U << (CSI_FILTER_SHIFT - 1U))) >>
                                              CSI_FILTER_SHIFT);
            s_baseline_mean = (uint16_t)((s_baseline_mean * s_calibration_samples +
                                          mean + calibration_count / 2U) /
                                         calibration_count);
        }
        ++s_calibration_samples;
        if (s_calibration_samples >= CSI_CALIBRATION_SAMPLES) {
            s_calibrated = true;
            memcpy(s_filtered, s_baseline, sample_count * sizeof(s_baseline[0]));
            s_last_filtered_mean = s_baseline_mean;
            s_calibration_complete_tick = now;
            ESP_LOGI(TAG, "CSI baseline calibrated: pairs=%u base_mean=%u",
                     (unsigned)s_baseline_count, (unsigned)s_baseline_mean);
        } else if (s_calibration_samples == 1 ||
                   (s_calibration_samples % 5U) == 0) {
            ESP_LOGI(TAG, "CSI calibrating: %u/%u pairs=%u raw_mean=%" PRIu32,
                     (unsigned)s_calibration_samples, CSI_CALIBRATION_SAMPLES,
                     (unsigned)pair_count, mean);
        }
        return;
    }

    for (size_t i = 0; i < sample_count; ++i) {
        s_filtered[i] = (uint16_t)((s_filtered[i] * ((1U << CSI_FILTER_SHIFT) - 1U) +
                                    normalized[i] + (1U << (CSI_FILTER_SHIFT - 1U))) >>
                                   CSI_FILTER_SHIFT);
    }
    s_last_filtered_mean = (uint16_t)((s_last_filtered_mean *
                                       ((1U << CSI_FILTER_SHIFT) - 1U) + mean +
                                       (1U << (CSI_FILTER_SHIFT - 1U))) >>
                                      CSI_FILTER_SHIFT);

    uint32_t difference_sum = 0;
    for (size_t i = 0; i < sample_count; ++i) {
        difference_sum += (uint32_t)abs((int)s_filtered[i] - (int)s_baseline[i]);
    }
    uint16_t profile_metric = (uint16_t)(difference_sum / sample_count);

    /* Normalization removes overall RSSI changes. Keep a capped portion of
     * the raw mean change so a person blocking the direct path is detectable
     * even when the subcarrier shape barely changes. */
    uint32_t level_metric = 0;
    if (s_baseline_mean != 0) {
        level_metric = (uint32_t)abs((int)s_last_filtered_mean - (int)s_baseline_mean) *
                       CSI_NORMALIZATION_SCALE / s_baseline_mean;
    }
    if (level_metric > CSI_NORMALIZATION_SCALE) {
        level_metric = CSI_NORMALIZATION_SCALE;
    }
    uint16_t metric = profile_metric > level_metric / 2U ?
                      profile_metric : (uint16_t)(level_metric / 2U);
    s_last_metric = metric;
    s_last_profile_metric = profile_metric;
    s_last_level_metric = (uint16_t)level_metric;

    bool calibration_warm = s_calibration_complete_tick == 0 ||
                            (now - s_calibration_complete_tick) <
                                pdMS_TO_TICKS(CSI_CALIBRATION_WARMUP_MS);

    /* Keep learning the quiet channel even when packet-to-packet noise is
     * temporarily above the clear threshold. The slow rate preserves a
     * transient caused by a moving person while preventing a stale baseline
     * from locking the detector on forever. */
    if (!s_present) {
        uint32_t baseline_divisor = calibration_warm ?
                                    (1U << CSI_FILTER_SHIFT) :
                                    (1U << CSI_BASELINE_UPDATE_SHIFT);
        uint32_t baseline_weight = baseline_divisor - 1U;
        for (size_t i = 0; i < sample_count; ++i) {
            s_baseline[i] = (uint16_t)((s_baseline[i] * baseline_weight + s_filtered[i] +
                                        baseline_divisor / 2U) / baseline_divisor);
        }
        s_baseline_mean = (uint16_t)((s_baseline_mean * baseline_weight +
                                      s_last_filtered_mean + baseline_divisor / 2U) /
                                     baseline_divisor);
    }

    if (!calibration_warm && metric >= CSI_ACTIVITY_THRESHOLD) {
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

    if (s_last_sample_log_tick == 0 ||
        (now - s_last_sample_log_tick) >= pdMS_TO_TICKS(CSI_DEBUG_SAMPLE_INTERVAL_MS)) {
        s_last_sample_log_tick = now;
        ESP_LOGI(TAG, "CSI sample=%" PRIu32 " pairs=%u rssi=%d raw_mean=%" PRIu32
                 " filtered_mean=%u base_mean=%u profile=%u level=%" PRIu32
                 " metric=%u"
                 " high=%u/%u present=%d",
                 s_sample_count, (unsigned)sample_count, (int)s_last_rssi, mean,
                 (unsigned)s_last_filtered_mean, (unsigned)s_baseline_mean,
                 (unsigned)profile_metric, level_metric, (unsigned)metric,
                 (unsigned)s_high_metric_samples,
                 CSI_ACTIVITY_SAMPLES, s_present);
    }
}

static void presence_task(void *argument)
{
    (void)argument;
    while (true) {
        TickType_t now = xTaskGetTickCount();
        if (s_enabled &&
            (s_last_status_log_tick == 0 ||
             (now - s_last_status_log_tick) >= pdMS_TO_TICKS(CSI_DEBUG_STATUS_INTERVAL_MS))) {
            s_last_status_log_tick = now;
            uint32_t age_ms = s_last_sample_tick == 0 ? UINT32_MAX :
                              (uint32_t)((now - s_last_sample_tick) * portTICK_PERIOD_MS);
            ESP_LOGI(TAG, "CSI status: enabled=%d peer=%d calibrated=%d samples=%" PRIu32
                     " callbacks=%" PRIu32 " matched=%" PRIu32 " mismatch=%" PRIu32
                     " invalid=%" PRIu32 " age_ms=%" PRIu32 " pairs=%u"
                     " rssi=%d raw_mean=%u filtered_mean=%u base_mean=%u profile=%u"
                     " level=%u metric=%u present=%d",
                     s_enabled, s_peer_valid, s_calibrated, s_sample_count,
                     s_callback_count, s_peer_match_count, s_peer_mismatch_count,
                     s_invalid_frame_count, age_ms, (unsigned)s_last_pair_count,
                     (int)s_last_rssi, (unsigned)s_last_raw_mean,
                     (unsigned)s_last_filtered_mean,
                     (unsigned)s_baseline_mean, (unsigned)s_last_profile_metric,
                     (unsigned)s_last_level_metric, (unsigned)s_last_metric, s_present);
        }
        if (s_enabled && s_last_sample_tick != 0) {
            if ((now - s_last_sample_tick) >= pdMS_TO_TICKS(CSI_SAMPLE_TIMEOUT_MS)) {
                ESP_LOGW(TAG, "CSI sample timeout; resetting calibration");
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
        s_callback_count = 0;
        s_peer_match_count = 0;
        s_peer_mismatch_count = 0;
        s_invalid_frame_count = 0;
        s_last_status_log_tick = 0;
        s_last_filter_log_tick = 0;
        s_present = false;
        s_enabled = true;
        app_clock_set_presence_enabled(true);
        ESP_LOGI(TAG, "CSI presence detection enabled: activity=%u clear=%u hold_ms=%u",
                 CSI_ACTIVITY_THRESHOLD, CSI_CLEAR_THRESHOLD, CSI_PRESENCE_HOLD_MS);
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
        ESP_LOGI(TAG, "CSI peer set to " MACSTR, MAC2STR(s_peer_mac));
    } else {
        ESP_LOGI(TAG, "CSI peer cleared; waiting for STA connection");
    }
    s_callback_count = 0;
    s_peer_match_count = 0;
    s_peer_mismatch_count = 0;
    s_invalid_frame_count = 0;
    s_last_status_log_tick = 0;
    s_last_filter_log_tick = 0;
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
