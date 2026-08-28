#pragma once

#include "nx8_panel/nx8_panel.h"

typedef struct ui_screen {
    /** Build the screen's widgets on lv_scr_act(). */
    void (*create)(void *arg);

    /** Release anything create() held on to. Widgets are cleaned up for you. */
    void (*destroy)(void);

    /**
     * Optional: called with a fresh panel status while this screen is showing.
     * Runs with the LVGL lock already held.
     */
    void (*on_status)(const nx8_panel_status_t *status);
} ui_screen_t;
