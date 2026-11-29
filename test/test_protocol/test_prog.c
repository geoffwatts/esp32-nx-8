/*
 * Installer programming, against frames captured from a live NX-6v2.
 *
 * The dangerous property here is that a reply is an eight-byte window into the
 * panel's configuration memory rather than a location, so its tail belongs to
 * the locations that follow -- and a write stores the whole window. Getting
 * that wrong overwrites neighbouring settings silently, and location 42 is the
 * go-to-program code.
 */

#include <string.h>

#include <unity.h>

#include "nx8_panel/nx8_logic.h"

/* c0 e0 08 | 00 17 04 77 88 e0 12 00 1e 3c 1e -- location 23, five segments of
 * feature-selection data, verified against the keypad's own LEDs. */
static const uint8_t LOC23[] = {0x00, 0x17, 0x04, 0x77, 0x88, 0xe0, 0x12, 0x00,
                                0x1e, 0x3c, 0x1e};

/* c0 e0 08 | 00 26 20 03 23 1e 05 3c 08 00 05 -- location 38, one numerical
 * segment holding 3, then locations 39 and 40 spilling into the tail. */
static const uint8_t LOC38[] = {0x00, 0x26, 0x20, 0x03, 0x23, 0x1e, 0x05, 0x3c,
                                0x08, 0x00, 0x05};

void test_parses_a_feature_selection_location(void) {
    nx8_prog_location_t loc;
    TEST_ASSERT_TRUE(nx8_prog_parse(LOC23, sizeof(LOC23), &loc));

    TEST_ASSERT_EQUAL_UINT8(0x00, loc.module);
    TEST_ASSERT_EQUAL_UINT8(23, loc.location);
    TEST_ASSERT_EQUAL_INT(NX8_PROG_FEATURE, loc.type);
    TEST_ASSERT_EQUAL_INT(5, loc.segments);

    /* The five segments read off the keypad LEDs, byte for byte. */
    TEST_ASSERT_EQUAL_HEX8(0x77, loc.data[0]);
    TEST_ASSERT_EQUAL_HEX8(0x88, loc.data[1]);
    TEST_ASSERT_EQUAL_HEX8(0xe0, loc.data[2]);
    TEST_ASSERT_EQUAL_HEX8(0x12, loc.data[3]);
    TEST_ASSERT_EQUAL_HEX8(0x00, loc.data[4]);
}

void test_parses_a_numeric_location(void) {
    nx8_prog_location_t loc;
    TEST_ASSERT_TRUE(nx8_prog_parse(LOC38, sizeof(LOC38), &loc));

    TEST_ASSERT_EQUAL_UINT8(38, loc.location);
    TEST_ASSERT_EQUAL_INT(NX8_PROG_NUMERIC, loc.type);
    TEST_ASSERT_EQUAL_INT(1, loc.segments);
    TEST_ASSERT_EQUAL_HEX8(0x03, loc.data[0]);
}

void test_rejects_a_truncated_reply(void) {
    nx8_prog_location_t loc;
    TEST_ASSERT_FALSE(nx8_prog_parse(LOC38, 5, &loc));
}

void test_builds_the_captured_read_request(void) {
    uint8_t out[2];
    TEST_ASSERT_EQUAL_INT(2, nx8_prog_build_read(0, 38, out));
    /* Captured: 08 a0 c0 | 00 26 */
    TEST_ASSERT_EQUAL_HEX8(0x00, out[0]);
    TEST_ASSERT_EQUAL_HEX8(0x26, out[1]);
}

/*
 * The captured write that actually changed something: location 38 from 3 to 4,
 * `08 e0 c0 | 20 26 20 04 23 1e 05 3c 08 00 05`. Reproducing it byte for byte
 * is the point -- this is the message that modifies an alarm panel.
 */
void test_builds_the_captured_write(void) {
    nx8_prog_location_t loc;
    uint8_t out[3 + NX8_PROG_WINDOW];

    TEST_ASSERT_TRUE(nx8_prog_parse(LOC38, sizeof(LOC38), &loc));
    TEST_ASSERT_TRUE(nx8_prog_set_segment(&loc, 0, 4));
    TEST_ASSERT_EQUAL_INT(11, nx8_prog_build_write(&loc, out));

    static const uint8_t want[] = {0x20, 0x26, 0x20, 0x04, 0x23, 0x1e,
                                   0x05, 0x3c, 0x08, 0x00, 0x05};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, out, sizeof(want));
}

/* A write must carry the window back unchanged apart from the edit -- the tail
 * is the neighbouring locations, and the panel stores all of it. */
void test_a_write_preserves_the_spillover_tail(void) {
    nx8_prog_location_t loc;
    uint8_t out[3 + NX8_PROG_WINDOW];

    TEST_ASSERT_TRUE(nx8_prog_parse(LOC38, sizeof(LOC38), &loc));
    TEST_ASSERT_TRUE(nx8_prog_set_segment(&loc, 0, 0xff));
    nx8_prog_build_write(&loc, out);

    /* Bytes 4.. are locations 39 and 40 and must be untouched. */
    TEST_ASSERT_EQUAL_HEX8_ARRAY(&LOC38[4], &out[4], NX8_PROG_WINDOW - 1);
}

/*
 * Location 38 owns one byte of its window; the other seven are locations 39 and
 * 40. Editing those through this location would corrupt a neighbour without
 * anyone asking to touch it.
 */
void test_refuses_to_edit_the_neighbours(void) {
    nx8_prog_location_t loc;
    TEST_ASSERT_TRUE(nx8_prog_parse(LOC38, sizeof(LOC38), &loc));

    TEST_ASSERT_TRUE(nx8_prog_set_segment(&loc, 0, 9));
    for (int seg = 1; seg < NX8_PROG_WINDOW; seg++) {
        TEST_ASSERT_FALSE(nx8_prog_set_segment(&loc, seg, 9));
    }
    TEST_ASSERT_FALSE(nx8_prog_set_segment(&loc, -1, 9));
}

/* A location with five segments accepts edits to exactly those five. */
void test_segment_bounds_follow_the_location(void) {
    nx8_prog_location_t loc;
    TEST_ASSERT_TRUE(nx8_prog_parse(LOC23, sizeof(LOC23), &loc));

    for (int seg = 0; seg < 5; seg++) {
        TEST_ASSERT_TRUE(nx8_prog_set_segment(&loc, seg, 0x5a));
    }
    TEST_ASSERT_FALSE(nx8_prog_set_segment(&loc, 5, 0x5a));
}

/* Round trip: what we parse and rebuild unedited must be what we received. */
void test_an_unedited_round_trip_is_byte_identical(void) {
    nx8_prog_location_t loc;
    uint8_t out[3 + NX8_PROG_WINDOW];

    TEST_ASSERT_TRUE(nx8_prog_parse(LOC23, sizeof(LOC23), &loc));
    nx8_prog_build_write(&loc, out);

    TEST_ASSERT_EQUAL_HEX8(0x17, out[1]);        /* same location */
    TEST_ASSERT_EQUAL_HEX8(0x04, out[2]);        /* same type and size */
    TEST_ASSERT_EQUAL_HEX8_ARRAY(&LOC23[3], &out[3], NX8_PROG_WINDOW);
}

/* ------------------------------------------------- the locked locations */

/*
 * Locations 42 and 43 are the go-to-program code and its authorisation. Not
 * secret -- anything on the bus reads location 42 without a credential -- but
 * the only way into keypad programming, with no recovery from the keypad if
 * they are lost.
 *
 * This was enforced in `prog set` and `prog bit` and missed in `config set`,
 * which is the command anyone would actually use, and the gap survived two
 * confident claims that the locations were refused. The rule lives in one
 * place now and this test is what keeps it there.
 */
void test_the_program_code_locations_are_locked(void) {
    for (int m = 0; m < NX8_MODEL_COUNT; m++) {
        if (m == NX8_MODEL_R128) continue;
        TEST_ASSERT_TRUE(nx8_prog_location_locked((nx8_model_t)m, 42));
        TEST_ASSERT_TRUE(nx8_prog_location_locked((nx8_model_t)m, 43));
    }
}

void test_ordinary_locations_are_not_locked(void) {
    const uint8_t open[] = {0, 23, 24, 25, 38, 39, 40, 41, 44, 110, 111, 206};
    for (unsigned i = 0; i < sizeof(open) / sizeof(open[0]); i++) {
        TEST_ASSERT_FALSE(nx8_prog_location_locked(NX8_MODEL_NX6V2, open[i]));
        TEST_ASSERT_FALSE(nx8_prog_location_locked(NX8_MODEL_NX8, open[i]));
    }
}

/*
 * The Reliance keeps the go-to-program code in Feature 1 and its authorisation
 * in Feature 2. Its 42 and 43 are area 3 options and timers. A lock that only
 * knew the NetworX numbers would guard two harmless settings and leave the
 * real credential writable.
 */
void test_the_reliance_locks_its_own_program_code(void) {
    TEST_ASSERT_TRUE(nx8_prog_location_locked(NX8_MODEL_R128, 1));
    TEST_ASSERT_TRUE(nx8_prog_location_locked(NX8_MODEL_R128, 2));
    TEST_ASSERT_FALSE(nx8_prog_location_locked(NX8_MODEL_R128, 42));
    TEST_ASSERT_FALSE(nx8_prog_location_locked(NX8_MODEL_R128, 43));
    TEST_ASSERT_FALSE(nx8_prog_location_locked(NX8_MODEL_R128, 61));
}

/*
 * A window is eight bytes; a location may declare more segments than that.
 * Reading segment 9 out of an eight-byte array reported whatever followed it
 * as a value -- location 40's fourteen segments printed three bytes of the
 * neighbouring location as plausible-looking timer settings.
 */
void test_parse_records_how_much_was_fetched(void) {
    nx8_prog_location_t loc;
    TEST_ASSERT_TRUE(nx8_prog_parse(LOC38, sizeof(LOC38), &loc));
    TEST_ASSERT_EQUAL_INT(NX8_PROG_WINDOW, loc.have);
    TEST_ASSERT_TRUE(loc.have <= NX8_PROG_MAX_SEGMENTS);
}

/* Location 40 declares fourteen segments in three bits of its descriptor
 * (0x2d: type 2, count 13+1), which is more than one window holds. */
void test_a_long_location_declares_more_than_one_window(void) {
    /* c0 e0 08 | 00 28 2d 1e 05 3c 08 00 05 05 0f */
    static const uint8_t LOC40[] = {0x00, 0x28, 0x2d, 0x1e, 0x05, 0x3c, 0x08,
                                    0x00, 0x05, 0x05, 0x0f};
    nx8_prog_location_t loc;

    TEST_ASSERT_TRUE(nx8_prog_parse(LOC40, sizeof(LOC40), &loc));
    TEST_ASSERT_EQUAL_INT(14, loc.segments);
    TEST_ASSERT_EQUAL_INT(NX8_PROG_WINDOW, loc.have);
    TEST_ASSERT_TRUE(loc.segments > loc.have); /* needs a continuation */
    TEST_ASSERT_TRUE(loc.segments <= NX8_PROG_MAX_SEGMENTS);
}

/* Editing must stay inside the location's own segments regardless. */
void test_set_segment_still_refuses_past_the_window(void) {
    nx8_prog_location_t loc;
    TEST_ASSERT_TRUE(nx8_prog_parse(LOC23, sizeof(LOC23), &loc));
    TEST_ASSERT_FALSE(nx8_prog_set_segment(&loc, NX8_PROG_WINDOW, 1));
    TEST_ASSERT_FALSE(nx8_prog_set_segment(&loc, NX8_PROG_MAX_SEGMENTS, 1));
}

/*
 * User 1 is normally the master code -- the one that opens user programming at
 * the keypad. The rule lives beside the write rather than in the console, which
 * is what went wrong with the equivalent rule for the go-to-program code: it
 * was written into two console commands, forgotten in the third, and there is a
 * screen now as well.
 */
void test_the_master_user_slot_is_locked(void) {
    TEST_ASSERT_TRUE(nx8_user_locked(1));
}

void test_ordinary_user_slots_are_not_locked(void) {
    for (uint8_t u = 2; u <= 40; u++) {
        TEST_ASSERT_FALSE(nx8_user_locked(u));
    }
}
