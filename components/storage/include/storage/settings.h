#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/*
 * NVS namespace "config". Keys stored:
 *   ssid, pass          Wi-Fi credentials
 *   mqtt_uri            broker URI, e.g. mqtt://192.168.1.10:1883
 *   mqtt_user, mqtt_pw  broker credentials, may be absent
 *   alarm_code          NetworX user code used to disarm
 *   cli_pass            password gating the network console's settings commands
 *   tz                  POSIX timezone string for the wall clock
 *   keypad_addr         address this device answers to on the keypad bus
 *
 * The alarm code is stored in plain NVS. Anyone who can read the flash can
 * read it, so give this device its own low-privilege user code on the panel
 * rather than the master code.
 */

#define SETTINGS_SSID_LEN 33
#define SETTINGS_PASS_LEN 65
#define SETTINGS_MQTT_URI_LEN 128
#define SETTINGS_MQTT_USER_LEN 64
#define SETTINGS_MQTT_PASS_LEN 64
#define SETTINGS_CODE_LEN 8
#define SETTINGS_CONSOLE_PASS_LEN 33
#define SETTINGS_TZ_LEN 48

void settings_init(void);

/**
 * @brief False if NVS could not be opened, in which case nothing persists.
 *
 * Callers should surface this rather than looping: a failed save followed by a
 * failed load looks exactly like "the user has not configured this yet".
 */
bool settings_is_ready(void);

void settings_wipe(void);

bool settings_have_wifi(void);

bool settings_load_wifi(char *ssid, char *pass);

/** @return false if the credentials could not be stored. */
bool settings_save_wifi(const char *ssid, const char *pass);

/** @brief True once a broker URI has been stored. */
bool settings_have_mqtt(void);

/**
 * @brief Load the broker settings.
 * @param uri  buffer of SETTINGS_MQTT_URI_LEN
 * @param user buffer of SETTINGS_MQTT_USER_LEN; set to "" when unset
 * @param pass buffer of SETTINGS_MQTT_PASS_LEN; set to "" when unset
 */
bool settings_load_mqtt(char *uri, char *user, char *pass);

/** @return false if the settings could not be stored (including a too-long URI). */
bool settings_save_mqtt(const char *uri, const char *user, const char *pass);

/** @brief True once an alarm code has been stored. */
bool settings_have_code(void);

/** @brief Load the alarm code into a buffer of SETTINGS_CODE_LEN. */
bool settings_load_code(char *code);

/** @return false if the code could not be stored. */
bool settings_save_code(const char *code);

void settings_clear_code(void);

/**
 * Which panel family is on the other end of the bus.
 *
 * Decides which programming location table is used, and the two do not agree:
 * the NX-8 documents locations 26 to 36 as partition features where the NX-6V2
 * documents 23 and 24. A wrong answer mislabels every location and, on a write,
 * changes something other than what was asked for. Defaults to NX-6V2 (0).
 */
bool settings_save_model(int model);
int settings_load_model(void);

/**
 * @brief Password for the network console's settings commands.
 *
 * Diagnostics are readable without it. Changing Wi-Fi or broker settings is
 * not: the console is plaintext on the LAN, and rewriting the broker address
 * would redirect the alarm's whole Home Assistant integration.
 *
 * Set from the touchscreen, never over the network.
 */
bool settings_have_console_pass(void);
bool settings_load_console_pass(char *pass);
bool settings_save_console_pass(const char *pass);
void settings_clear_console_pass(void);

/** POSIX timezone string, e.g. "EST5EDT,M3.2.0,M11.1.0". */
bool settings_load_tz(char *tz);
bool settings_save_tz(const char *tz);

/**
 * Keypad bus address.
 *
 * Persisted rather than compiled in: the panel supervises whatever address it
 * enrolled, so a rebuild that changed the default would make the keypad appear
 * to vanish and light the Service LED.
 *
 * @return false if none has been chosen yet.
 */
bool settings_load_keypad_addr(uint8_t *addr);
bool settings_save_keypad_addr(uint8_t addr);
void settings_clear_keypad_addr(void);
