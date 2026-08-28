#include "ui/screens/screen_boot.h"

#include <esp_log.h>

#include "lvgl.h"
#include "ui/ui_theme.h"

static const char *TAG = "screen_boot";

static void create(void *arg) {
    ESP_LOGI(TAG, "Screen Create");

    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, UI_COL_BG, 0);
    lv_obj_set_style_text_color(scr, UI_COL_TEXT, 0);

    lv_obj_t *label = lv_label_create(scr);
    lv_label_set_text(label, "NX-8 Alarm");
    lv_obj_set_style_text_font(label, UI_FONT_LARGE, 0);
    lv_obj_align(label, LV_ALIGN_CENTER, 0, -30);

    lv_obj_t *spinner = lv_spinner_create(scr);
    lv_obj_set_size(spinner, 50, 50);
    lv_obj_align(spinner, LV_ALIGN_CENTER, 0, 40);
}

const ui_screen_t screen_boot = {
    .create = create,
    .destroy = NULL,
    .transient = true,
};
