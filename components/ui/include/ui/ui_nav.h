#pragma once

/*
 * Screen router. Every ui_nav_show_* call is safe from any task: they take the
 * LVGL port lock before touching widgets.
 */

#include "nx8_panel/nx8_panel.h"

void ui_nav_init(void);

/** Hand a fresh panel status to the screen that is showing, if it wants one. */
void ui_nav_dispatch_status(const nx8_panel_status_t *status);

/**
 * @brief Run @p fn on the LVGL task. Safe to call from any task.
 *
 * Use this instead of lv_async_call() directly: that function allocates and
 * splices into LVGL's global timer list, and with CONFIG_LV_OS_NONE the library
 * does no locking of its own, so it must be called under the port lock.
 *
 * Deferring also keeps heavy work off small stacks -- the system event task has
 * nowhere near enough room to build a screen.
 */
void ui_nav_post(void (*fn)(void *), void *arg);

void ui_nav_show_boot(void);

/**
 * @brief Return to whichever screen opened this one.
 *
 * Navigation keeps a shallow history, so Settings -> Wi-Fi -> Back lands on
 * Settings rather than dumping the user on the keypad. Falls back to the panel
 * when there is nothing to go back to.
 */
void ui_nav_back(void);

void ui_nav_show_wifi_list(void);

/** Return to network selection after a failed attempt, discarding history. */
void ui_nav_restart_wifi_setup(void);

/** @param ssid copied before the current screen is torn down, so it is safe to
 *              pass a pointer into a widget of the screen being left. */
void ui_nav_show_wifi_password(const char *ssid);

void ui_nav_show_wifi_connect(void);

/** The alarm keypad: status, zones, and the arm/disarm buttons. */
void ui_nav_show_panel(void);

void ui_nav_show_settings(void);

void ui_nav_show_mqtt_setup(void);

void ui_nav_show_code_setup(void);

/**
 * Panel programming: the manual's own groups, then the settings in one, then
 * one value.
 *
 * No code is asked for anywhere in here. The go-to-program code gates the
 * keypad, not the bus -- this device reads and writes the panel's
 * configuration without it -- so a prompt would only be theatre. What stands
 * in its place is that this screen is inside the panel box.
 */
/**
 * The panel's user codes: which slots are in use, and what each holds.
 *
 * Shown in clear, because anything on this bus can read every one of them
 * without a credential and a list of masked codes would not do the job.
 */
void ui_nav_show_users(void);
void ui_nav_show_user_edit(void);

void ui_nav_show_prog_cats(void);
void ui_nav_show_prog_list(void);
void ui_nav_show_prog_edit(void);

/** Bus counters, the trace toggle, and a way into the log. */
void ui_nav_show_diagnostics(void);

void ui_nav_show_log(void);

/** Events kept in flash, which survive a reboot. */
void ui_nav_show_events(void);

/** Network console: where to reach it, and its password. */
void ui_nav_show_console_setup(void);
