#include "esp_err.h"
#include "board_api.h"

esp_err_t hal_touch_init(void)
{
    const hal_board_api_t *b = hal_board_get();
    if (!b || !b->touch_init) return ESP_ERR_INVALID_STATE;
    return b->touch_init();
}

esp_err_t hal_touch_lvgl_register(lv_disp_t *disp)
{
    const hal_board_api_t *b = hal_board_get();
    if (!b || !b->touch_lvgl_register) return ESP_ERR_INVALID_STATE;
    return b->touch_lvgl_register(disp);
}
