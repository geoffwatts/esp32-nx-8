#pragma once

#include "lvgl.h"

#define LCD_HRES 320
#define LCD_VRES 240

esp_err_t hal_display_init(void);

lv_disp_t *hal_display_lvgl_register(void);
