/*
 * Cardputer-SixAxis Wi-Fi Provisioning & Modern 2.4 GHz STA Manager
 *
 * Flow:
 *   1. On boot, check NVS ("wifi_cfg") for saved SSID/password.
 *   2. If none (or STA connect fails after retries, or user triggers Fn+W):
 *        Boot as AP+STA ("Cardputer-SixAxis-Setup" @ 192.168.4.1) so phone/PC
 *        can scan 2.4 GHz networks and pick a target Wi-Fi.
 *   3. Once provisioned, shut down AP cleanly and connect in pure STA mode
 *        with modern WPA2/WPA3-SAE (H2E + PMF) support and WIFI_PS_NONE
 *        for low-latency (~1-2 ms) controller input.
 */

#include "ds3_wifi.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"

static const char *TAG = "ds3_wifi";

#define NVS_NAMESPACE "wifi_cfg"
#define MAX_STA_RETRIES 6

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static ds3_net_status_t s_net = {
    .state = DS3_WIFI_INIT,
    .ip = "",
    .ssid = "",
    .ws_clients = 0,
    .web_active = false,
};

static esp_netif_t *s_netif_sta = NULL;
static esp_netif_t *s_netif_ap  = NULL;
static int s_sta_retries = 0;
static bool s_want_sta = false;

static char s_pending_ssid[33] = {0};
static char s_pending_pass[65] = {0};

static bool load_creds(char *ssid, size_t ssid_len, char *pass, size_t pass_len)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    size_t sl = ssid_len;
    size_t pl = pass_len;
    esp_err_t e1 = nvs_get_str(h, "ssid", ssid, &sl);
    esp_err_t e2 = nvs_get_str(h, "pass", pass, &pl);
    nvs_close(h);
    if (e1 != ESP_OK || ssid[0] == '\0') {
        return false;
    }
    if (e2 != ESP_OK) {
        pass[0] = '\0';
    }
    return true;
}

static void save_creds(const char *ssid, const char *pass)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_str(h, "ssid", ssid ? ssid : "");
    nvs_set_str(h, "pass", pass ? pass : "");
    nvs_commit(h);
    nvs_close(h);
}

static void start_sta_internal(const char *ssid, const char *pass)
{
    ESP_LOGI(TAG, "Starting STA mode -> SSID: %s", ssid);
    s_want_sta = true;
    s_sta_retries = 0;

    portENTER_CRITICAL(&s_lock);
    s_net.state = DS3_WIFI_STA_CONNECTING;
    strlcpy(s_net.ssid, ssid, sizeof(s_net.ssid));
    s_net.ip[0] = '\0';
    portEXIT_CRITICAL(&s_lock);

    esp_wifi_disconnect();
    esp_wifi_stop();

    wifi_config_t cfg = {0};
    strlcpy((char *)cfg.sta.ssid, ssid, sizeof(cfg.sta.ssid));
    strlcpy((char *)cfg.sta.password, pass, sizeof(cfg.sta.password));
    // Modern 2.4 GHz Wi-Fi: supports Open, WPA2-PSK, WPA2/WPA3-Transition, and WPA3-SAE (H2E)
    cfg.sta.threshold.authmode = (pass[0] != '\0') ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    cfg.sta.pmf_cfg.capable    = true;
    cfg.sta.pmf_cfg.required   = false;
    cfg.sta.sae_pwe_h2e        = WPA3_SAE_PWE_BOTH;
    cfg.sta.scan_method        = WIFI_ALL_CHANNEL_SCAN;
    cfg.sta.sort_method        = WIFI_CONNECT_AP_BY_SIGNAL;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
    ESP_ERROR_CHECK(esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT20));
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_ps(WIFI_PS_NONE);
    esp_wifi_set_max_tx_power(72); // ~18 dBm (cleaner PA linearity on compact PCB antenna)
}

void ds3_wifi_start_setup_ap(void)
{
    ESP_LOGI(TAG, "Starting Setup AP: %s (192.168.4.1)", DS3_SETUP_AP_SSID);
    s_want_sta = false;
    s_sta_retries = 0;

    esp_wifi_disconnect();
    esp_wifi_stop();

    wifi_config_t ap_cfg = {0};
    strlcpy((char *)ap_cfg.ap.ssid, DS3_SETUP_AP_SSID, sizeof(ap_cfg.ap.ssid));
    ap_cfg.ap.ssid_len       = strlen(DS3_SETUP_AP_SSID);
    ap_cfg.ap.channel        = 6;
    ap_cfg.ap.max_connection = 4;
    ap_cfg.ap.authmode       = WIFI_AUTH_OPEN;

    // APSTA mode so we can scan 2.4 GHz networks while serving the setup portal
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_ps(WIFI_PS_NONE);
    esp_wifi_set_max_tx_power(72);

    portENTER_CRITICAL(&s_lock);
    s_net.state = DS3_WIFI_AP_SETUP;
    strlcpy(s_net.ssid, DS3_SETUP_AP_SSID, sizeof(s_net.ssid));
    strlcpy(s_net.ip, "192.168.4.1", sizeof(s_net.ip));
    portEXIT_CRITICAL(&s_lock);
}

static void wifi_switch_task(void *arg)
{
    (void)arg;
    // Allow HTTP response to flush back to the phone/PC before closing AP
    vTaskDelay(pdMS_TO_TICKS(800));
    start_sta_internal(s_pending_ssid, s_pending_pass);
    vTaskDelete(NULL);
}

void ds3_wifi_save_and_connect(const char *ssid, const char *pass)
{
    if (!ssid || ssid[0] == '\0') return;
    strlcpy(s_pending_ssid, ssid, sizeof(s_pending_ssid));
    strlcpy(s_pending_pass, pass ? pass : "", sizeof(s_pending_pass));
    save_creds(s_pending_ssid, s_pending_pass);
    xTaskCreate(wifi_switch_task, "wifi_sw", 4096, NULL, 5, NULL);
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT) {
        if (id == WIFI_EVENT_STA_START && s_want_sta) {
            esp_wifi_connect();
        } else if (id == WIFI_EVENT_STA_DISCONNECTED && s_want_sta) {
            if (s_sta_retries < MAX_STA_RETRIES) {
                s_sta_retries++;
                ESP_LOGW(TAG, "STA disconnected, retry %d/%d", s_sta_retries, MAX_STA_RETRIES);
                portENTER_CRITICAL(&s_lock);
                s_net.state = DS3_WIFI_STA_CONNECTING;
                s_net.ip[0] = '\0';
                portEXIT_CRITICAL(&s_lock);
                esp_wifi_connect();
            } else {
                ESP_LOGW(TAG, "STA connect failed after %d retries -> Setup AP", MAX_STA_RETRIES);
                ds3_wifi_start_setup_ap();
            }
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = (ip_event_got_ip_t *)data;
        s_sta_retries = 0;
        esp_wifi_set_ps(WIFI_PS_NONE);
        esp_wifi_set_max_tx_power(84);

        char ip_str[16];
        snprintf(ip_str, sizeof(ip_str), IPSTR, IP2STR(&ev->ip_info.ip));
        ESP_LOGI(TAG, "STA Connected! IP: %s", ip_str);

        portENTER_CRITICAL(&s_lock);
        s_net.state = DS3_WIFI_STA_CONNECTED;
        strlcpy(s_net.ip, ip_str, sizeof(s_net.ip));
        portEXIT_CRITICAL(&s_lock);
    }
}

void ds3_wifi_init(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    s_netif_sta = esp_netif_create_default_wifi_sta();
    s_netif_ap  = esp_netif_create_default_wifi_ap();
    (void)s_netif_sta;
    (void)s_netif_ap;

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init_cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    char ssid[33] = {0};
    char pass[65] = {0};
    if (load_creds(ssid, sizeof(ssid), pass, sizeof(pass))) {
        start_sta_internal(ssid, pass);
    } else {
        ds3_wifi_start_setup_ap();
    }
}

void ds3_wifi_get_status(ds3_net_status_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&s_lock);
    *out = s_net;
    portEXIT_CRITICAL(&s_lock);
}

static const char *auth_name(wifi_auth_mode_t m)
{
    switch (m) {
    case WIFI_AUTH_OPEN:            return "OPEN";
    case WIFI_AUTH_WEP:             return "WEP";
    case WIFI_AUTH_WPA_PSK:         return "WPA";
    case WIFI_AUTH_WPA2_PSK:        return "WPA2";
    case WIFI_AUTH_WPA_WPA2_PSK:    return "WPA/WPA2";
    case WIFI_AUTH_WPA3_PSK:        return "WPA3";
    case WIFI_AUTH_WPA2_WPA3_PSK:   return "WPA2/WPA3";
    default:                        return "SEC";
    }
}

static void json_escape(const char *src, char *dst, size_t dst_len)
{
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 2 < dst_len; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') {
            dst[j++] = '\\';
            dst[j++] = (char)c;
        } else if (c >= 0x20 && c < 0x7F) {
            dst[j++] = (char)c;
        }
    }
    dst[j] = '\0';
}

size_t ds3_wifi_scan_json(char *buf, size_t buf_len)
{
    if (!buf || buf_len < 4) return 0;

    wifi_scan_config_t sc = {
        .ssid = NULL,
        .bssid = NULL,
        .channel = 0,
        .show_hidden = false,
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
    };

    if (esp_wifi_scan_start(&sc, true) != ESP_OK) {
        return snprintf(buf, buf_len, "[]");
    }

    uint16_t count = 20;
    wifi_ap_record_t *recs = (wifi_ap_record_t *)calloc(count, sizeof(wifi_ap_record_t));
    if (!recs) {
        return snprintf(buf, buf_len, "[]");
    }
    if (esp_wifi_scan_get_ap_records(&count, recs) != ESP_OK) {
        free(recs);
        return snprintf(buf, buf_len, "[]");
    }

    size_t pos = 0;
    pos += snprintf(buf + pos, buf_len - pos, "[");
    int emitted = 0;
    for (int i = 0; i < count && pos + 96 < buf_len; i++) {
        const char *ssid = (const char *)recs[i].ssid;
        if (ssid[0] == '\0') continue;

        // Deduplicate by SSID (records are already sorted by RSSI desc)
        bool dup = false;
        for (int k = 0; k < i; k++) {
            if (strcmp(ssid, (const char *)recs[k].ssid) == 0) {
                dup = true;
                break;
            }
        }
        if (dup) continue;

        char esc[70];
        json_escape(ssid, esc, sizeof(esc));
        pos += snprintf(buf + pos, buf_len - pos,
                        "%s{\"ssid\":\"%s\",\"rssi\":%d,\"auth\":\"%s\",\"open\":%s}",
                        emitted ? "," : "",
                        esc,
                        recs[i].rssi,
                        auth_name(recs[i].authmode),
                        recs[i].authmode == WIFI_AUTH_OPEN ? "true" : "false");
        emitted++;
    }
    pos += snprintf(buf + pos, buf_len - pos, "]");
    free(recs);
    return pos;
}
