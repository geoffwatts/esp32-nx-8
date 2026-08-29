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

static void back_cb(lv_event_t *e) { ui_nav_back(); }
static void wifi_cb(lv_event_t *e) { ui_nav_show_wifi_list(); }
static void mqtt_cb(lv_event_t *e) { ui_nav_show_mqtt_setup(); }
static void code_cb(lv_event_t *e) { ui_nav_show_code_setup(); }
static void diag_cb(lv_event_t *e) { ui_nav_show_diagnostics(); }
static void prog_cb(lv_event_t *e) { ui_nav_show_prog_cats(); }
static void users_cb(lv_event_t *e) { ui_nav_show_users(); }
static void console_cb(lv_event_t *e) { ui_nav_show_console_setup(); }

/* Rows whose value changes while the screen is open. */
enum { VAL_WIFI, VAL_IP, VAL_BROKER, VAL_URI, VAL_CODE, VAL_BUS, VAL_COUNT };
static lv_obj_t *s_values[VAL_COUNT];

static void add_row(lv_obj_t *parent, const char *key, int slot) {
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    lv_obj_t *k = lv_label_create(row);
    lv_label_set_text(k, key);
    lv_obj_set_style_text_color(k, UI_COL_MUTED, 0);

    lv_obj_t *v = lv_label_create(row);
    lv_label_set_text(v, "-");
    lv_obj_set_style_text_color(v, UI_COL_TEXT, 0);
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);

    /*
     * LV_LABEL_LONG_DOT only ellipsises when the text is taller than the
     * label, which a content-sized label can never be -- so a long URI or a
     * 32-character SSID silently wrapped to three lines and pushed the rest of
     * the page off the bottom. Pinning the height to one line makes it work.
     */
    lv_obj_set_width(v, 140);
    lv_obj_set_height(v, lv_font_get_line_height(lv_obj_get_style_text_font(v, LV_PART_MAIN)));
    lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);

    s_values[slot] = v;
}

static void set_value(int slot, const char *text) {
    if (s_values[slot]) lv_label_set_text(s_values[slot], text);
}

static void refresh(void) {
    char ip[16];
    char uri[SETTINGS_MQTT_URI_LEN] = "";
    char user[SETTINGS_MQTT_USER_LEN] = "";
    char pass[SETTINGS_MQTT_PASS_LEN] = "";
    nx8_panel_status_t status;

    nx8_panel_get_status(&status);

    set_value(VAL_WIFI, wifi_is_connected() ? wifi_get_ssid() : "not connected");
    set_value(VAL_IP, wifi_get_ip(ip, sizeof(ip)) ? ip : "-");
    set_value(VAL_BROKER, ha_mqtt_state_text(ha_mqtt_get_state()));

    /* From storage, not from the client: ha_mqtt_uri() only has a value once
     * the client has been started, so a configured-but-unreachable broker
     * showed a blank row -- exactly when you want to check what was typed. */
    settings_load_mqtt(uri, user, pass);
    set_value(VAL_URI, uri[0] ? uri : "-");

    set_value(VAL_CODE, nx8_panel_has_code() ? "stored" : "not set");
    set_value(VAL_BUS, status.bus_ok ? "active" : "silent");
}

static void on_tick(void) { refresh(); }

static lv_obj_t *action(lv_obj_t *parent, const char *icon, const char *text, lv_event_cb_t cb) {
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, LV_PCT(100), 40);
    lv_obj_set_style_bg_color(btn, UI_COL_CARD, 0);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *label = lv_label_create(btn);
    lv_label_set_text_fmt(label, "%s  %s", icon, text);
    lv_obj_align(label, LV_ALIGN_LEFT_MID, 0, 0);
    return btn;
}

static void create(void *arg) {
    ESP_LOGI(TAG, "Screen Create");

    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_pad_all(scr, 6, 0);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(scr, 6, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "Settings");
    lv_obj_set_style_text_font(title, UI_FONT_MEDIUM, 0);

    /*
     * One scrolling column rather than a fixed card above a list. The list
     * used to be given whatever height was left over, which was less than its
     * own three rows, so "Alarm code" sat below the fold inside a nested
     * scroller with a near-invisible bar.
     */
    lv_obj_t *page = lv_obj_create(scr);
    lv_obj_remove_style_all(page);
    lv_obj_set_width(page, LV_PCT(100));
    lv_obj_set_flex_grow(page, 1);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(page, 6, 0);
    lv_obj_set_scroll_dir(page, LV_DIR_VER);
    lv_obj_set_style_bg_color(page, UI_COL_MUTED, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(page, LV_OPA_50, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(page, 4, LV_PART_SCROLLBAR);

    lv_obj_t *info = lv_obj_create(page);
    lv_obj_set_width(info, LV_PCT(100));
    lv_obj_set_height(info, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(info, UI_COL_CARD, 0);
    lv_obj_set_style_border_width(info, 0, 0);
    lv_obj_set_style_pad_all(info, 8, 0);
    lv_obj_set_flex_flow(info, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(info, 3, 0);

    add_row(info, "Wi-Fi", VAL_WIFI);
    add_row(info, "IP", VAL_IP);
    add_row(info, "Broker", VAL_BROKER);
    add_row(info, "MQTT URI", VAL_URI);
    add_row(info, "Alarm code", VAL_CODE);
    add_row(info, "Keypad bus", VAL_BUS);

    action(page, LV_SYMBOL_WIFI, "Wi-Fi network", wifi_cb);
    action(page, LV_SYMBOL_UPLOAD, "Home Assistant broker", mqtt_cb);
    action(page, LV_SYMBOL_KEYBOARD, "Alarm code", code_cb);
    action(page, LV_SYMBOL_SETTINGS, "Panel programming", prog_cb);
    action(page, LV_SYMBOL_USB, "User codes", users_cb);
    action(page, LV_SYMBOL_LIST, "Diagnostics & log", diag_cb);
    action(page, LV_SYMBOL_DOWNLOAD, "Remote console", console_cb);

    lv_obj_t *back = lv_button_create(scr);
    lv_obj_set_size(back, LV_PCT(100), 40);
    lv_obj_add_event_cb(back, back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *back_label = lv_label_create(back);
    lv_label_set_text(back_label, LV_SYMBOL_LEFT "  Back to panel");
    lv_obj_center(back_label);

    refresh();
}

static void destroy(void) {
    for (int i = 0; i < VAL_COUNT; i++) s_values[i] = NULL;
}

const ui_screen_t screen_settings = {
    .create = create,
    .destroy = destroy,
    .on_tick = on_tick,
};
