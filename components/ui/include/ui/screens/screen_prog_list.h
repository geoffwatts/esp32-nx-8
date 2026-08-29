#pragma once
#include "nx8_panel/nx8_prog_table.h"
#include "ui/ui_screen.h"

extern const ui_screen_t screen_prog_list;

/** Which setting the editor should change. Set when a row is tapped. */
const nx8_setting_t *screen_prog_selected_setting(void);
