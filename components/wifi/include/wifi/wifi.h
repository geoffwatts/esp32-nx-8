#pragma once
#include <stdbool.h>
#include <stddef.h>

#include <esp_err.h>
#include <esp_wifi_types.h>

/** One distinct network, after duplicate SSIDs have been merged. */
typedef struct {
    char ssid[33];
    int8_t rssi;                /*!< strongest seen for this SSID, in dBm */
    wifi_auth_mode_t authmode;  /*!< of that strongest access point */
} wifi_ap_t;

typedef void (*wifi_scan_done_cb_t)(void);

typedef void (*wifi_connect_cb_t)(esp_err_t status);

/** Fires on every transition, for the whole life of the program. */
typedef void (*wifi_link_cb_t)(bool connected);

/**
 * @brief Watch link state for as long as the program runs.
 *
 * Distinct from wifi_connect()'s one-shot callback, which exists only so the
 * UI can leave the "connecting" screen. Use this for work that must happen on
 * every reconnect -- starting the MQTT client, updating a status indicator --
 * including the case where the first attempt failed and a later retry won.
 */
void wifi_set_link_cb(wifi_link_cb_t cb);

void wifi_init(void);

/**
 * @brief Start an async scan. The callback fires on the Wi-Fi task.
 * @return ESP_OK if the scan started; on any error no callback will arrive.
 */
esp_err_t wifi_scan(wifi_scan_done_cb_t cb);

/**
 * @brief Collect the last scan's results, one entry per network.
 *
 * Access points sharing an SSID are merged, keeping the strongest, so a mesh
 * or several APs on one network appear once rather than once per radio.
 * Results are ordered strongest first, and hidden networks are dropped since
 * they cannot be picked from a list anyway.
 *
 * Merging is display-only: with WIFI_ALL_CHANNEL_SCAN and no pinned BSSID the
 * driver still associates with whichever access point is best.
 *
 * @param out array of at least @p max entries
 * @param max maximum distinct networks to return; when more exist, the
 *            strongest @p max are kept
 * @return number of entries written
 */
int wifi_get_scan_results(wifi_ap_t *out, int max);

/**
 * @brief Associate using the credentials in NVS.
 *
 * The callback fires exactly once, on the Wi-Fi task, with the first outcome
 * -- an address obtained or the first failure. Reconnection then continues in
 * the background with a backoff, silently, so a later AP blip never disturbs
 * whatever the user is doing on screen.
 */
esp_err_t wifi_connect(wifi_connect_cb_t cb);

bool wifi_is_connected(void);

/**
 * @brief Signal strength of the current association, in dBm.
 *
 * @return false when not associated, in which case @p out is untouched.
 */
bool wifi_get_rssi(int *out);

/** @brief Current IPv4 address as a string; false if not associated. */
bool wifi_get_ip(char *out, size_t len);

/** @brief SSID we are associated with, or "" when offline. */
const char *wifi_get_ssid(void);
