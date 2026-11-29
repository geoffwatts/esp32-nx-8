#include "nx8_panel/nx8_logic.h"
#include "unity.h"

void test_r128_history_reads_the_advertised_index(void) {
    uint8_t cursor[] = {2, 0, 1, 0x99};
    uint8_t index;
    TEST_ASSERT_TRUE(nx8_r128_event_cursor(cursor, sizeof(cursor), &index));
    TEST_ASSERT_EQUAL_UINT8(0x99, index);
    cursor[3] = 0;
    TEST_ASSERT_TRUE(nx8_r128_event_cursor(cursor, sizeof(cursor), &index));
    TEST_ASSERT_EQUAL_UINT8(0, index);
    TEST_ASSERT_FALSE(nx8_r128_event_cursor(cursor, sizeof(cursor) - 1, &index));
    cursor[2] = 0;
    TEST_ASSERT_FALSE(nx8_r128_event_cursor(cursor, sizeof(cursor), &index));
}

void test_r128_history_decodes_touchnav_entries(void) {
    const uint8_t open[] = {1, 0x99, 0xa8, 0x00, 0x88, 0x03, 0x22};
    const uint8_t close[] = {1, 0x96, 0xf9, 0x61, 0x88, 0x03, 0x1a};
    const uint8_t oldest[] = {1, 0x9a, 0xa8, 0x00, 0x6b, 0x15, 0x1e};
    nx8_panel_event_t event;
    TEST_ASSERT_TRUE(nx8_r128_event_parse(open, sizeof(open), &event));
    TEST_ASSERT_EQUAL_UINT8(0x99, event.index);
    TEST_ASSERT_EQUAL_UINT8(40, event.type & 0x7f);
    TEST_ASSERT_EQUAL_UINT8(0, event.subject);
    TEST_ASSERT_EQUAL_UINT8(12, event.month);
    TEST_ASSERT_EQUAL_UINT8(1, event.day);
    TEST_ASSERT_EQUAL_UINT8(8, event.hour);
    TEST_ASSERT_EQUAL_UINT8(34, event.minute);

    TEST_ASSERT_TRUE(nx8_r128_event_parse(close, sizeof(close), &event));
    TEST_ASSERT_EQUAL_UINT8(121, event.type & 0x7f);
    TEST_ASSERT_EQUAL_UINT8(97, event.subject);
    TEST_ASSERT_EQUAL_UINT8(26, event.minute);

    TEST_ASSERT_TRUE(nx8_r128_event_parse(oldest, sizeof(oldest), &event));
    TEST_ASSERT_EQUAL_UINT8(11, event.month);
    TEST_ASSERT_EQUAL_UINT8(10, event.day);
    TEST_ASSERT_EQUAL_UINT8(11, event.hour);
    TEST_ASSERT_EQUAL_UINT8(30, event.minute);
    TEST_ASSERT_FALSE(nx8_r128_event_parse(open, sizeof(open) - 1, &event));
}

void test_r128_history_rejects_invalid_entries(void) {
    uint8_t record[] = {0, 0x99, 0xa8, 0x00, 0x88, 0x03, 0x22};
    nx8_panel_event_t event;
    TEST_ASSERT_FALSE(nx8_r128_event_parse(record, sizeof(record), &event)); /* selector */
    record[0] = 1;
    record[6] = 60;
    TEST_ASSERT_FALSE(nx8_r128_event_parse(record, sizeof(record), &event)); /* minute */
    record[6] = 0;
    record[5] = 1;
    TEST_ASSERT_FALSE(nx8_r128_event_parse(record, sizeof(record), &event)); /* day */
}

void test_r128_history_payload_is_hidden_in_traces(void) {
    int from, to;
    nx8_trace_hide_range(0x63, &from, &to);
    TEST_ASSERT_EQUAL_INT(2, from);
    TEST_ASSERT_EQUAL_INT(NX8_TRACE_HIDE_TO_END, to);
}
