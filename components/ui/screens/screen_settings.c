#include "ui/screens/screen_settings.h"

#include <inttypes.h>
#include <stdio.h>

#include <esp_log.h>

#include "ha_mqtt/ha_mqtt.h"
#include "lvgl.h"
#include "nx8_panel/nx8_panel.h"
#include "storage/settings.h"
#include "ui/ui_nav.h"
#include "ui/ui_theme.h"
#include "wifi/wifi.h"

static const char *TAG = "screen_settings";

static void back_cb(lv_event_t *e) { ui_nav_show_panel(); }
static void wifi_cb(lv_event_t *e) { ui_nav_show_wifi_list(); }
static void mqtt_cb(lv_event_t *e) { ui_nav_show_mqtt_setup(); }
static void code_cb(lv_event_t *e) { ui_nav_show_code_setup(); }
static void diag_cb(lv_event_t *e) { ui_nav_show_diagnostics(); }

static void add_row(lv_obj_t *list, const char *key, const char *value) {
    lv_obj_t *row = lv_obj_create(list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *k = lv_label_create(row);
    lv_label_set_text(k, key);
    lv_obj_set_style_text_color(k, UI_COL_MUTED, 0);

    lv_obj_t *v = lv_label_create(row);
    lv_label_set_text(v, value);
    lv_obj_set_style_text_color(v, UI_COL_TEXT, 0);
    lv_obj_set_width(v, 140);
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
}

static void create(void *arg) {
    ESP_LOGI(TAG, "Screen Create");

    char ip[16];
    nx8_panel_status_t status;
    nx8_panel_get_status(&status);

    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, UI_COL_BG, 0);
    lv_obj_set_style_text_color(scr, UI_COL_TEXT, 0);
    lv_obj_set_style_pad_all(scr, 6, 0);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(scr, 6, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "Settings");
    lv_obj_set_style_text_font(title, UI_FONT_MEDIUM, 0);

    /* --- current state ------------------------------------------------ */
    lv_obj_t *info = lv_obj_create(scr);
    lv_obj_set_width(info, LV_PCT(100));
    lv_obj_set_height(info, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(info, UI_COL_CARD, 0);
    lv_obj_set_style_border_width(info, 0, 0);
    lv_obj_set_style_pad_all(info, 8, 0);
    lv_obj_set_flex_flow(info, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(info, 3, 0);

    add_row(info, "Wi-Fi", wifi_is_connected() ? wifi_get_ssid() : "not connected");
    add_row(info, "IP", wifi_get_ip(ip, sizeof(ip)) ? ip : "-");
    add_row(info, "Broker", settings_have_mqtt() ? (ha_mqtt_is_connected() ? "connected" : "configured") : "not set");
    add_row(info, "MQTT URI", settings_have_mqtt() ? ha_mqtt_uri() : "-");
    add_row(info, "Alarm code", nx8_panel_has_code() ? "stored" : "not set");
    add_row(info, "Keypad bus", status.bus_ok ? "active" : "silent");

    ha_mqtt_stats_t mqtt_stats;
    ha_mqtt_get_stats(&mqtt_stats);
    char sent[40];
    snprintf(sent, sizeof(sent), "%" PRIu32 " ok / %" PRIu32 " lost",
             mqtt_stats.published, mqtt_stats.dropped);
    add_row(info, "MQTT msgs", sent);

    /* --- actions ------------------------------------------------------ */
    lv_obj_t *list = lv_list_create(scr);
    lv_obj_set_width(list, LV_PCT(100));
    lv_obj_set_flex_grow(list, 1);
    lv_obj_set_style_bg_color(list, UI_COL_CARD, 0);
    lv_obj_set_style_border_width(list, 0, 0);

    lv_obj_add_event_cb(lv_list_add_button(list, LV_SYMBOL_WIFI, "Wi-Fi network"),
                        wifi_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(lv_list_add_button(list, LV_SYMBOL_UPLOAD, "Home Assistant broker"),
                        mqtt_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(lv_list_add_button(list, LV_SYMBOL_KEYBOARD, "Alarm code"),
                        code_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(lv_list_add_button(list, LV_SYMBOL_LIST, "Diagnostics & log"),
                        diag_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *back = lv_button_create(scr);
    lv_obj_set_size(back, LV_PCT(100), 40);
    lv_obj_add_event_cb(back, back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *back_label = lv_label_create(back);
    lv_label_set_text(back_label, LV_SYMBOL_LEFT "  Back to panel");
    lv_obj_center(back_label);
}

const ui_screen_t screen_settings = {
    .create = create,
    .destroy = NULL,
};
