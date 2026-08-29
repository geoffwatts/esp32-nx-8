#include "ui/ui_nav.h"

#include <string.h>

#include <esp_log.h>
#include <esp_lvgl_port.h>

#include "lvgl.h"
#include "ui/screens/screen_boot.h"
#include "ui/screens/screen_code_setup.h"
#include "ui/screens/screen_diagnostics.h"
#include "ui/screens/screen_console_setup.h"
#include "ui/screens/screen_events.h"
#include "ui/screens/screen_log.h"
#include "ui/screens/screen_mqtt_setup.h"
#include "ui/screens/screen_panel.h"
#include "ui/screens/screen_settings.h"
#include "ui/screens/screen_wifi_connect.h"
#include "ui/ui_backlight.h"
#include "ui/screens/screen_prog_cats.h"
#include "ui/screens/screen_user_edit.h"
#include "ui/screens/screen_users.h"
#include "ui/screens/screen_prog_edit.h"
#include "ui/screens/screen_prog_list.h"
#include "ui/screens/screen_wifi_list.h"
#include "ui/screens/screen_wifi_password.h"
#include "ui/ui_screen.h"
#include "ui/ui_theme.h"

static const char *TAG = "ui_nav";

static const ui_screen_t *current_screen;

/* Shallow navigation history. Four is more than the UI is deep, and dropping
 * the oldest is better than refusing to move. */
/*
 * Deep enough for the longest path there is: panel, settings, programming
 * groups, the settings in one, and the editor. At four, backing out of a value
 * lost the panel from the bottom of the stack and dropped you there anyway --
 * which looked the same until the day it did not.
 */
#define NAV_DEPTH 6
static const ui_screen_t *nav_stack[NAV_DEPTH];
static int nav_depth;

/* One timer for the whole UI rather than one per screen; screens opt in with
 * on_tick and cannot leak it. */
#define TICK_MS 1000
static lv_timer_t *tick_timer;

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

static void nav_push(const ui_screen_t *screen) {
    if (!screen || screen->transient) return;

    if (nav_depth == NAV_DEPTH) {
        for (int i = 1; i < NAV_DEPTH; i++) nav_stack[i - 1] = nav_stack[i];
        nav_depth--;
    }
    nav_stack[nav_depth++] = screen;
}

static void tick_cb(lv_timer_t *timer) {
    if (current_screen && current_screen->on_tick) current_screen->on_tick();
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

    /* Start ticking only once something wants it, and keep the single timer
     * for the life of the program rather than churning it per screen. */
    if (current_screen && current_screen->on_tick && !tick_timer) {
        tick_timer = lv_timer_create(tick_cb, TICK_MS, NULL);
    }

    if (locked) lvgl_port_unlock();
}

void ui_nav_dispatch_status(const nx8_panel_status_t *status) {
    /*
     * A panel in alarm holds the screen lit. It is the one moment the display
     * has to be readable without anybody having touched it first.
     */
    ui_backlight_alert(status && (status->alarm || status->siren));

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

void ui_nav_init(void) {
    current_screen = NULL;
    nav_depth = 0;
}

void ui_nav_back(void) {
    const ui_screen_t *previous = nav_depth ? nav_stack[--nav_depth] : NULL;

    if (!previous) {
        ui_nav_show_panel();
        return;
    }
    screen_switch(previous, NULL);
}

/** Go somewhere, remembering the current screen so Back can return. */
static void screen_open(const ui_screen_t *next, const char *arg) {
    nav_push(current_screen);
    screen_switch(next, arg);
}

void ui_nav_show_boot(void) { screen_switch(&screen_boot, NULL); }

void ui_nav_show_wifi_list(void) { screen_open(&screen_wifi_list, NULL); }

void ui_nav_show_prog_cats(void) { screen_open(&screen_prog_cats, NULL); }
void ui_nav_show_users(void) { screen_open(&screen_users, NULL); }
void ui_nav_show_user_edit(void) { screen_open(&screen_user_edit, NULL); }
void ui_nav_show_prog_list(void) { screen_open(&screen_prog_list, NULL); }
void ui_nav_show_prog_edit(void) { screen_open(&screen_prog_edit, NULL); }

void ui_nav_restart_wifi_setup(void) {
    /* Picking a network again after a failed attempt is a restart, not a
     * drill-down: leaving history behind would make Back reopen the password
     * screen for the network that just failed. */
    nav_depth = 0;
    screen_switch(&screen_wifi_list, NULL);
}

void ui_nav_show_wifi_password(const char *ssid) {
    ESP_LOGI(TAG, "password entry for %s", ssid ? ssid : "(none)");
    screen_open(&screen_wifi_password, ssid);
}

void ui_nav_show_wifi_connect(void) { screen_open(&screen_wifi_connect, NULL); }

void ui_nav_show_panel(void) {
    /* The keypad is home: arriving here ends any journey. */
    nav_depth = 0;
    screen_switch(&screen_panel, NULL);
}

void ui_nav_show_settings(void) { screen_open(&screen_settings, NULL); }

void ui_nav_show_mqtt_setup(void) { screen_open(&screen_mqtt_setup, NULL); }

void ui_nav_show_code_setup(void) { screen_open(&screen_code_setup, NULL); }

void ui_nav_show_diagnostics(void) { screen_open(&screen_diagnostics, NULL); }

void ui_nav_show_log(void) { screen_open(&screen_log, NULL); }

void ui_nav_show_events(void) { screen_open(&screen_events, NULL); }

void ui_nav_show_console_setup(void) { screen_open(&screen_console_setup, NULL); }
