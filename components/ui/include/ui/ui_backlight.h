#pragma once

#include <stdbool.h>

/*
 * Backlight for a panel that is mounted in a box and powered forever.
 *
 * It is lit for nobody most of its life, and the backlight is the part of this
 * hardware that wears out, so it dims and then sleeps. An alarm overrides all
 * of it: a triggered panel is the one moment the screen has to be readable
 * without anybody having touched it first.
 */

void ui_backlight_init(void);

/**
 * @brief Hold the display at full brightness regardless of inactivity.
 *
 * Used while the panel is in alarm. Safe from any task.
 */
void ui_backlight_alert(bool on);

/** Wake the display as though it had been touched. Safe from any task. */
void ui_backlight_wake(void);
