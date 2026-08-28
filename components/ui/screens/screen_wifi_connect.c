#include "ui/screens/screen_wifi_connect.h"

#include <esp_log.h>

#include "ha_mqtt/ha_mqtt.h"
#include "lvgl.h"
#include "storage/settings.h"
#include "ui/ui_nav.h"
#include "ui/ui_theme.h"
#include "wifi/wifi.h"

static const char *TAG = "screen_wifi_connect";

static void on_connect_done(esp_err_t status) {
    if (status != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi connect failed: %s", esp_err_to_name(status));
        ui_nav_show_wifi_list();
        return;
    }

    if (!settings_have_mqtt()) {
        ui_nav_show_mqtt_setup();
        return;
    }

    ha_mqtt_config_t cfg;
    ha_mqtt_default_config(&cfg);
    settings_load_mqtt(cfg.uri, cfg.username, cfg.password);

    esp_err_t err = ha_mqtt_start(&cfg);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "ha_mqtt_start failed: %s", esp_err_to_name(err));
    }
    ui_nav_show_panel();
}

static void create(void *arg) {
    ESP_LOGI(TAG, "Screen Create");

    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, UI_COL_BG, 0);
    lv_obj_set_style_text_color(scr, UI_COL_TEXT, 0);

    char ssid[SETTINGS_SSID_LEN] = "";
    char pass[SETTINGS_PASS_LEN] = "";
    settings_load_wifi(ssid, pass);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text_fmt(title, "Joining %s", ssid);
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -50);

    lv_obj_t *spinner = lv_spinner_create(scr);
    lv_obj_set_size(spinner, 50, 50);
    lv_obj_center(spinner);

    wifi_connect(on_connect_done);
}

const ui_screen_t screen_wifi_connect = {
    .create = create,
    .destroy = NULL,
};
