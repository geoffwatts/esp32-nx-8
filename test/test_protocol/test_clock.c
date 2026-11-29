#include "unity.h"

#include "nx8_bus/nx8_crc.h"
#include "nx8_panel/nx8_logic.h"

void test_r128_clock_reports_validate_the_calendar_and_time(void) {
    uint8_t status[] = {0x0c, 0x75, 0x80, 0x68, 0x01, 0x37, 0x2f, 0x09, 0x1a, 0xb5};
    nx8_panel_clock_t panel;
    TEST_ASSERT_TRUE(nx8_r128_clock_parse(status, sizeof(status), &panel));
    TEST_ASSERT_EQUAL_UINT8(11, panel.month);
    TEST_ASSERT_EQUAL_UINT8(26, panel.day);
    TEST_ASSERT_EQUAL_UINT8(9, panel.hour);
    TEST_ASSERT_EQUAL_UINT8(47, panel.minute);
    TEST_ASSERT_EQUAL_UINT8(55, panel.second);
    TEST_ASSERT_FALSE(nx8_r128_clock_parse(status, sizeof(status) - 1, &panel));

    status[9] = 0x25;
    status[8] = 29;
    TEST_ASSERT_TRUE(nx8_r128_clock_parse(status, sizeof(status), &panel));
    status[8] = 30;
    TEST_ASSERT_FALSE(nx8_r128_clock_parse(status, sizeof(status), &panel));
    status[9] = 0xd5;
    TEST_ASSERT_FALSE(nx8_r128_clock_parse(status, sizeof(status), &panel));
    status[9] = 0xb5;
    status[5] = 60;
    TEST_ASSERT_FALSE(nx8_r128_clock_parse(status, sizeof(status), &panel));
}

void test_r128_clock_drift_counts_sample_age_in_both_directions(void) {
    const nx8_panel_clock_t panel = {.month = 12, .day = 1, .hour = 9, .minute = 10, .second = 23};
    struct tm local = {
        .tm_year = 126, .tm_mon = 11, .tm_mday = 1,
        .tm_hour = 9, .tm_min = 11, .tm_sec = 23,
    };
    TEST_ASSERT_TRUE(nx8_r128_clock_needs_sync(&panel, &local, 0));
    TEST_ASSERT_FALSE(nx8_r128_clock_needs_sync(&panel, &local, 1));

    local.tm_min = 9;
    local.tm_sec = 24;
    TEST_ASSERT_FALSE(nx8_r128_clock_needs_sync(&panel, &local, 0));
    TEST_ASSERT_TRUE(nx8_r128_clock_needs_sync(&panel, &local, 1));
}

void test_r128_clock_compares_across_month_and_year_boundaries(void) {
    nx8_panel_clock_t panel = {.month = 12, .day = 31, .hour = 23, .minute = 59};
    struct tm local = {.tm_year = 127, .tm_mon = 0, .tm_mday = 1};
    TEST_ASSERT_TRUE(nx8_r128_clock_needs_sync(&panel, &local, 0));
    TEST_ASSERT_FALSE(nx8_r128_clock_needs_sync(&panel, &local, 1));

    panel = (nx8_panel_clock_t){.month = 1, .day = 1};
    local = (struct tm){
        .tm_year = 126, .tm_mon = 11, .tm_mday = 31, .tm_hour = 23, .tm_min = 59, .tm_sec = 59,
    };
    TEST_ASSERT_FALSE(nx8_r128_clock_needs_sync(&panel, &local, 0));

    panel = (nx8_panel_clock_t){.month = 2, .day = 29, .hour = 23, .minute = 59, .second = 59};
    local = (struct tm){.tm_year = 128, .tm_mon = 2, .tm_mday = 1};
    TEST_ASSERT_FALSE(nx8_r128_clock_needs_sync(&panel, &local, 0));
    local.tm_year = 127;
    TEST_ASSERT_TRUE(nx8_r128_clock_needs_sync(&panel, &local, 0));
}

void test_native_clock_write_matches_touchnav_capture(void) {
    struct tm local = {
        .tm_year = 126, .tm_mon = 10, .tm_mday = 26, .tm_wday = 4,
        .tm_hour = 9, .tm_min = 47, .tm_sec = 55,
    };
    const uint8_t first[] = {0x08, 0xe0, 0xc0, 0xb0, 0x70, 5, 0xb5, 0x1a, 0x1a,
                             0x09, 0x2f, 0x2e, 0, 0};
    const uint8_t second[] = {0x08, 0xe0, 0xc0, 0xb0, 0x70, 5, 0xb5, 0x1a, 0x1a,
                              0x09, 0x30, 0x2e, 0, 0};
    uint8_t frame[3 + NX8_CLOCK_BODY_LEN] = {0x08, 0xe0, 0xc0};

    nx8_clock_build_body(&local, &frame[3]);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(first, frame, sizeof(frame));
    TEST_ASSERT_EQUAL_HEX16(0x8320, nx8_bus_crc(frame, sizeof(frame)));

    local.tm_min = 48;
    nx8_clock_build_body(&local, &frame[3]);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(second, frame, sizeof(frame));
    TEST_ASSERT_EQUAL_HEX16(0x8721, nx8_bus_crc(frame, sizeof(frame)));
}
