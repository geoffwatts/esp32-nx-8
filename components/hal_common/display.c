#include "esp_err.h"
#include "board_api.h"

esp_err_t hal_display_init(void)
{
    const hal_board_api_t *b = hal_board_get();
    if (!b || !b->display_init) return ESP_ERR_INVALID_STATE;
    return b->display_init();
}

lv_disp_t *hal_display_lvgl_register(void)
{
    const hal_board_api_t *b = hal_board_get();
    if (!b || !b->display_lvgl_register) return NULL;
    return b->display_lvgl_register();
}
