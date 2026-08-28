#pragma once
#include <stdbool.h>
#include <stddef.h>

#include <esp_err.h>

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

int wifi_get_scan_results(char ssids[][33], int max);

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

/** @brief Current IPv4 address as a string; false if not associated. */
bool wifi_get_ip(char *out, size_t len);

/** @brief SSID we are associated with, or "" when offline. */
const char *wifi_get_ssid(void);
