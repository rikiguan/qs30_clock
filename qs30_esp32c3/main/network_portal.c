#include "network_portal.h"

#include <stdio.h>
#include <string.h>

#include "app_clock.h"
#include "cJSON.h"
#include "csi_presence.h"
#include "dns_server.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "esp_http_server.h"
#include "lwip/inet.h"
#include "settings.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern const char root_html_gz_start[] asm("_binary_root_html_gz_start");
extern const char root_html_gz_end[] asm("_binary_root_html_gz_end");

static const char *TAG = "portal";
static char s_ssid[33];
static char s_password[SETTINGS_AP_PASSWORD_MAX_BYTES + 1];
static char s_sta_ssid[SETTINGS_STA_SSID_MAX_BYTES + 1];
static char s_sta_password[SETTINGS_STA_PASSWORD_MAX_BYTES + 1];
static char s_sta_ip[16];
static bool s_sta_configured;
static bool s_sta_connected;
static httpd_handle_t s_http_server;
static bool s_restart_pending;
static bool s_scan_in_progress;

static void delayed_restart_task(void *argument);

static void sta_disconnected(void)
{
    s_sta_connected = false;
    s_sta_ip[0] = '\0';
    csi_presence_set_peer_mac(NULL);
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
    (void)arg;
    if (event_base != WIFI_EVENT) {
        return;
    }
    if (event_id == WIFI_EVENT_AP_STACONNECTED) {
        wifi_event_ap_staconnected_t *event = event_data;
        ESP_LOGI(TAG, "station " MACSTR " connected, AID=%d", MAC2STR(event->mac), event->aid);
    } else if (event_id == WIFI_EVENT_AP_STADISCONNECTED) {
        wifi_event_ap_stadisconnected_t *event = event_data;
        ESP_LOGI(TAG, "station " MACSTR " disconnected, reason=%d",
                 MAC2STR(event->mac), event->reason);
    } else if (event_id == WIFI_EVENT_STA_START) {
        if (s_sta_configured) {
            esp_wifi_connect();
        }
    } else if (event_id == WIFI_EVENT_STA_CONNECTED) {
        wifi_event_sta_connected_t *event = event_data;
        s_sta_connected = true;
        csi_presence_set_peer_mac(event->bssid);
        ESP_LOGI(TAG, "STA connected to %.*s on channel %d",
                 event->ssid_len, event->ssid, event->channel);
    } else if (event_id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *event = event_data;
        sta_disconnected();
        ESP_LOGW(TAG, "STA disconnected, reason=%d", event->reason);
        /* Paused while a portal-triggered scan owns the radio. */
        if (s_sta_configured && !s_scan_in_progress) {
            esp_wifi_connect();
        }
    }
}

static void ip_event_handler(void *arg, esp_event_base_t event_base,
                             int32_t event_id, void *event_data)
{
    (void)arg;
    if (event_base != IP_EVENT || event_id != IP_EVENT_STA_GOT_IP) {
        return;
    }
    ip_event_got_ip_t *event = event_data;
    esp_ip4addr_ntoa(&event->ip_info.ip, s_sta_ip, sizeof(s_sta_ip));
    ESP_LOGI(TAG, "STA got IP: %s", s_sta_ip);
}

static esp_err_t send_json(httpd_req_t *request, const char *status, cJSON *object)
{
    char *json = cJSON_PrintUnformatted(object);
    if (json == NULL) {
        return ESP_ERR_NO_MEM;
    }
    httpd_resp_set_status(request, status);
    httpd_resp_set_type(request, "application/json; charset=utf-8");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_send(request, json, HTTPD_RESP_USE_STRLEN);
    cJSON_free(json);
    return err;
}

static esp_err_t read_json_body(httpd_req_t *request, cJSON **object)
{
    if (request->content_len <= 0 || request->content_len > 512) {
        return ESP_ERR_INVALID_SIZE;
    }
    char body[513];
    size_t received = 0;
    while (received < (size_t)request->content_len) {
        int count = httpd_req_recv(request, body + received,
                                   request->content_len - received);
        if (count <= 0) {
            return ESP_FAIL;
        }
        received += (size_t)count;
    }
    body[received] = '\0';
    *object = cJSON_ParseWithLength(body, received);
    return *object == NULL ? ESP_ERR_INVALID_ARG : ESP_OK;
}

static bool json_integer(cJSON *object, const char *name, int *value)
{
    cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    if (!cJSON_IsNumber(item) || item->valuedouble < -2147483648.0 ||
        item->valuedouble > 2147483647.0 || item->valuedouble != (double)(int)item->valuedouble) {
        return false;
    }
    *value = item->valueint;
    return true;
}

static esp_err_t root_handler(httpd_req_t *request)
{
    /* The console is embedded gzip-only to keep the flash footprint small;
     * browsers and captive-portal WebViews all send Accept-Encoding: gzip. */
    size_t length = (size_t)(root_html_gz_end - root_html_gz_start);
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    httpd_resp_set_hdr(request, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, root_html_gz_start, length);
}

static esp_err_t status_handler(httpd_req_t *request)
{
    pcf8563_datetime_t datetime = { 0 };
    bool valid = false;
    esp_err_t rtc_err = app_clock_get(&datetime, &valid);

    cJSON *response = cJSON_CreateObject();
    cJSON *date = cJSON_CreateObject();
    if (response == NULL || date == NULL) {
        cJSON_Delete(response);
        cJSON_Delete(date);
        return ESP_ERR_NO_MEM;
    }
    cJSON_AddBoolToObject(response, "rtc_valid", rtc_err == ESP_OK && valid);
    cJSON_AddStringToObject(response, "ssid", s_ssid);
    cJSON_AddBoolToObject(response, "secured", s_password[0] != '\0');
    cJSON_AddBoolToObject(response, "csi_enabled", csi_presence_is_enabled());
    cJSON_AddBoolToObject(response, "person_present", csi_presence_is_present());
    cJSON_AddBoolToObject(response, "csi_ready", csi_presence_is_ready());
    cJSON_AddNumberToObject(response, "csi_samples", csi_presence_sample_count());
    cJSON_AddBoolToObject(response, "sta_configured", s_sta_configured);
    cJSON_AddBoolToObject(response, "sta_connected", s_sta_connected);
    cJSON_AddStringToObject(response, "sta_ssid", s_sta_ssid);
    cJSON_AddStringToObject(response, "sta_ip", s_sta_ip);
    cJSON_AddNumberToObject(response, "effect", app_clock_get_effect());
    cJSON *durations = cJSON_CreateArray();
    if (durations != NULL) {
        for (int i = 0; i <= APP_CLOCK_EFFECT_SLOT_MACHINE; ++i) {
            cJSON_AddItemToArray(durations,
                                 cJSON_CreateNumber(app_clock_get_effect_duration(
                                     (app_clock_effect_t)i)));
        }
        cJSON_AddItemToObject(response, "effect_durations", durations);
    }
    cJSON_AddNumberToObject(response, "display_mode", app_clock_get_display_mode());
    uint8_t test_digits[4] = { 0 };
    bool test_colon = false;
    cJSON_AddBoolToObject(response, "test_mode",
                          app_clock_get_test_mode(test_digits, &test_colon));
    cJSON *test = cJSON_CreateArray();
    if (test != NULL) {
        for (int i = 0; i < 4; ++i) {
            cJSON_AddItemToArray(test, cJSON_CreateNumber(test_digits[i]));
        }
        cJSON_AddItemToObject(response, "test_digits", test);
    }
    cJSON_AddBoolToObject(response, "test_colon", test_colon);
    if (rtc_err == ESP_OK && valid) {
        cJSON_AddNumberToObject(date, "year", datetime.year);
        cJSON_AddNumberToObject(date, "month", datetime.month);
        cJSON_AddNumberToObject(date, "day", datetime.day);
        cJSON_AddNumberToObject(date, "hour", datetime.hour);
        cJSON_AddNumberToObject(date, "minute", datetime.minute);
        cJSON_AddNumberToObject(date, "second", datetime.second);
    }
    cJSON_AddItemToObject(response, "datetime", date);
    esp_err_t err = send_json(request, "200 OK", response);
    cJSON_Delete(response);
    return err;
}

static esp_err_t csi_handler(httpd_req_t *request)
{
    cJSON *body = NULL;
    esp_err_t err = read_json_body(request, &body);
    cJSON *response = cJSON_CreateObject();
    if (response == NULL) {
        cJSON_Delete(body);
        return ESP_ERR_NO_MEM;
    }
    if (err != ESP_OK || body == NULL) {
        cJSON_AddStringToObject(response, "error", "invalid JSON body");
        err = send_json(request, "400 Bad Request", response);
        cJSON_Delete(response);
        cJSON_Delete(body);
        return err;
    }

    cJSON *enabled_item = cJSON_GetObjectItemCaseSensitive(body, "enabled");
    if (!cJSON_IsBool(enabled_item)) {
        cJSON_AddStringToObject(response, "error", "enabled must be a boolean");
        err = send_json(request, "400 Bad Request", response);
        cJSON_Delete(response);
        cJSON_Delete(body);
        return err;
    }

    bool previous = csi_presence_is_enabled();
    bool enabled = cJSON_IsTrue(enabled_item);
    cJSON_Delete(body);
    err = csi_presence_set_enabled(enabled);
    if (err != ESP_OK) {
        cJSON_AddStringToObject(response, "error", "CSI presence detection is unavailable");
        esp_err_t response_err = send_json(request, "503 Service Unavailable", response);
        cJSON_Delete(response);
        return response_err;
    }

    err = settings_set_csi_presence_enabled(enabled);
    if (err != ESP_OK) {
        csi_presence_set_enabled(previous);
        cJSON_AddStringToObject(response, "error", "failed to save CSI setting");
        esp_err_t response_err = send_json(request, "500 Internal Server Error", response);
        cJSON_Delete(response);
        return response_err;
    }
    cJSON_AddBoolToObject(response, "ok", true);
    cJSON_AddBoolToObject(response, "enabled", enabled);
    err = send_json(request, "200 OK", response);
    cJSON_Delete(response);
    return err;
}

static esp_err_t sta_handler(httpd_req_t *request)
{
    cJSON *body = NULL;
    esp_err_t err = read_json_body(request, &body);
    cJSON *response = cJSON_CreateObject();
    if (response == NULL) {
        cJSON_Delete(body);
        return ESP_ERR_NO_MEM;
    }
    if (err != ESP_OK || body == NULL) {
        cJSON_AddStringToObject(response, "error", "invalid JSON body");
        err = send_json(request, "400 Bad Request", response);
        cJSON_Delete(response);
        cJSON_Delete(body);
        return err;
    }

    cJSON *ssid_item = cJSON_GetObjectItemCaseSensitive(body, "ssid");
    cJSON *password_item = cJSON_GetObjectItemCaseSensitive(body, "password");
    bool valid = cJSON_IsString(ssid_item) && ssid_item->valuestring != NULL &&
                 cJSON_IsString(password_item) && password_item->valuestring != NULL;
    size_t ssid_length = valid ? strlen(ssid_item->valuestring) : 0;
    size_t password_length = valid ? strlen(password_item->valuestring) : 0;
    valid = valid && ssid_length <= SETTINGS_STA_SSID_MAX_BYTES &&
            password_length <= SETTINGS_STA_PASSWORD_MAX_BYTES &&
            (ssid_length == 0 ? password_length == 0 :
             (password_length == 0 || password_length >= 8));
    if (!valid) {
        cJSON_AddStringToObject(response, "error",
                                "SSID must be 1-32 bytes; password must be empty or 8-63 bytes");
        err = send_json(request, "400 Bad Request", response);
        cJSON_Delete(response);
        cJSON_Delete(body);
        return err;
    }

    char new_ssid[SETTINGS_STA_SSID_MAX_BYTES + 1];
    char new_password[SETTINGS_STA_PASSWORD_MAX_BYTES + 1];
    strlcpy(new_ssid, ssid_item->valuestring, sizeof(new_ssid));
    strlcpy(new_password, password_item->valuestring, sizeof(new_password));
    cJSON_Delete(body);
    err = settings_set_sta_credentials(new_ssid, new_password);
    if (err != ESP_OK) {
        cJSON_AddStringToObject(response, "error", "failed to save external Wi-Fi settings");
        esp_err_t response_err = send_json(request, "500 Internal Server Error", response);
        cJSON_Delete(response);
        return response_err;
    }

    cJSON_AddBoolToObject(response, "ok", true);
    cJSON_AddStringToObject(response, "message",
                            new_ssid[0] == '\0' ?
                            "saved; AP-only mode will start in 2 seconds" :
                            "saved; APSTA mode will start in 2 seconds");
    err = send_json(request, "200 OK", response);
    cJSON_Delete(response);
    if (err == ESP_OK && !s_restart_pending) {
        s_restart_pending = true;
        xTaskCreate(delayed_restart_task, "wifi_restart", 2048, NULL, 5, NULL);
    }
    return err;
}

/* GET /api/scan: scan the surroundings and report the strongest AP per SSID.
 * The radio hops channels for the duration, so an in-flight STA reconnect is
 * paused; the portal AP itself keeps running in APSTA mode throughout. */
static esp_err_t scan_handler(httpd_req_t *request)
{
    cJSON *response = cJSON_CreateObject();
    cJSON *aps = response == NULL ? NULL : cJSON_CreateArray();
    if (response == NULL || aps == NULL) {
        cJSON_Delete(response);
        cJSON_Delete(aps);
        return ESP_ERR_NO_MEM;
    }
    cJSON_AddItemToObject(response, "aps", aps);

    if (s_scan_in_progress) {
        cJSON_AddStringToObject(response, "error", "scan already in progress");
        esp_err_t err = send_json(request, "503 Service Unavailable", response);
        cJSON_Delete(response);
        return err;
    }

    wifi_mode_t mode;
    esp_err_t err = esp_wifi_get_mode(&mode);
    if (err != ESP_OK) {
        cJSON_AddStringToObject(response, "error", "Wi-Fi is not ready");
        err = send_json(request, "503 Service Unavailable", response);
        cJSON_Delete(response);
        return err;
    }
    /* Only the station interface can scan; enabling APSTA keeps the AP up. */
    if (mode == WIFI_MODE_AP) {
        err = esp_wifi_set_mode(WIFI_MODE_APSTA);
        if (err != ESP_OK) {
            cJSON_AddStringToObject(response, "error", "cannot enable scanning interface");
            esp_err_t response_err = send_json(request, "500 Internal Server Error", response);
            cJSON_Delete(response);
            return response_err;
        }
    }

    s_scan_in_progress = true;
    bool resume_reconnect = false;
    if (s_sta_configured && !s_sta_connected) {
        /* Abort a retrying STA so its connecting state cannot block the scan. */
        (void)esp_wifi_disconnect();
        resume_reconnect = true;
    }

    wifi_scan_config_t scan_config = {
        .ssid = NULL,
        .bssid = NULL,
        .channel = 0,
        .show_hidden = false,
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
        .scan_time.active = { .min = 0, .max = 120 },
    };
    esp_err_t scan_err = esp_wifi_scan_start(&scan_config, true);
    /* A just-aborted connection attempt can keep the driver busy briefly;
     * wait and retry instead of failing the request. */
    for (uint8_t retry = 0; scan_err == ESP_ERR_WIFI_STATE && retry < 10; ++retry) {
        vTaskDelay(pdMS_TO_TICKS(200));
        scan_err = esp_wifi_scan_start(&scan_config, true);
    }
    s_scan_in_progress = false;
    if (resume_reconnect) {
        (void)esp_wifi_connect();
    }

    if (scan_err != ESP_OK) {
        ESP_LOGW(TAG, "Wi-Fi scan failed: %s", esp_err_to_name(scan_err));
        cJSON_AddStringToObject(response, "error", "Wi-Fi scan failed");
        err = send_json(request, "500 Internal Server Error", response);
        cJSON_Delete(response);
        return err;
    }

    uint16_t count = 20;
    wifi_ap_record_t *records = calloc(count, sizeof(*records));
    if (records == NULL) {
        cJSON_AddStringToObject(response, "error", "out of memory");
        err = send_json(request, "500 Internal Server Error", response);
        cJSON_Delete(response);
        return err;
    }
    if (esp_wifi_scan_get_ap_records(&count, records) == ESP_OK) {
        /* Sort by signal strength, then keep one entry per SSID. */
        for (uint16_t i = 1; i < count; ++i) {
            wifi_ap_record_t key = records[i];
            uint16_t j = i;
            while (j > 0 && records[j - 1].rssi < key.rssi) {
                records[j] = records[j - 1];
                --j;
            }
            records[j] = key;
        }
        for (uint16_t i = 0; i < count; ++i) {
            char ssid[33];
            strlcpy(ssid, (const char *)records[i].ssid, sizeof(ssid));
            if (ssid[0] == '\0') {
                continue; /* hidden networks are typed manually instead */
            }
            bool duplicate = false;
            cJSON *item = NULL;
            cJSON_ArrayForEach(item, aps) {
                cJSON *seen = cJSON_GetObjectItemCaseSensitive(item, "ssid");
                if (cJSON_IsString(seen) && seen->valuestring != NULL &&
                    strcmp(seen->valuestring, ssid) == 0) {
                    duplicate = true;
                    break;
                }
            }
            if (duplicate) {
                continue;
            }
            cJSON *ap = cJSON_CreateObject();
            if (ap == NULL) {
                break;
            }
            cJSON_AddStringToObject(ap, "ssid", ssid);
            cJSON_AddNumberToObject(ap, "rssi", records[i].rssi);
            cJSON_AddBoolToObject(ap, "auth", records[i].authmode != WIFI_AUTH_OPEN);
            cJSON_AddItemToArray(aps, ap);
        }
    }
    free(records);
    err = send_json(request, "200 OK", response);
    cJSON_Delete(response);
    return err;
}

static esp_err_t effect_handler(httpd_req_t *request)
{
    cJSON *body = NULL;
    esp_err_t err = read_json_body(request, &body);
    cJSON *response = cJSON_CreateObject();
    if (response == NULL) {
        cJSON_Delete(body);
        return ESP_ERR_NO_MEM;
    }
    cJSON *effect_item = body == NULL ? NULL : cJSON_GetObjectItemCaseSensitive(body, "effect");
    cJSON *enabled_item = body == NULL ? NULL : cJSON_GetObjectItemCaseSensitive(body, "enabled");
    int effect = 0;
    bool enabled = false;
    bool valid = err == ESP_OK && body != NULL && json_integer(body, "effect", &effect) &&
                 effect >= APP_CLOCK_EFFECT_NONE && effect <= APP_CLOCK_EFFECT_SLOT_MACHINE &&
                 cJSON_IsBool(enabled_item);
    (void)effect_item;
    if (!valid) {
        cJSON_AddStringToObject(response, "error", "effect must be 0-3 and enabled must be boolean");
        err = send_json(request, "400 Bad Request", response);
        cJSON_Delete(response);
        cJSON_Delete(body);
        return err;
    }
    enabled = cJSON_IsTrue(enabled_item);
    cJSON_Delete(body);
    app_clock_effect_t previous_effect = app_clock_get_effect();
    app_clock_set_effect((app_clock_effect_t)effect, enabled);
    err = settings_set_display_effect((uint8_t)effect, enabled);
    if (err != ESP_OK) {
        app_clock_set_effect(previous_effect, previous_effect != APP_CLOCK_EFFECT_NONE);
        cJSON_AddStringToObject(response, "error", "failed to save display effect");
        esp_err_t response_err = send_json(request, "500 Internal Server Error", response);
        cJSON_Delete(response);
        return response_err;
    }
    cJSON_AddBoolToObject(response, "ok", true);
    cJSON_AddNumberToObject(response, "effect", effect);
    cJSON_AddBoolToObject(response, "enabled", enabled);
    err = send_json(request, "200 OK", response);
    cJSON_Delete(response);
    return err;
}

/* POST /api/effect/duration：保存某种特效的播放时长（毫秒） */
static esp_err_t effect_duration_handler(httpd_req_t *request)
{
    cJSON *body = NULL;
    esp_err_t err = read_json_body(request, &body);
    cJSON *response = cJSON_CreateObject();
    if (response == NULL) {
        cJSON_Delete(body);
        return ESP_ERR_NO_MEM;
    }
    int effect = 0;
    int duration_ms = 0;
    bool valid = err == ESP_OK && body != NULL && json_integer(body, "effect", &effect) &&
                 json_integer(body, "duration_ms", &duration_ms) &&
                 effect >= APP_CLOCK_EFFECT_ANTI_POISON &&
                 effect <= APP_CLOCK_EFFECT_SLOT_MACHINE &&
                 duration_ms >= APP_CLOCK_EFFECT_DURATION_MIN_MS &&
                 duration_ms <= APP_CLOCK_EFFECT_DURATION_MAX_MS;
    if (!valid) {
        cJSON_AddStringToObject(response, "error",
                                "effect must be 1-3 and duration_ms must be 100-5000");
        err = send_json(request, "400 Bad Request", response);
        cJSON_Delete(response);
        cJSON_Delete(body);
        return err;
    }
    cJSON_Delete(body);
    app_clock_effect_t effect_id = (app_clock_effect_t)effect;
    uint16_t previous = app_clock_get_effect_duration(effect_id);
    app_clock_set_effect_duration(effect_id, (uint16_t)duration_ms);
    uint16_t durations[SETTINGS_EFFECT_DURATION_COUNT];
    for (int i = 0; i < SETTINGS_EFFECT_DURATION_COUNT; ++i) {
        durations[i] = app_clock_get_effect_duration((app_clock_effect_t)(i + 1));
    }
    err = settings_set_effect_durations(durations);
    if (err != ESP_OK) {
        app_clock_set_effect_duration(effect_id, previous);
        cJSON_AddStringToObject(response, "error", "failed to save effect duration");
        esp_err_t response_err = send_json(request, "500 Internal Server Error", response);
        cJSON_Delete(response);
        return response_err;
    }
    cJSON_AddBoolToObject(response, "ok", true);
    cJSON_AddNumberToObject(response, "effect", effect);
    cJSON_AddNumberToObject(response, "duration_ms", duration_ms);
    err = send_json(request, "200 OK", response);
    cJSON_Delete(response);
    return err;
}

/* POST /api/effect/preview：立即在辉光管上播放一次特效（不改变已保存的选择） */
static esp_err_t effect_preview_handler(httpd_req_t *request)
{
    cJSON *body = NULL;
    esp_err_t err = read_json_body(request, &body);
    cJSON *response = cJSON_CreateObject();
    if (response == NULL) {
        cJSON_Delete(body);
        return ESP_ERR_NO_MEM;
    }
    int effect = 0;
    bool valid = err == ESP_OK && body != NULL && json_integer(body, "effect", &effect) &&
                 effect >= APP_CLOCK_EFFECT_ANTI_POISON &&
                 effect <= APP_CLOCK_EFFECT_SLOT_MACHINE;
    if (!valid) {
        cJSON_AddStringToObject(response, "error", "effect must be 1-3");
        err = send_json(request, "400 Bad Request", response);
        cJSON_Delete(response);
        cJSON_Delete(body);
        return err;
    }
    cJSON_Delete(body);
    err = app_clock_trigger_effect((app_clock_effect_t)effect);
    if (err == ESP_ERR_INVALID_ARG) {
        cJSON_AddStringToObject(response, "error", "effect must be 1-3");
        err = send_json(request, "400 Bad Request", response);
        cJSON_Delete(response);
        return err;
    }
    if (err != ESP_OK) {
        cJSON_AddStringToObject(response, "error",
                                "preview needs normal display mode and a valid clock time");
        err = send_json(request, "409 Conflict", response);
        cJSON_Delete(response);
        return err;
    }
    cJSON_AddBoolToObject(response, "ok", true);
    cJSON_AddNumberToObject(response, "effect", effect);
    err = send_json(request, "200 OK", response);
    cJSON_Delete(response);
    return err;
}

static esp_err_t display_handler(httpd_req_t *request)
{
    cJSON *body = NULL;
    esp_err_t err = read_json_body(request, &body);
    cJSON *response = cJSON_CreateObject();
    if (response == NULL) {
        cJSON_Delete(body);
        return ESP_ERR_NO_MEM;
    }
    cJSON *mode_item = body == NULL ? NULL : cJSON_GetObjectItemCaseSensitive(body, "mode");
    if (err != ESP_OK || body == NULL || !cJSON_IsString(mode_item) || mode_item->valuestring == NULL) {
        cJSON_AddStringToObject(response, "error", "mode must be normal, test, self_test, or off");
        err = send_json(request, "400 Bad Request", response);
        cJSON_Delete(response);
        cJSON_Delete(body);
        return err;
    }

    if (strcmp(mode_item->valuestring, "normal") == 0) {
        app_clock_set_test_mode(false, NULL, false);
        app_clock_set_display_off(false);
    } else if (strcmp(mode_item->valuestring, "self_test") == 0) {
        app_clock_start_self_test();
    } else if (strcmp(mode_item->valuestring, "off") == 0) {
        app_clock_set_display_off(true);
    } else if (strcmp(mode_item->valuestring, "test") == 0) {
        cJSON *digits_item = cJSON_GetObjectItemCaseSensitive(body, "digits");
        cJSON *colon_item = cJSON_GetObjectItemCaseSensitive(body, "colon");
        uint8_t digits[4];
        if (!cJSON_IsArray(digits_item) || cJSON_GetArraySize(digits_item) != 4 ||
            !cJSON_IsBool(colon_item)) {
            cJSON_AddStringToObject(response, "error", "test mode requires four digits and colon");
            err = send_json(request, "400 Bad Request", response);
            cJSON_Delete(response);
            cJSON_Delete(body);
            return err;
        }
        for (int i = 0; i < 4; ++i) {
            cJSON *digit = cJSON_GetArrayItem(digits_item, i);
            if (!cJSON_IsNumber(digit) || digit->valuedouble < 0 || digit->valuedouble > 9 ||
                digit->valuedouble != (double)digit->valueint) {
                cJSON_AddStringToObject(response, "error", "digits must be integers from 0 to 9");
                err = send_json(request, "400 Bad Request", response);
                cJSON_Delete(response);
                cJSON_Delete(body);
                return err;
            }
            digits[i] = (uint8_t)digit->valueint;
        }
        app_clock_set_test_mode(true, digits, cJSON_IsTrue(colon_item));
    } else {
        cJSON_AddStringToObject(response, "error", "mode must be normal, test, self_test, or off");
        err = send_json(request, "400 Bad Request", response);
        cJSON_Delete(response);
        cJSON_Delete(body);
        return err;
    }
    cJSON_Delete(body);
    cJSON_AddBoolToObject(response, "ok", true);
    err = send_json(request, "200 OK", response);
    cJSON_Delete(response);
    return err;
}

static esp_err_t time_handler(httpd_req_t *request)
{
    cJSON *body = NULL;
    esp_err_t err = read_json_body(request, &body);
    if (err != ESP_OK) {
        cJSON *response = cJSON_CreateObject();
        cJSON_AddStringToObject(response, "error", "invalid JSON body");
        err = send_json(request, "400 Bad Request", response);
        cJSON_Delete(response);
        return err;
    }

    pcf8563_datetime_t datetime = { 0 };
    bool fields_valid = json_integer(body, "year", &datetime.year) &&
                        json_integer(body, "month", &datetime.month) &&
                        json_integer(body, "day", &datetime.day) &&
                        json_integer(body, "hour", &datetime.hour) &&
                        json_integer(body, "minute", &datetime.minute) &&
                        json_integer(body, "second", &datetime.second) &&
                        pcf8563_datetime_is_valid(&datetime);
    cJSON_Delete(body);
    if (!fields_valid) {
        cJSON *response = cJSON_CreateObject();
        cJSON_AddStringToObject(response, "error", "invalid date or time");
        err = send_json(request, "400 Bad Request", response);
        cJSON_Delete(response);
        return err;
    }

    err = app_clock_set(&datetime);
    cJSON *response = cJSON_CreateObject();
    if (err != ESP_OK) {
        cJSON_AddStringToObject(response, "error", "RTC write failed");
        esp_err_t response_err = send_json(request, "503 Service Unavailable", response);
        cJSON_Delete(response);
        return response_err;
    }
    cJSON_AddBoolToObject(response, "ok", true);
    err = send_json(request, "200 OK", response);
    cJSON_Delete(response);
    return err;
}

static void delayed_restart_task(void *argument)
{
    (void)argument;
    vTaskDelay(pdMS_TO_TICKS(2000));
    esp_restart();
    vTaskDelete(NULL);
}

static esp_err_t ap_handler(httpd_req_t *request)
{
    cJSON *body = NULL;
    esp_err_t err = read_json_body(request, &body);
    cJSON *response = cJSON_CreateObject();
    if (err != ESP_OK || body == NULL) {
        cJSON_AddStringToObject(response, "error", "invalid JSON body");
        err = send_json(request, "400 Bad Request", response);
        cJSON_Delete(response);
        cJSON_Delete(body);
        return err;
    }

    cJSON *password_item = cJSON_GetObjectItemCaseSensitive(body, "password");
    bool valid = cJSON_IsString(password_item) && password_item->valuestring != NULL;
    size_t password_length = valid ? strlen(password_item->valuestring) : 0;
    valid = valid && (password_length == 0 ||
                     (password_length >= 8 && password_length <= SETTINGS_AP_PASSWORD_MAX_BYTES));
    if (!valid) {
        cJSON_AddStringToObject(response, "error", "password must be empty or 8-63 bytes");
        err = send_json(request, "400 Bad Request", response);
        cJSON_Delete(response);
        cJSON_Delete(body);
        return err;
    }

    char new_password[SETTINGS_AP_PASSWORD_MAX_BYTES + 1];
    strlcpy(new_password, password_item->valuestring, sizeof(new_password));
    err = settings_set_ap_password(new_password);
    cJSON_Delete(body);
    if (err != ESP_OK) {
        cJSON_AddStringToObject(response, "error", "failed to save password");
        esp_err_t response_err = send_json(request, "500 Internal Server Error", response);
        cJSON_Delete(response);
        return response_err;
    }
    cJSON_AddBoolToObject(response, "ok", true);
    cJSON_AddStringToObject(response, "message", "saved; AP will restart in 2 seconds");
    err = send_json(request, "200 OK", response);
    cJSON_Delete(response);
    if (err == ESP_OK && !s_restart_pending) {
        s_restart_pending = true;
        xTaskCreate(delayed_restart_task, "ap_restart", 2048, NULL, 5, NULL);
    }
    return err;
}

static esp_err_t not_found_handler(httpd_req_t *request, httpd_err_code_t error)
{
    (void)error;
    httpd_resp_set_status(request, "302 Temporary Redirect");
    httpd_resp_set_hdr(request, "Location", "/");
    return httpd_resp_send(request, "Redirecting to clock", HTTPD_RESP_USE_STRLEN);
}

static esp_err_t start_http_server(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    /* Current sdkconfig reserves three LWIP sockets for HTTPD internals. */
    config.max_open_sockets = 5;
    config.lru_purge_enable = true;
    config.max_uri_handlers = 12;
    esp_err_t err = httpd_start(&s_http_server, &config);
    if (err != ESP_OK) {
        return err;
    }

    const httpd_uri_t root = { .uri = "/", .method = HTTP_GET, .handler = root_handler };
    const httpd_uri_t status = { .uri = "/api/status", .method = HTTP_GET, .handler = status_handler };
    const httpd_uri_t csi = { .uri = "/api/csi", .method = HTTP_POST, .handler = csi_handler };
    const httpd_uri_t sta = { .uri = "/api/sta", .method = HTTP_POST, .handler = sta_handler };
    const httpd_uri_t scan = { .uri = "/api/scan", .method = HTTP_GET, .handler = scan_handler };
    const httpd_uri_t effect = { .uri = "/api/effect", .method = HTTP_POST, .handler = effect_handler };
    const httpd_uri_t effect_duration = { .uri = "/api/effect/duration", .method = HTTP_POST, .handler = effect_duration_handler };
    const httpd_uri_t effect_preview = { .uri = "/api/effect/preview", .method = HTTP_POST, .handler = effect_preview_handler };
    const httpd_uri_t display = { .uri = "/api/display", .method = HTTP_POST, .handler = display_handler };
    const httpd_uri_t time = { .uri = "/api/time", .method = HTTP_POST, .handler = time_handler };
    const httpd_uri_t ap = { .uri = "/api/ap", .method = HTTP_POST, .handler = ap_handler };
    httpd_register_uri_handler(s_http_server, &root);
    httpd_register_uri_handler(s_http_server, &status);
    httpd_register_uri_handler(s_http_server, &csi);
    httpd_register_uri_handler(s_http_server, &sta);
    httpd_register_uri_handler(s_http_server, &scan);
    httpd_register_uri_handler(s_http_server, &effect);
    httpd_register_uri_handler(s_http_server, &effect_duration);
    httpd_register_uri_handler(s_http_server, &effect_preview);
    httpd_register_uri_handler(s_http_server, &display);
    httpd_register_uri_handler(s_http_server, &time);
    httpd_register_uri_handler(s_http_server, &ap);
    httpd_register_err_handler(s_http_server, HTTPD_404_NOT_FOUND, not_found_handler);
    return ESP_OK;
}

static esp_err_t start_wifi(void)
{
    uint8_t mac[6];
    ESP_RETURN_ON_ERROR(esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP), TAG, "read MAC failed");
    snprintf(s_ssid, sizeof(s_ssid), "QS30-Clock-%02X%02X", mac[4], mac[5]);
    esp_err_t err = settings_get_ap_password(s_password, sizeof(s_password));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "could not read AP password: %s; using open AP", esp_err_to_name(err));
        s_password[0] = '\0';
    }

    wifi_init_config_t wifi_config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&wifi_config), TAG, "WiFi init failed");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                   wifi_event_handler, NULL), TAG, "event handler failed");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                   ip_event_handler, NULL), TAG, "IP event handler failed");

    esp_err_t sta_err = settings_get_sta_credentials(s_sta_ssid, sizeof(s_sta_ssid),
                                                     s_sta_password, sizeof(s_sta_password));
    if (sta_err != ESP_OK) {
        ESP_LOGW(TAG, "could not read external Wi-Fi settings: %s; using AP-only mode",
                 esp_err_to_name(sta_err));
        s_sta_ssid[0] = '\0';
        s_sta_password[0] = '\0';
    }
    s_sta_configured = s_sta_ssid[0] != '\0';
    s_sta_connected = false;
    s_sta_ip[0] = '\0';

    wifi_config_t ap_config = { 0 };
    strlcpy((char *)ap_config.ap.ssid, s_ssid, sizeof(ap_config.ap.ssid));
    strlcpy((char *)ap_config.ap.password, s_password, sizeof(ap_config.ap.password));
    ap_config.ap.ssid_len = strlen(s_ssid);
    ap_config.ap.channel = 1;
    ap_config.ap.max_connection = 4;
    ap_config.ap.authmode = s_password[0] == '\0' ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
    ap_config.ap.pmf_cfg.required = false;

    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(s_sta_configured ? WIFI_MODE_APSTA : WIFI_MODE_AP),
                        TAG, "set Wi-Fi mode failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &ap_config), TAG, "set AP config failed");
    if (s_sta_configured) {
        wifi_config_t sta_config = { 0 };
        strlcpy((char *)sta_config.sta.ssid, s_sta_ssid, sizeof(sta_config.sta.ssid));
        strlcpy((char *)sta_config.sta.password, s_sta_password, sizeof(sta_config.sta.password));
        sta_config.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
        sta_config.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
        sta_config.sta.threshold.authmode = WIFI_AUTH_OPEN;
        sta_config.sta.pmf_cfg.capable = true;
        ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &sta_config), TAG,
                            "set STA config failed");
    }
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "start AP failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_ps(WIFI_PS_NONE), TAG, "disable WiFi power save failed");
    ESP_LOGI(TAG, "AP ready: SSID=%s security=%s address=http://192.168.4.1/ mode=%s",
             s_ssid, s_password[0] == '\0' ? "open" : "WPA2",
             s_sta_configured ? "APSTA" : "AP-only");
    return ESP_OK;
}

esp_err_t network_portal_start(void)
{
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif init failed");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "event loop failed");
    if (esp_netif_create_default_wifi_ap() == NULL) {
        return ESP_FAIL;
    }
    if (esp_netif_create_default_wifi_sta() == NULL) {
        return ESP_FAIL;
    }
    ESP_RETURN_ON_ERROR(start_wifi(), TAG, "WiFi startup failed");
    esp_err_t csi_err = csi_presence_start();
    if (csi_err != ESP_OK) {
        ESP_LOGW(TAG, "CSI presence service unavailable: %s", esp_err_to_name(csi_err));
    }

    esp_netif_t *ap_netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    if (ap_netif != NULL) {
        esp_netif_dhcps_stop(ap_netif);
        esp_netif_ip_info_t ip_info = {
            .ip.addr = ipaddr_addr("192.168.4.1"),
            .netmask.addr = ipaddr_addr("255.255.255.0"),
            .gw.addr = ipaddr_addr("192.168.4.1"),
        };
        ESP_RETURN_ON_ERROR(esp_netif_set_ip_info(ap_netif, &ip_info), TAG,
                            "set AP address failed");
        const char *portal_uri = "http://192.168.4.1/";
        esp_netif_dhcps_option(ap_netif, ESP_NETIF_OP_SET,
                               ESP_NETIF_CAPTIVEPORTAL_URI,
                               (void *)portal_uri, strlen(portal_uri));
        esp_netif_dhcps_start(ap_netif);
    }

    ESP_RETURN_ON_ERROR(start_http_server(), TAG, "HTTP server failed");
    ESP_RETURN_ON_ERROR(dns_server_start(), TAG, "DNS server failed");

    /* Let the Wi-Fi/AP current settle before enabling the high-voltage converter. */
    vTaskDelay(pdMS_TO_TICKS(1000));
    app_clock_set_output_enabled(true);
    return ESP_OK;
}
