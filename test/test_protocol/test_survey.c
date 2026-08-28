#include "unity.h"

#include "nx8_panel/nx8_survey.h"

/* A supervised keypad: the panel polls it and it answers. */
static void live_keypad(nx8_survey_t *s, uint8_t addr, int times) {
    for (int i = 0; i < times; i++) {
        nx8_survey_saw_poll(s, addr);
        nx8_survey_saw_reply(s);
    }
}

/* Enrolled but not there: polled, never answers. */
static void missing_keypad(nx8_survey_t *s, uint8_t addr, int times) {
    for (int i = 0; i < times; i++) {
        nx8_survey_saw_poll(s, addr);
        nx8_survey_saw_other(s); /* the panel moves on to something else */
    }
}

void test_address_indexing(void) {
    TEST_ASSERT_EQUAL_INT(0, nx8_addr_index(0xc0));
    TEST_ASSERT_EQUAL_INT(3, nx8_addr_index(0xd8));
    TEST_ASSERT_EQUAL_INT(7, nx8_addr_index(0xf8));
    TEST_ASSERT_EQUAL_HEX8(0xd8, nx8_addr_from_index(3));

    /* Not on the eight-step grid, or outside the range. */
    TEST_ASSERT_EQUAL_INT(-1, nx8_addr_index(0xd9));
    TEST_ASSERT_EQUAL_INT(-1, nx8_addr_index(0x08));
    TEST_ASSERT_EQUAL_INT(-1, nx8_addr_index(0x00));
}

void test_untouched_bus_is_all_free(void) {
    nx8_survey_t s;
    nx8_survey_reset(&s);

    for (int i = 0; i < NX8_ADDR_COUNT; i++) {
        TEST_ASSERT_EQUAL(NX8_ADDR_FREE, nx8_survey_state(&s, nx8_addr_from_index(i)));
    }
    TEST_ASSERT_EQUAL_HEX8(0xc0, nx8_survey_choose(&s, 0));
}

void test_answering_keypad_is_taken(void) {
    nx8_survey_t s;
    nx8_survey_reset(&s);

    live_keypad(&s, 0xc0, 4);

    TEST_ASSERT_EQUAL(NX8_ADDR_TAKEN, nx8_survey_state(&s, 0xc0));
    TEST_ASSERT_EQUAL(NX8_ADDR_FREE, nx8_survey_state(&s, 0xc8));
}

void test_silent_keypad_is_orphaned_not_free(void) {
    nx8_survey_t s;
    nx8_survey_reset(&s);

    missing_keypad(&s, 0xd0, 4);

    TEST_ASSERT_EQUAL(NX8_ADDR_ORPHANED, nx8_survey_state(&s, 0xd0));
}

/*
 * A single poll must not count. During enrolment the panel probes every
 * address in turn, and treating that as occupancy would make the whole bus
 * look full at exactly the wrong moment.
 */
void test_one_poll_is_not_enough_to_claim_occupancy(void) {
    nx8_survey_t s;
    nx8_survey_reset(&s);

    nx8_survey_saw_poll(&s, 0xc0);
    nx8_survey_saw_reply(&s);

    TEST_ASSERT_EQUAL(NX8_ADDR_FREE, nx8_survey_state(&s, 0xc0));
}

/* Matches the live capture: one keypad at 0xc0, so 0xc8 is the first gap. */
void test_picks_the_first_gap(void) {
    nx8_survey_t s;
    nx8_survey_reset(&s);

    live_keypad(&s, 0xc0, 4);

    TEST_ASSERT_EQUAL_HEX8(0xc8, nx8_survey_choose(&s, 0));
}

void test_keeps_an_address_that_is_still_ours(void) {
    nx8_survey_t s;
    nx8_survey_reset(&s);

    live_keypad(&s, 0xc0, 4);

    /* We already answer to 0xd8 and nobody else is using it. */
    TEST_ASSERT_EQUAL_HEX8(0xd8, nx8_survey_choose(&s, 0xd8));
}

/*
 * The settings-wipe case. Our old address is still supervised by the panel but
 * nothing answers, because the thing that used to answer is us. Reclaim it --
 * moving elsewhere would leave a keypad in permanent trouble on the panel.
 */
void test_reclaims_our_own_orphaned_address(void) {
    nx8_survey_t s;
    nx8_survey_reset(&s);

    live_keypad(&s, 0xc0, 4);
    missing_keypad(&s, 0xd8, 4);

    TEST_ASSERT_EQUAL(NX8_ADDR_ORPHANED, nx8_survey_state(&s, 0xd8));
    TEST_ASSERT_EQUAL_HEX8(0xd8, nx8_survey_choose(&s, 0xd8));
}

/*
 * Somebody else's missing keypad is not ours to take. Claiming it would answer
 * the panel's supervision and silence a genuine fault.
 */
void test_does_not_steal_someone_elses_orphaned_address(void) {
    nx8_survey_t s;
    nx8_survey_reset(&s);

    missing_keypad(&s, 0xc0, 4); /* somebody else's, unplugged */

    uint8_t chosen = nx8_survey_choose(&s, 0);
    TEST_ASSERT_NOT_EQUAL(0xc0, chosen);
    TEST_ASSERT_EQUAL_HEX8(0xc8, chosen);
}

void test_moves_when_our_address_was_taken_over(void) {
    nx8_survey_t s;
    nx8_survey_reset(&s);

    live_keypad(&s, 0xd8, 4); /* a real keypad now answers where we used to */

    uint8_t chosen = nx8_survey_choose(&s, 0xd8);
    TEST_ASSERT_NOT_EQUAL(0xd8, chosen);
    TEST_ASSERT_EQUAL_HEX8(0xc0, chosen);
}

void test_reports_no_address_when_the_bus_is_full(void) {
    nx8_survey_t s;
    nx8_survey_reset(&s);

    for (int i = 0; i < NX8_ADDR_COUNT; i++) live_keypad(&s, nx8_addr_from_index(i), 4);

    TEST_ASSERT_EQUAL_HEX8(0, nx8_survey_choose(&s, 0));
}

/* A reply only credits the poll immediately before it. */
void test_reply_credits_only_the_most_recent_poll(void) {
    nx8_survey_t s;
    nx8_survey_reset(&s);

    nx8_survey_saw_poll(&s, 0xc0);
    nx8_survey_saw_poll(&s, 0xc8);
    nx8_survey_saw_reply(&s); /* answers 0xc8, not 0xc0 */
    nx8_survey_saw_poll(&s, 0xc0);
    nx8_survey_saw_other(&s);
    nx8_survey_saw_poll(&s, 0xc8);
    nx8_survey_saw_reply(&s);

    TEST_ASSERT_EQUAL(NX8_ADDR_ORPHANED, nx8_survey_state(&s, 0xc0));
    TEST_ASSERT_EQUAL(NX8_ADDR_TAKEN, nx8_survey_state(&s, 0xc8));
}
