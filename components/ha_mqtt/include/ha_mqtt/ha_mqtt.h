#pragma once
/**
 * Home Assistant bridge.
 *
 * Publishes the NX-8 panel over MQTT using Home Assistant's discovery
 * convention, so HA creates the entities on its own with no YAML:
 *
 *   alarm_control_panel  the partition, with arm_home / arm_away / disarm
 *   binary_sensor        one per zone, plus ready-to-arm, fire, tamper and a
 *                        connectivity sensor for the keypad bus
 *   sensor               the last user number to operate the panel
 *
 * State topics live under <prefix>/<node_id>/ and are retained, and a last
 * will on <prefix>/<node_id>/status marks every entity unavailable if this
 * device drops off the network.
 *
 * Registers itself as an nx8_panel observer; publishing happens on its own
 * task so the bus timing is never blocked by network I/O.
 */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct {
    char uri[128];        /*!< mqtt://host:1883, or mqtts:// for TLS */
    char username[64];    /*!< empty for an anonymous broker */
    char password[64];
    char node_id[32];     /*!< topic and unique-id root; defaults to nx8_<mac> */
    char device_name[48]; /*!< shown as the HA device name */
    char prefix[24];      /*!< state topic root, default "nx8" */
    char discovery[24];   /*!< discovery root, default "homeassistant" */
} ha_mqtt_config_t;

/** Fill in the defaults, including a node id derived from the Wi-Fi MAC. */
void ha_mqtt_default_config(ha_mqtt_config_t *config);

/** Counters for the settings page, so "is anything reaching the broker?" has
 *  an answer that does not need a serial console. */
typedef struct {
    uint32_t published; /*!< messages the client accepted into its outbox */
    uint32_t dropped;   /*!< messages the client refused; nothing retries these */
    uint32_t connects;  /*!< successful broker connections, to spot flapping */
} ha_mqtt_stats_t;

void ha_mqtt_get_stats(ha_mqtt_stats_t *out_stats);

typedef enum {
    HA_MQTT_IDLE = 0,   /*!< no broker configured yet */
    HA_MQTT_CONNECTING, /*!< client running, not connected yet */
    HA_MQTT_CONNECTED,
    HA_MQTT_FAILED,     /*!< tried and could not reach the broker */
} ha_mqtt_state_t;

ha_mqtt_state_t ha_mqtt_get_state(void);

/** Short description of the current state, for the UI. */
const char *ha_mqtt_state_text(ha_mqtt_state_t state);

/**
 * @brief Adopt a new broker configuration, starting or restarting the client.
 *
 * Returns immediately: tearing a client down blocks until its task exits, and
 * this is called from a button handler that holds the LVGL lock. The work
 * happens on the publisher task; watch ha_mqtt_get_state() for the outcome.
 */
esp_err_t ha_mqtt_apply_config(const ha_mqtt_config_t *config);

esp_err_t ha_mqtt_start(const ha_mqtt_config_t *config);

esp_err_t ha_mqtt_stop(void);

bool ha_mqtt_is_connected(void);

/** Broker host as configured, for the on-screen status page. */
const char *ha_mqtt_uri(void);
