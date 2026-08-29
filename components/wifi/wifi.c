#include "wifi/wifi.h"
#include <stdio.h>
#include <string.h>

#include "esp_mac.h"
#include "esp_timer.h"
#include "esp_wifi.h"

#include <esp_err.h>
#include <esp_log.h>

#include "storage/settings.h"

/*
 * The weakest authentication we will associate with.
 *
 * This is a filter on what to join, not a security control -- the SSID and
 * password are already chosen by the user. Pinned at WPA2_PSK it silently
 * refused open and WEP networks: the association simply never completed and the
 * screen sat on "connecting" with nothing in the log explaining why. A device
 * that has to come up on whatever network it is put in front of, including a
 * guest or hotspot SSID, cannot afford that.
 */
#define ESP_WIFI_SCAN_AUTH_MODE_THRESHOLD   WIFI_AUTH_OPEN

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
static wifi_link_cb_t link_cb = NULL;

static bool s_connected;
static char s_ip[16] = "";
static char s_ssid[33] = "";

static esp_timer_handle_t s_retry_timer;

/** Arm the retry timer, tolerating one that is already pending. */
static void schedule_retry(void) {
    int delay_s = s_retry_num < 30 ? (s_retry_num + 1) : 30;
    s_retry_num++;

    esp_err_t err = esp_timer_start_once(s_retry_timer, (uint64_t)delay_s * 1000000ULL);
    if (err == ESP_ERR_INVALID_STATE) {
        /* Already armed: a retry is pending, which is all we wanted. */
        return;
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG_STA, "could not arm the reconnect timer: %s", esp_err_to_name(err));
        return;
    }
    ESP_LOGW(TAG_STA, "reconnecting in %d s", delay_s);
}

static void wifi_retry_cb(void *arg) {
    esp_err_t err = esp_wifi_connect();
    if (err == ESP_OK || err == ESP_ERR_WIFI_CONN) return;

    /* esp_wifi_connect() refuses while a scan is running (ESP_ERR_WIFI_STATE).
     * No disconnect event follows a refusal, so without re-arming here the
     * retry chain would end silently and the device would stay offline until
     * someone power-cycled it. */
    ESP_LOGW(TAG_STA, "reconnect refused (%s); rescheduling", esp_err_to_name(err));
    schedule_retry();
}

/**
 * Report the first association outcome to the UI, once.
 *
 * The callback is one-shot deliberately. It used to fire on every future
 * IP_EVENT_STA_GOT_IP, so an AP blip would throw the user back to the alarm
 * panel mid-way through typing a code. Background reconnects must stay silent.
 */
void wifi_set_link_cb(wifi_link_cb_t cb) { link_cb = cb; }

static void report_link(bool connected) {
    if (link_cb) link_cb(connected);
}

static void report_once(esp_err_t status) {
    wifi_connect_cb_t cb = connect_cb;
    connect_cb = NULL;
    if (cb) cb(status);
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
                bool was_connected = s_connected;
                s_connected = false;
                s_ip[0] = '\0';
                xEventGroupClearBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
                ESP_LOGW(TAG_STA, "Disconnected (reason %d)", ev->reason);

                /* Tell the UI about the first failure so it can offer the
                 * picker, then keep retrying regardless. Giving up after one
                 * attempt used to strand the device on the picker forever when
                 * the router simply booted slower than we did. */
                report_once(ESP_FAIL);
                if (was_connected) report_link(false);
                schedule_retry();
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
                snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&event->ip_info.ip));
                xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
                report_once(ESP_OK);
                report_link(true);
                break;
            case IP_EVENT_STA_LOST_IP:
                /* Associated but the lease is gone; without this the UI would
                 * keep advertising a dead address. */
                ESP_LOGW(TAG_STA, "Lost IP");
                s_connected = false;
                s_ip[0] = '\0';
                xEventGroupClearBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
                report_link(false);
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

    /* Credentials live in our own NVS namespace; letting the driver keep a
     * second copy means a duplicate plaintext PSK and a flash write on every
     * reconnect. */
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));

    const esp_timer_create_args_t retry_args = {
        .callback = wifi_retry_cb,
        .name = "wifi_retry",
    };
    ESP_ERROR_CHECK(esp_timer_create(&retry_args, &s_retry_timer));

    /* Start WiFi */
    ESP_ERROR_CHECK(esp_wifi_start());
}

esp_err_t wifi_scan(wifi_scan_done_cb_t cb) {
    scan_done_cb = cb;

    wifi_scan_config_t scan_cfg = {0};
    esp_err_t err = esp_wifi_scan_start(&scan_cfg, false);
    if (err != ESP_OK) {
        /* No SCAN_DONE event follows a refusal, so tell the caller rather than
         * leaving it watching a spinner that will never stop. */
        ESP_LOGE(TAG_STA, "scan refused: %s", esp_err_to_name(err));
        scan_done_cb = NULL;
    }
    return err;
}

/** Index of the weakest entry, so a full list can still take a stronger one. */
static int weakest_of(const wifi_ap_t *aps, int count) {
    int worst = 0;
    for (int i = 1; i < count; i++) {
        if (aps[i].rssi < aps[worst].rssi) worst = i;
    }
    return worst;
}

int wifi_get_scan_results(wifi_ap_t *out, int max) {
    uint16_t ap_count = 0;
    wifi_ap_record_t *records = NULL;
    int count = 0;

    if (!out || max <= 0) return 0;

    esp_wifi_scan_get_ap_num(&ap_count);
    if (ap_count == 0) return 0;

    records = malloc(sizeof(wifi_ap_record_t) * ap_count);
    if (!records) return 0;

    esp_err_t err = esp_wifi_scan_get_ap_records(&ap_count, records);
    if (err != ESP_OK) {
        /* An aborted scan used to reboot the device through ESP_ERROR_CHECK. */
        ESP_LOGW(TAG_STA, "no scan results: %s", esp_err_to_name(err));
        free(records);
        return 0;
    }

    for (int i = 0; i < ap_count; i++) {
        const char *ssid = (const char *)records[i].ssid;

        /* Hidden networks scan as an empty SSID and cannot be chosen. */
        if (ssid[0] == '\0') continue;

        /* Several access points on one network are one entry; keep the
         * strongest, which is also the one the driver will associate with. */
        int existing = -1;
        for (int j = 0; j < count; j++) {
            if (strncmp(out[j].ssid, ssid, sizeof(out[j].ssid) - 1) == 0) {
                existing = j;
                break;
            }
        }

        int slot;
        if (existing >= 0) {
            if (records[i].rssi <= out[existing].rssi) continue;
            slot = existing;
        } else if (count < max) {
            slot = count++;
        } else {
            /* Full: displace the weakest, but only for something better. */
            slot = weakest_of(out, count);
            if (records[i].rssi <= out[slot].rssi) continue;
        }

        strncpy(out[slot].ssid, ssid, sizeof(out[slot].ssid) - 1);
        out[slot].ssid[sizeof(out[slot].ssid) - 1] = '\0';
        out[slot].rssi = records[i].rssi;
        out[slot].authmode = records[i].authmode;
    }

    free(records);

    /* Strongest first. Insertion sort: this list is at most a couple of dozen. */
    for (int i = 1; i < count; i++) {
        wifi_ap_t key = out[i];
        int j = i - 1;
        while (j >= 0 && out[j].rssi < key.rssi) {
            out[j + 1] = out[j];
            j--;
        }
        out[j + 1] = key;
    }

    ESP_LOGI(TAG_STA, "scan: %u access points -> %d networks", ap_count, count);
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
    /* failure_retry_cnt is ignored unless an all-channel scan is selected. */
    cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    cfg.sta.threshold.authmode = ESP_WIFI_SCAN_AUTH_MODE_THRESHOLD;
    cfg.sta.failure_retry_cnt = 3;

    strncpy(s_ssid, ssid, sizeof(s_ssid) - 1);
    s_retry_num = 0;

    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG_STA, "esp_wifi_set_config failed: %s", esp_err_to_name(err));
        report_once(err);
        return err;
    }

    err = esp_wifi_connect();
    if (err != ESP_OK) {
        ESP_LOGE(TAG_STA, "esp_wifi_connect failed: %s", esp_err_to_name(err));
        report_once(err);
        schedule_retry();
        return err;
    }

    /* Association has only been started; WIFI_EVENT_STA_DISCONNECTED or
     * IP_EVENT_STA_GOT_IP says whether it actually worked. */
    ESP_LOGI(TAG_STA, "Associating with '%s' (%d chars)", ssid, (int)strlen(ssid));
    return ESP_OK;
}

bool wifi_get_rssi(int *out) {
    wifi_ap_record_t ap;

    if (!out || esp_wifi_sta_get_ap_info(&ap) != ESP_OK) return false;
    *out = ap.rssi;
    return true;
}

bool wifi_is_connected(void) { return s_connected; }

bool wifi_get_ip(char *out, size_t len) {
    if (!out || !len) return false;
    strncpy(out, s_ip, len - 1);
    out[len - 1] = '\0';
    return s_connected && s_ip[0] != '\0';
}

const char *wifi_get_ssid(void) { return s_ssid; }
