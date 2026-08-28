#include "wifi/wifi.h"
#include <stdio.h>
#include <string.h>

#include "esp_mac.h"
#include "esp_timer.h"
#include "esp_wifi.h"

#include <esp_err.h>
#include <esp_log.h>

#include "storage/settings.h"
#include "misc/lv_async.h"

#define ESP_WIFI_SCAN_AUTH_MODE_THRESHOLD   WIFI_AUTH_WPA2_PSK

/* The event group allows multiple bits for each event, but we only care about two events:
 * - we are connected to the AP with an IP
 * - we failed to connect after the maximum amount of retries */
#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1

/*DHCP server option*/
#define DHCPS_OFFER_DNS             0x02

static const char *TAG_AP = "WiFi SoftAP";
static const char *TAG_STA = "WiFi Sta";

static int s_retry_num = 0;

static EventGroupHandle_t s_wifi_event_group;
static wifi_scan_done_cb_t scan_done_cb = NULL;
static wifi_connect_cb_t connect_cb = NULL;

static bool s_connected;
static bool s_reconnecting;
static char s_ip[16] = "";
static char s_ssid[33] = "";

static esp_timer_handle_t s_retry_timer;

static void wifi_retry_cb(void *arg) {
    esp_wifi_connect();
}

static void wifi_connect_async_callback(void *arg) {
    if (connect_cb) {
        esp_err_t status = (intptr_t)arg;
        connect_cb(status);
    }
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data) {
    if (event_base == WIFI_EVENT) {
        switch (event_id) {
            case WIFI_EVENT_AP_STACONNECTED:
                const wifi_event_ap_staconnected_t *staConnectedEvent = (wifi_event_ap_staconnected_t *) event_data;
                ESP_LOGI(TAG_AP, "Station "MACSTR" joined, AID=%d",
                         MAC2STR(staConnectedEvent->mac), staConnectedEvent->aid);
                break;
            case WIFI_EVENT_AP_STADISCONNECTED:
                const wifi_event_ap_stadisconnected_t *staDisconnectedEvent = (wifi_event_ap_stadisconnected_t *) event_data;
                ESP_LOGI(TAG_AP, "Station "MACSTR" left, AID=%d, reason:%d",
                         MAC2STR(staDisconnectedEvent->mac), staDisconnectedEvent->aid, staDisconnectedEvent->reason);
                break;
            case WIFI_EVENT_STA_START:
                // We don't need to connect to the default wifi
                // esp_wifi_connect();
                ESP_LOGI(TAG_STA, "Station started");
                break;
            case WIFI_EVENT_STA_DISCONNECTED: {
                const wifi_event_sta_disconnected_t *ev = (wifi_event_sta_disconnected_t *)event_data;
                s_connected = false;
                s_ip[0] = '\0';
                xEventGroupClearBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
                if (s_reconnecting) {
                    /* Back off from one second up to half a minute so a long AP
                     * outage does not spin the radio. This runs on the system
                     * event task, so arm a timer rather than sleeping here. */
                    int delay_s = s_retry_num < 30 ? (s_retry_num + 1) : 30;
                    s_retry_num++;
                    ESP_LOGW(TAG_STA, "Disconnected (reason %d); retrying in %d s", ev->reason, delay_s);
                    esp_timer_start_once(s_retry_timer, (uint64_t)delay_s * 1000000ULL);
                } else {
                    ESP_LOGE(TAG_STA, "Connect failed (reason %d)", ev->reason);
                    if (connect_cb) lv_async_call(wifi_connect_async_callback, (void *)ESP_FAIL);
                }
                break;
            }
            case WIFI_EVENT_SCAN_DONE:
                ESP_LOGI(TAG_STA, "Scan done");
                if (scan_done_cb) {
                    scan_done_cb();
                }
                break;
            default:
                ESP_LOGI(TAG_STA, "Other event id:%d", event_id);
                break;
        }
    } else if (event_base == IP_EVENT) {
        switch (event_id) {
            case IP_EVENT_STA_GOT_IP:
                ip_event_got_ip_t *event = (ip_event_got_ip_t *) event_data;
                ESP_LOGI(TAG_STA, "Got IP:" IPSTR, IP2STR(&event->ip_info.ip));
                s_retry_num = 0;
                s_connected = true;
                s_reconnecting = true;
                snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&event->ip_info.ip));
                xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
                // Call our callback function
                if (connect_cb) {
                    lv_async_call(wifi_connect_async_callback, (void*)ESP_OK);
                }
                break;
            default:
                ESP_LOGI(TAG_STA, "Other event id:%d", event_id);
                break;
        }
    }
}

void wifi_init(void) {
    // Initialize TCP/IP network interface aka the esp-netif (should be called only once in application)
    ESP_ERROR_CHECK(esp_netif_init());
    // Create default event loop that running in background
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    /* Initialize STA */
    s_wifi_event_group = xEventGroupCreate();
    ESP_LOGI(TAG_STA, "esp_netif_create_default_wifi_sta");
    esp_netif_create_default_wifi_sta();

    /*Initialize WiFi */
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT,
        ESP_EVENT_ANY_ID,
        &wifi_event_handler,
        NULL,
        NULL));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT,
        ESP_EVENT_ANY_ID,
        &wifi_event_handler,
        NULL,
        NULL));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));

    const esp_timer_create_args_t retry_args = {
        .callback = wifi_retry_cb,
        .name = "wifi_retry",
    };
    ESP_ERROR_CHECK(esp_timer_create(&retry_args, &s_retry_timer));

    /* Start WiFi */
    ESP_ERROR_CHECK(esp_wifi_start());
}

void wifi_scan(wifi_scan_done_cb_t cb) {
    scan_done_cb = cb;
    wifi_scan_config_t scan_cfg = {0};
    esp_wifi_scan_start(&scan_cfg, false);
}

int wifi_get_scan_results(char ssids[][33], int max) {
    uint16_t ap_count = 0;
    wifi_ap_record_t *ap_records = NULL;
    esp_wifi_scan_get_ap_num(&ap_count);

    if (ap_count == 0) return 0;

    ap_records = malloc(sizeof(wifi_ap_record_t) * ap_count);
    if (!ap_records) return 0;

    ESP_ERROR_CHECK(esp_wifi_scan_get_ap_records(&ap_count, ap_records));

    int count = ap_count < max ? ap_count : max;
    for (int i = 0; i < count; i++) {
        strncpy(ssids[i], (char *) ap_records[i].ssid, 32);
        ssids[i][32] = '\0';
    }

    free(ap_records);
    return count;
}

esp_err_t wifi_connect(const wifi_connect_cb_t cb) {
    connect_cb = cb;

    char ssid[33] = {0};
    char pass[65] = {0};

    if (!settings_load_wifi(ssid, pass)) {
        ESP_LOGE(TAG_STA, "No Wi-Fi credentials found in NVS");
        if (connect_cb) connect_cb(ESP_ERR_NOT_FOUND);
        return ESP_ERR_NOT_FOUND;
    }

    wifi_config_t cfg = {0};
    strncpy((char *) cfg.sta.ssid, ssid, sizeof(cfg.sta.ssid));
    strncpy((char *) cfg.sta.password, pass, sizeof(cfg.sta.password));
    cfg.sta.threshold.authmode = ESP_WIFI_SCAN_AUTH_MODE_THRESHOLD;
    cfg.sta.failure_retry_cnt = 3;

    strncpy(s_ssid, ssid, sizeof(s_ssid) - 1);
    s_retry_num = 0;
    s_reconnecting = false;

    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
    const esp_err_t connect_status = esp_wifi_connect();

    switch (connect_status) {
        case ESP_OK:
            /* Association has only been started here; WIFI_EVENT_STA_DISCONNECTED
             * or IP_EVENT_STA_GOT_IP says whether it worked. */
            ESP_LOGI(TAG_STA, "Associating with '%s' (%d chars)", ssid, (int)strlen(ssid));
            break;
        case ESP_ERR_WIFI_NOT_STARTED:
            ESP_LOGE(TAG_STA, "WiFi not started");
            connect_cb(connect_status);
            break;
        default:
            ESP_LOGE(TAG_STA, "Connect failed with error %d", connect_status - ESP_ERR_WIFI_BASE);
            connect_cb(connect_status);
    }

    return connect_status;
}

bool wifi_is_connected(void) { return s_connected; }

bool wifi_get_ip(char *out, size_t len) {
    if (!out || !len) return false;
    strncpy(out, s_ip, len - 1);
    out[len - 1] = '\0';
    return s_connected && s_ip[0] != '\0';
}

const char *wifi_get_ssid(void) { return s_ssid; }
