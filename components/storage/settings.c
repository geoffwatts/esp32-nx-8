#include "storage/settings.h"

#include <string.h>

#include "esp_err.h"
#include "esp_log.h"
#include "nvs.h"

static const char *TAG = "settings";

static nvs_handle_t nvs;

void settings_init(void) {
    esp_err_t err = nvs_open("config", NVS_READWRITE, &nvs);
    if (err != ESP_OK) ESP_LOGE(TAG, "nvs_open failed: %s", esp_err_to_name(err));
}

void settings_wipe(void) {
    nvs_erase_all(nvs);
    nvs_commit(nvs);
}

/** Read a string key, leaving out[0] = '\0' when it is absent. */
static bool load_str(const char *key, char *out, size_t len) {
    size_t size = len;
    if (nvs_get_str(nvs, key, out, &size) != ESP_OK) {
        out[0] = '\0';
        return false;
    }
    return true;
}

static bool have_str(const char *key) {
    size_t size;
    return nvs_get_str(nvs, key, NULL, &size) == ESP_OK;
}

bool settings_have_wifi(void) { return have_str("ssid"); }

bool settings_load_wifi(char *ssid, char *pass) {
    if (!load_str("ssid", ssid, SETTINGS_SSID_LEN)) return false;
    load_str("pass", pass, SETTINGS_PASS_LEN);
    return true;
}

void settings_save_wifi(const char *ssid, const char *pass) {
    nvs_set_str(nvs, "ssid", ssid);
    nvs_set_str(nvs, "pass", pass ? pass : "");
    nvs_commit(nvs);
}

bool settings_have_mqtt(void) { return have_str("mqtt_uri"); }

bool settings_load_mqtt(char *uri, char *user, char *pass) {
    if (!load_str("mqtt_uri", uri, SETTINGS_MQTT_URI_LEN)) return false;
    load_str("mqtt_user", user, SETTINGS_MQTT_USER_LEN);
    load_str("mqtt_pw", pass, SETTINGS_MQTT_PASS_LEN);
    return true;
}

void settings_save_mqtt(const char *uri, const char *user, const char *pass) {
    nvs_set_str(nvs, "mqtt_uri", uri);
    nvs_set_str(nvs, "mqtt_user", user ? user : "");
    nvs_set_str(nvs, "mqtt_pw", pass ? pass : "");
    nvs_commit(nvs);
}

bool settings_have_code(void) { return have_str("alarm_code"); }

bool settings_load_code(char *code) { return load_str("alarm_code", code, SETTINGS_CODE_LEN); }

void settings_save_code(const char *code) {
    nvs_set_str(nvs, "alarm_code", code);
    nvs_commit(nvs);
}

void settings_clear_code(void) {
    nvs_erase_key(nvs, "alarm_code");
    nvs_commit(nvs);
}
