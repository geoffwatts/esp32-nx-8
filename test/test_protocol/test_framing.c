/*
 * Framing rules that a capture proved and a mistake in would be silent.
 *
 * Bit 7 of the type byte means one extra header byte follows. Getting this
 * wrong does not produce an error -- it produces a message that is quietly
 * ignored, which is exactly how a supervision poll goes unanswered and lights
 * the panel's service LED for no discoverable reason.
 */

#include <unity.h>

#include "nx8_panel/nx8_logic.h"

void test_short_form_header_is_two_bytes(void) {
    TEST_ASSERT_EQUAL_INT(2, nx8_header_len(0x10)); /* supervision poll */
    TEST_ASSERT_EQUAL_INT(2, nx8_header_len(0x40)); /* ack */
    TEST_ASSERT_EQUAL_INT(2, nx8_header_len(0x51)); /* button, no source */
}

void test_long_form_header_is_three_bytes(void) {
    TEST_ASSERT_EQUAL_INT(3, nx8_header_len(0xd1)); /* button, with source */
    TEST_ASSERT_EQUAL_INT(3, nx8_header_len(0xd0)); /* code + function */
    TEST_ASSERT_EQUAL_INT(3, nx8_header_len(0x96)); /* keypad heartbeat */
}

void test_base_type_strips_the_flag(void) {
    /* The two encodings of the same Cancel press, both CRC-valid on the wire. */
    TEST_ASSERT_EQUAL_HEX8(0x51, nx8_base_type(0xd1));
    TEST_ASSERT_EQUAL_HEX8(0x51, nx8_base_type(0x51));
    TEST_ASSERT_EQUAL_HEX8(0x10, nx8_base_type(0x90));
    TEST_ASSERT_EQUAL_HEX8(0x16, nx8_base_type(0x96));
}

void test_ordinary_messages_are_printed_whole(void) {
    int from, to;
    nx8_trace_hide_range(0x18, &from, &to); /* partition status */
    TEST_ASSERT_TRUE(from >= to); /* empty range */
    nx8_trace_hide_range(0xd1, &from, &to); /* a button press carries no code */
    TEST_ASSERT_TRUE(from >= to);
}

void test_pin_echo_payload_is_hidden_entirely(void) {
    int from, to;
    nx8_trace_hide_range(0x70, &from, &to);
    TEST_ASSERT_EQUAL_INT(2, from);
    TEST_ASSERT_EQUAL_INT(NX8_TRACE_HIDE_TO_END, to);
}

/*
 * Captured: `08 d0 c0 01 01 91 65 00` -- entering programming with code 1956.
 * Index 3 is the function byte and must stay visible; 5 and 6 are the code.
 */
void test_long_form_code_bytes_are_hidden_but_the_function_is_not(void) {
    int from, to;
    nx8_trace_hide_range(0xd0, &from, &to);
    TEST_ASSERT_EQUAL_INT(5, from);
    TEST_ASSERT_EQUAL_INT(7, to);

    TEST_ASSERT_TRUE(3 < from);  /* function byte visible */
    TEST_ASSERT_TRUE(4 < from);  /* partition visible */
    TEST_ASSERT_TRUE(7 >= to);   /* trailing byte visible */
}

/* Captured: `08 50 00 01 76 98 00` -- the same message without a source byte,
 * so everything shifts down by one. */
void test_short_form_code_bytes_shift_with_the_header(void) {
    int from, to;
    nx8_trace_hide_range(0x50, &from, &to);
    TEST_ASSERT_EQUAL_INT(4, from);
    TEST_ASSERT_EQUAL_INT(6, to);
}

/* The whole point: a code must never survive into a trace line. */
void test_no_code_byte_is_ever_left_visible(void) {
    const struct { uint8_t type; int code_a, code_b; } cases[] = {
        {0xd0, 5, 6},
        {0x50, 4, 5},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        int from, to;
        nx8_trace_hide_range(cases[i].type, &from, &to);
        TEST_ASSERT_TRUE(cases[i].code_a >= from && cases[i].code_a < to);
        TEST_ASSERT_TRUE(cases[i].code_b >= from && cases[i].code_b < to);
    }
}
