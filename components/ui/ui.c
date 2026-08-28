#include "ui/ui.h"

#include <esp_log.h>

#include <esp_lvgl_port.h>

#include "lvgl.h"
#include "nx8_panel/nx8_panel.h"
#include "ui/ui_nav.h"
#include "ui/ui_theme.h"

static void on_panel_status(const nx8_panel_status_t *status, void *ctx) {
    ui_nav_dispatch_status(status);
}

void ui_init(void) {
    /*
     * Put the built-in theme into dark mode before any screen is built.
     *
     * The stock theme is light: it paints text with
     * lv_palette_darken(LV_PALETTE_GREY, 4), and it applies that colour to
     * every plain object and button through styles.card and styles.btn. Any
     * label that inherits rather than setting its own colour therefore comes
     * out near-black on this UI's dark palette -- which is why the values on
     * the settings page were unreadable. Dark mode swaps it for
     * lv_palette_lighten(LV_PALETTE_GREY, 5), so widget defaults agree with
     * ui_theme.h instead of fighting it.
     */
    /* The LVGL task is already running by now, and lv_theme_default_init()
     * frees and rebuilds the style table the renderer walks. */
    bool locked = lvgl_port_lock(0);
    lv_display_t *disp = lv_display_get_default();
    if (disp) {
        lv_theme_t *theme = lv_theme_default_init(disp, UI_COL_ARMED, UI_COL_MUTED,
                                                  true, LV_FONT_DEFAULT);
        if (theme) lv_display_set_theme(disp, theme);
    }
    if (locked) lvgl_port_unlock();

    ui_nav_init();

    /* One observer for the whole UI. Screens opt in by setting on_status,
     * which keeps registration off the create/destroy path. */
    nx8_panel_add_observer(on_panel_status, NULL);
}

void ui_loop(void) { lv_timer_handler(); }
