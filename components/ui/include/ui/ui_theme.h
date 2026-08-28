#pragma once

#include "lvgl.h"

/* Larger faces are enabled per board in sdkconfig.defaults; fall back to the
 * default face so a board that only ships Montserrat 14 still builds. */
#if LV_FONT_MONTSERRAT_24
#define UI_FONT_LARGE (&lv_font_montserrat_24)
#else
#define UI_FONT_LARGE (LV_FONT_DEFAULT)
#endif

#if LV_FONT_MONTSERRAT_20
#define UI_FONT_MEDIUM (&lv_font_montserrat_20)
#else
#define UI_FONT_MEDIUM (LV_FONT_DEFAULT)
#endif

#define UI_COL_BG        lv_color_hex(0x101418)
#define UI_COL_CARD      lv_color_hex(0x1c2229)
#define UI_COL_TEXT      lv_color_hex(0xe6edf3)
#define UI_COL_MUTED     lv_color_hex(0x8b97a3)
#define UI_COL_DISARMED  lv_color_hex(0x2e7d32)
#define UI_COL_ARMED     lv_color_hex(0x1565c0)
#define UI_COL_PENDING   lv_color_hex(0xef6c00)
#define UI_COL_ALARM     lv_color_hex(0xc62828)
#define UI_COL_UNKNOWN   lv_color_hex(0x455a64)
#define UI_COL_ZONE_OPEN lv_color_hex(0xb71c1c)
#define UI_COL_ZONE_SHUT lv_color_hex(0x263238)
#define UI_COL_ZONE_BYP  lv_color_hex(0x6a4c00)
