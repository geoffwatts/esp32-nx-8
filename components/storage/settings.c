#include "storage/settings.h"

#include <string.h>

#include "esp_err.h"
#include "esp_log.h"
#include "nvs.h"

static const char *TAG = "settings";

static nvs_handle_t nvs;
static bool s_ready;

void settings_init(void) {
    esp_err_t err = nvs_open("config", NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        /*
         * Everything below now short-circuits. Without this the handle stayed
         * zero and every read and write failed silently, which produced an
         * inescapable provisioning loop: save credentials (fails), try to
         * connect, load credentials (fails), back to the network picker.
         */
        ESP_LOGE(TAG, "nvs_open failed: %s -- settings will not persist", esp_err_to_name(err));
        return;
    }
    s_ready = true;
}

bool settings_is_ready(void) { return s_ready; }

/** Write a string key, reporting failure rather than swallowing it. */
static bool save_str(const char *key, const char *value) {
    if (!s_ready) return false;

    esp_err_t err = nvs_set_str(nvs, key, value ? value : "");
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "could not store '%s': %s", key, esp_err_to_name(err));
        return false;
    }
    return true;
}

static bool commit(void) {
    esp_err_t err = nvs_commit(nvs);
    if (err != ESP_OK) ESP_LOGE(TAG, "nvs_commit failed: %s", esp_err_to_name(err));
    return err == ESP_OK;
}

void settings_wipe(void) {
    if (!s_ready) return;
    nvs_erase_all(nvs);
    commit();
}

/** Read a string key, leaving out[0] = '\0' when it is absent. */
static bool load_str(const char *key, char *out, size_t len) {
    if (!s_ready) {
        out[0] = '\0';
        return false;
    }

    size_t size = len;
    esp_err_t err = nvs_get_str(nvs, key, out, &size);
    if (err != ESP_OK) {
        /* INVALID_LENGTH means something longer than our buffer was stored, so
         * say which key rather than looking like it was simply never set. */
        if (err != ESP_ERR_NVS_NOT_FOUND) {
            ESP_LOGW(TAG, "could not read '%s': %s", key, esp_err_to_name(err));
        }
        out[0] = '\0';
        return false;
    }
    return true;
}

static bool have_str(const char *key) {
    if (!s_ready) return false;
    size_t size;
    return nvs_get_str(nvs, key, NULL, &size) == ESP_OK;
}

bool settings_have_wifi(void) { return have_str("ssid"); }

bool settings_load_wifi(char *ssid, char *pass) {
    if (!load_str("ssid", ssid, SETTINGS_SSID_LEN)) return false;
    load_str("pass", pass, SETTINGS_PASS_LEN);
    return true;
}

bool settings_save_wifi(const char *ssid, const char *pass) {
    if (!save_str("ssid", ssid) || !save_str("pass", pass)) return false;
    return commit();
}

bool settings_have_mqtt(void) { return have_str("mqtt_uri"); }

bool settings_load_mqtt(char *uri, char *user, char *pass) {
    if (!load_str("mqtt_uri", uri, SETTINGS_MQTT_URI_LEN)) return false;
    load_str("mqtt_user", user, SETTINGS_MQTT_USER_LEN);
    load_str("mqtt_pw", pass, SETTINGS_MQTT_PASS_LEN);
    return true;
}

bool settings_save_mqtt(const char *uri, const char *user, const char *pass) {
    if (!uri || strlen(uri) >= SETTINGS_MQTT_URI_LEN) {
        ESP_LOGE(TAG, "broker URI is too long to store");
        return false;
    }
    if (!save_str("mqtt_uri", uri) || !save_str("mqtt_user", user) ||
        !save_str("mqtt_pw", pass)) {
        return false;
    }
    return commit();
}

bool settings_have_code(void) { return have_str("alarm_code"); }

bool settings_load_code(char *code) { return load_str("alarm_code", code, SETTINGS_CODE_LEN); }

bool settings_save_code(const char *code) {
    if (!save_str("alarm_code", code)) return false;
    return commit();
}

bool settings_have_console_pass(void) { return have_str("cli_pass"); }

bool settings_load_console_pass(char *pass) {
    return load_str("cli_pass", pass, SETTINGS_CONSOLE_PASS_LEN);
}

bool settings_save_console_pass(const char *pass) {
    if (!save_str("cli_pass", pass)) return false;
    return commit();
}

void settings_clear_console_pass(void) {
    if (!s_ready) return;
    nvs_erase_key(nvs, "cli_pass");
    commit();
}

bool settings_load_keypad_addr(uint8_t *addr) {
    if (!s_ready || !addr) return false;
    return nvs_get_u8(nvs, "keypad_addr", addr) == ESP_OK;
}

bool settings_save_keypad_addr(uint8_t addr) {
    if (!s_ready) return false;
    if (nvs_set_u8(nvs, "keypad_addr", addr) != ESP_OK) {
        ESP_LOGE(TAG, "could not store the keypad address");
        return false;
    }
    return commit();
}

void settings_clear_keypad_addr(void) {
    if (!s_ready) return;
    nvs_erase_key(nvs, "keypad_addr");
    commit();
}

bool settings_load_tz(char *tz) { return load_str("tz", tz, SETTINGS_TZ_LEN); }

bool settings_save_tz(const char *tz) {
    if (!save_str("tz", tz)) return false;
    return commit();
}

bool settings_save_model(int model) {
    if (!s_ready) return false;

    esp_err_t err = nvs_set_u8(nvs, "panel_model", (uint8_t)model);
    if (err == ESP_OK) err = nvs_commit(nvs);
    if (err != ESP_OK) ESP_LOGE(TAG, "could not store panel model: %s", esp_err_to_name(err));
    return err == ESP_OK;
}

int settings_load_model(void) {
    uint8_t v = 0;

    /* Absent means NX-6V2, which is the panel this was developed against. The
     * console reports it either way, so a wrong default is visible rather than
     * silently shaping how every location is read. */
    if (!s_ready || nvs_get_u8(nvs, "panel_model", &v) != ESP_OK) return 0;
    return (int)v;
}

void settings_clear_code(void) {
    if (!s_ready) return;
    nvs_erase_key(nvs, "alarm_code");
    commit();
}
