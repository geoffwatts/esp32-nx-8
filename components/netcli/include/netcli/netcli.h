#pragma once
/**
 * Network console.
 *
 * A line-oriented command shell on a TCP port, for a device that lives in the
 * alarm panel box in another room. Connect with netcat:
 *
 *     nc nx8.local 2323
 *
 * Deliberately limited. Diagnostics -- logs, events, counters, the bus trace --
 * are readable by anyone who can reach the port. Anything that changes
 * configuration needs `login <password>` first, with the password set from the
 * touchscreen and never over the wire.
 *
 * Arming, disarming and the alarm code are not reachable from here at all, at
 * any privilege level. This link is plaintext on the local network, and adding
 * a second remote way to disarm the alarm -- weaker than the broker-
 * authenticated MQTT path that already exists -- would be a poor trade. Use
 * Home Assistant for control.
 */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

/** @brief Start listening. Safe to call before the network is up. */
esp_err_t netcli_start(uint16_t port);

esp_err_t netcli_stop(void);

/** @brief True while a client is connected. */
bool netcli_client_connected(void);

/** @brief Port being listened on, or 0 when not running. */
uint16_t netcli_port(void);
