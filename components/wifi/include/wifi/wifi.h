#pragma once
#include <stdbool.h>
#include <stddef.h>

#include <esp_err.h>

typedef void (*wifi_scan_done_cb_t)(void);

typedef void (*wifi_connect_cb_t)(esp_err_t status);

void wifi_init(void);

void wifi_scan(wifi_scan_done_cb_t cb);

int wifi_get_scan_results(char ssids[][33], int max);

/**
 * @brief Associate using the credentials in NVS.
 *
 * The callback fires once, on the LVGL task, when an address is obtained or
 * the attempt fails. Afterwards the driver keeps the link up on its own,
 * reconnecting with a backoff whenever the AP drops us.
 */
esp_err_t wifi_connect(wifi_connect_cb_t cb);

bool wifi_is_connected(void);

/** @brief Current IPv4 address as a string; false if not associated. */
bool wifi_get_ip(char *out, size_t len);

/** @brief SSID we are associated with, or "" when offline. */
const char *wifi_get_ssid(void);
