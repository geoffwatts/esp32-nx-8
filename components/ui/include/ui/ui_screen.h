#pragma once

#include <stdbool.h>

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

    /**
     * Optional: called about once a second while this screen is showing, on
     * the LVGL task. For anything that changes without the panel changing --
     * Wi-Fi and broker state, counters, timeouts.
     */
    void (*on_tick)(void);

    /**
     * Screens you should never land on by pressing Back: the boot splash, and
     * anything that is a step in a flow rather than a place. They are left out
     * of the navigation history.
     */
    bool transient;
} ui_screen_t;
