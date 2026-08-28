#pragma once

/**
 * @brief Set up the router and start forwarding panel status to whichever
 *        screen is showing. Call after LVGL is up and nx8_panel_init().
 */
void ui_init(void);

void ui_loop(void);
