#include "ui/ui_nav.h"

#include <string.h>

#include <esp_log.h>
#include <esp_lvgl_port.h>

#include "lvgl.h"
#include "ui/screens/screen_boot.h"
#include "ui/screens/screen_code_setup.h"
#include "ui/screens/screen_diagnostics.h"
#include "ui/screens/screen_log.h"
#include "ui/screens/screen_mqtt_setup.h"
#include "ui/screens/screen_panel.h"
#include "ui/screens/screen_settings.h"
#include "ui/screens/screen_wifi_connect.h"
#include "ui/screens/screen_wifi_list.h"
#include "ui/screens/screen_wifi_password.h"
#include "ui/ui_screen.h"
#include "ui/ui_theme.h"

static const char *TAG = "ui_nav";

static const ui_screen_t *current_screen;

/* Screen arguments are copied here so they stay valid across the cleanup that
 * destroys the widget the caller read them from. */
static char pending_arg[64];

/**
 * Put the shared screen object back to a known state.
 *
 * lv_obj_clean() deletes children but leaves the screen's own styles and flags
 * untouched, so a flex layout, padding or a cleared scroll flag set by one
 * screen silently reshapes the next one. That is how the MQTT keyboard ended
 * up laid out past the bottom of the display: it aligns itself BOTTOM_MID, but
 * alignment is ignored under the flex layout left behind by the settings
 * screen, so flex stacked it below a full-height form.
 *
 * A screen's size lives in its coords rather than in a style
 * (lv_obj_refr_size() bails out for parentless objects), so wiping the styles
 * here is safe.
 */
static void screen_reset(lv_obj_t *scr) {
    lv_obj_remove_style_all(scr);
    lv_obj_add_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(scr, UI_COL_BG, 0);
    lv_obj_set_style_text_color(scr, UI_COL_TEXT, 0);
}

static void screen_switch(const ui_screen_t *next, const char *arg) {
    /* Recursive lock: safe whether we were called from an LVGL event callback
     * or from the Wi-Fi, MQTT or bus tasks. */
    bool locked = lvgl_port_lock(0);

    /* Copy the argument FIRST. Callers hand us pointers that live inside the
     * screen we are about to tear down -- the SSID comes straight out of a
     * list button's label -- and lv_obj_clean() frees them. Reading arg after
     * the cleanup below is a use-after-free, and the garbage gets as far as
     * NVS and the Wi-Fi driver. */
    if (arg && arg != pending_arg) {
        strncpy(pending_arg, arg, sizeof(pending_arg) - 1);
        pending_arg[sizeof(pending_arg) - 1] = '\0';
    } else if (!arg) {
        pending_arg[0] = '\0';
    }

    if (current_screen && current_screen->destroy) current_screen->destroy();
    lv_obj_clean(lv_scr_act());
    screen_reset(lv_scr_act());

    current_screen = next;
    if (current_screen && current_screen->create) {
        current_screen->create(arg ? pending_arg : NULL);
    }

    if (locked) lvgl_port_unlock();
}

void ui_nav_dispatch_status(const nx8_panel_status_t *status) {
    bool locked = lvgl_port_lock(0);
    if (current_screen && current_screen->on_status) {
        current_screen->on_status(status);
    }
    if (locked) lvgl_port_unlock();
}

void ui_nav_post(void (*fn)(void *), void *arg) {
    bool locked = lvgl_port_lock(0);
    if (lv_async_call(fn, arg) != LV_RESULT_OK) {
        ESP_LOGE(TAG, "out of memory queueing work onto the LVGL task");
    }
    if (locked) lvgl_port_unlock();
}

void ui_nav_init(void) { current_screen = NULL; }

void ui_nav_show_boot(void) { screen_switch(&screen_boot, NULL); }

void ui_nav_show_wifi_list(void) { screen_switch(&screen_wifi_list, NULL); }

void ui_nav_show_wifi_password(const char *ssid) {
    ESP_LOGI(TAG, "password entry for %s", ssid ? ssid : "(none)");
    screen_switch(&screen_wifi_password, ssid);
}

void ui_nav_show_wifi_connect(void) { screen_switch(&screen_wifi_connect, NULL); }

void ui_nav_show_panel(void) { screen_switch(&screen_panel, NULL); }

void ui_nav_show_settings(void) { screen_switch(&screen_settings, NULL); }

void ui_nav_show_mqtt_setup(void) { screen_switch(&screen_mqtt_setup, NULL); }

void ui_nav_show_code_setup(void) { screen_switch(&screen_code_setup, NULL); }

void ui_nav_show_diagnostics(void) { screen_switch(&screen_diagnostics, NULL); }

void ui_nav_show_log(void) { screen_switch(&screen_log, NULL); }
