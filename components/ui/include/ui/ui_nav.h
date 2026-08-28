#pragma once

/*
 * Screen router. Every ui_nav_show_* call is safe from any task: they take the
 * LVGL port lock before touching widgets.
 */

#include "nx8_panel/nx8_panel.h"

void ui_nav_init(void);

/** Hand a fresh panel status to the screen that is showing, if it wants one. */
void ui_nav_dispatch_status(const nx8_panel_status_t *status);

void ui_nav_show_boot(void);

void ui_nav_show_wifi_list(void);

/** @param ssid copied before the current screen is torn down, so it is safe to
 *              pass a pointer into a widget of the screen being left. */
void ui_nav_show_wifi_password(const char *ssid);

void ui_nav_show_wifi_connect(void);

/** The alarm keypad: status, zones, and the arm/disarm buttons. */
void ui_nav_show_panel(void);

void ui_nav_show_settings(void);

void ui_nav_show_mqtt_setup(void);

void ui_nav_show_code_setup(void);
