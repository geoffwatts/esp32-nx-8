/*
 * The programming location tables, and the reason there are two of them.
 *
 * The NX-8 and NX-6V2 do not share a location map. Decoding a location against
 * the wrong manual mislabels it, and writing to it changes a setting nobody
 * asked to change -- on a live alarm panel, with no undo.
 */

#include <string.h>

#include <unity.h>

#include "nx8_panel/nx8_prog_table.h"

/*
 * Shapes this firmware has actually read back from an NX-6V2. The panel states
 * each location's segment count and data type in its descriptor byte, so these
 * are not transcribed from the manual -- they are what the hardware said, and
 * they are what the extracted table has to agree with.
 */
static const struct {
    uint8_t location;
    uint8_t segments;
    uint8_t type;
} VERIFIED_NX6V2[] = {
    {23, 5, 0}, {25, 8, 2}, {26, 8, 0}, {27, 8, 2}, {28, 8, 0},
    {37, 7, 0}, {38, 1, 2}, {39, 1, 0}, {40, 14, 2}, {41, 1, 0},
};

void test_table_matches_what_the_panel_reported(void) {
    for (unsigned i = 0; i < sizeof(VERIFIED_NX6V2) / sizeof(VERIFIED_NX6V2[0]); i++) {
        const nx8_prog_desc_t *d =
            nx8_prog_describe(NX8_MODEL_NX6V2, VERIFIED_NX6V2[i].location);

        TEST_ASSERT_NOT_NULL(d);
        TEST_ASSERT_EQUAL_UINT8(VERIFIED_NX6V2[i].segments, d->segments);
        TEST_ASSERT_EQUAL_UINT8(VERIFIED_NX6V2[i].type, d->type);
    }
}

/* Spot checks with names, so a mangled extraction is visible rather than just
 * structurally plausible. */
void test_known_nx6v2_locations(void) {
    const nx8_prog_desc_t *d = nx8_prog_describe(NX8_MODEL_NX6V2, 38);
    TEST_ASSERT_NOT_NULL(d);
    TEST_ASSERT_NOT_NULL(strstr(d->name, "winger")); /* Swinger shutdown count */

    d = nx8_prog_describe(NX8_MODEL_NX6V2, 40);
    TEST_ASSERT_NOT_NULL(d);
    TEST_ASSERT_EQUAL_UINT8(14, d->segments);
}

/* The whole reason the tables are separate. */
void test_the_two_panels_disagree(void) {
    int n6, n8;
    nx8_prog_table(NX8_MODEL_NX6V2, &n6);
    nx8_prog_table(NX8_MODEL_NX8, &n8);

    TEST_ASSERT_GREATER_THAN_INT(20, n6);
    TEST_ASSERT_GREATER_THAN_INT(20, n8);
    TEST_ASSERT_NOT_EQUAL(n6, n8);

    /* Location 24 is entry/exit times on the NX-6V2. Whatever the NX-8 calls
     * location 24, it is not that, so the two tables must not be interchanged. */
    const nx8_prog_desc_t *a = nx8_prog_describe(NX8_MODEL_NX6V2, 24);
    const nx8_prog_desc_t *b = nx8_prog_describe(NX8_MODEL_NX8, 24);
    if (a && b) TEST_ASSERT_TRUE(strcmp(a->name, b->name) != 0);
}

void test_every_entry_is_plausible(void) {
    for (int m = 0; m <= 1; m++) {
        int n;
        const nx8_prog_desc_t *t = nx8_prog_table((nx8_model_t)m, &n);
        for (int i = 0; i < n; i++) {
            /* A location with no segments, or more than the panel's own
             * descriptor nibble can express, means a botched extraction. */
            TEST_ASSERT_GREATER_THAN_UINT8(0, t[i].segments);
            TEST_ASSERT_LESS_OR_EQUAL_UINT8(20, t[i].segments);
            TEST_ASSERT_TRUE(t[i].type == 0 || t[i].type == 2);
            TEST_ASSERT_NOT_NULL(t[i].name);
            TEST_ASSERT_TRUE(strlen(t[i].name) > 2);
        }
    }
}

void test_table_is_sorted_and_unique(void) {
    for (int m = 0; m <= 1; m++) {
        int n;
        const nx8_prog_desc_t *t = nx8_prog_table((nx8_model_t)m, &n);
        for (int i = 1; i < n; i++) {
            TEST_ASSERT_GREATER_THAN_UINT8(t[i - 1].location, t[i].location);
        }
    }
}

void test_unknown_locations_return_null(void) {
    TEST_ASSERT_NULL(nx8_prog_describe(NX8_MODEL_NX6V2, 250));
    TEST_ASSERT_NULL(nx8_prog_describe(NX8_MODEL_NX8, 250));
}

void test_model_names_round_trip(void) {
    nx8_model_t m;

    TEST_ASSERT_TRUE(nx8_model_from_string("nx-8", &m));
    TEST_ASSERT_EQUAL_INT(NX8_MODEL_NX8, m);
    TEST_ASSERT_TRUE(nx8_model_from_string("NX6V2", &m));
    TEST_ASSERT_EQUAL_INT(NX8_MODEL_NX6V2, m);
    TEST_ASSERT_FALSE(nx8_model_from_string("nx-16", &m));
    TEST_ASSERT_FALSE(nx8_model_from_string(NULL, &m));

    TEST_ASSERT_EQUAL_STRING("NX-8", nx8_model_name(NX8_MODEL_NX8));
    TEST_ASSERT_EQUAL_STRING("NX-6V2", nx8_model_name(NX8_MODEL_NX6V2));
}

/*
 * Bit meanings, checked against a segment this firmware has actually read.
 * Location 23 segment 1 came back 0x77 from a live NX-6V2, and the keypad LEDs
 * confirmed it independently: bits 1, 2, 3, 5, 6 and 7 on.
 */
void test_bit_names_match_the_manual(void) {
    const char *b1 = nx8_prog_bit_name(NX8_MODEL_NX6V2, 23, 1, 1);
    const char *b4 = nx8_prog_bit_name(NX8_MODEL_NX6V2, 23, 1, 4);
    const char *b8 = nx8_prog_bit_name(NX8_MODEL_NX6V2, 23, 1, 8);

    TEST_ASSERT_NOT_NULL(b1);
    TEST_ASSERT_NOT_NULL(strstr(b1, "quick arm"));
    TEST_ASSERT_NOT_NULL(b4);
    TEST_ASSERT_NOT_NULL(strstr(b4, "silent keypad panic"));
    TEST_ASSERT_NOT_NULL(b8);
    TEST_ASSERT_NOT_NULL(strstr(b8, "tamper"));
}

/* Location 39 bit 8 is the expander-troubled sounder -- the setting that
 * decides whether this device's own bus behaviour makes the keypad complain. */
void test_expander_trouble_bit_is_documented(void) {
    const char *s = nx8_prog_bit_name(NX8_MODEL_NX6V2, 39, 1, 8);
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_NOT_NULL(strstr(s, "xpander"));
}

/* Both panels carry bit text, and it is not shared between them. */
void test_both_panels_have_bit_text(void) {
    TEST_ASSERT_NOT_NULL(nx8_prog_bit_name(NX8_MODEL_NX8, 4, 1, 1));
    TEST_ASSERT_NOT_NULL(nx8_prog_bit_name(NX8_MODEL_NX6V2, 23, 1, 1));
}

void test_undocumented_bits_return_null(void) {
    TEST_ASSERT_NULL(nx8_prog_bit_name(NX8_MODEL_NX6V2, 250, 1, 1));
    TEST_ASSERT_NULL(nx8_prog_bit_name(NX8_MODEL_NX6V2, 23, 1, 99));
    TEST_ASSERT_NULL(nx8_prog_bit_name(NX8_MODEL_NX6V2, 23, 99, 1));
}

/* ------------------------------------------------------ named settings */

/*
 * Ranges matter more than names here: a range that is wrong in the permissive
 * direction lets a value onto an alarm panel that the panel will not take, and
 * one that is wrong the other way silently forbids a legal setting. These four
 * are quoted in the NX-6V2 manual as "valid entries 30 to 255" and "45 to 255".
 */
void test_entry_and_exit_time_ranges(void) {
    const struct { const char *name; uint8_t lo, hi; } want[] = {
        {"entry-time-1", 30, 255}, {"exit-time-1", 45, 255},
        {"entry-time-2", 30, 255}, {"exit-time-2", 45, 255},
    };
    for (unsigned i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
        const nx8_setting_t *s = nx8_setting_find(NX8_MODEL_NX6V2, want[i].name);
        TEST_ASSERT_NOT_NULL(s);
        TEST_ASSERT_EQUAL_UINT8(24, s->location);
        TEST_ASSERT_EQUAL_UINT8(0, s->bit); /* a whole numerical segment */
        TEST_ASSERT_EQUAL_UINT8(want[i].lo, s->min);
        TEST_ASSERT_EQUAL_UINT8(want[i].hi, s->max);
    }
}

/* Siren time is "1 to 254" -- neither bound is the lazy 0..255 default, so it
 * proves the range really came from the manual. */
void test_siren_time_range_is_not_the_default(void) {
    const nx8_setting_t *s = nx8_setting_find(NX8_MODEL_NX6V2, "siren-time-minutes");
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_EQUAL_UINT8(40, s->location);
    TEST_ASSERT_EQUAL_UINT8(4, s->segment);
    TEST_ASSERT_EQUAL_UINT8(1, s->min);
    TEST_ASSERT_EQUAL_UINT8(254, s->max);
}

/* A bit setting points at a bit; a numeric one does not. */
void test_bit_settings_resolve_to_the_right_bit(void) {
    const nx8_setting_t *s = nx8_setting_find(NX8_MODEL_NX6V2, "quick-arm");
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_EQUAL_UINT8(23, s->location);
    TEST_ASSERT_EQUAL_UINT8(1, s->segment);
    TEST_ASSERT_EQUAL_UINT8(1, s->bit);
}

void test_setting_names_are_unique_and_findable(void) {
    for (int m = 0; m <= 1; m++) {
        int n;
        const nx8_setting_t *t = nx8_settings((nx8_model_t)m, &n);
        TEST_ASSERT_GREATER_THAN_INT(100, n);
        for (int i = 0; i < n; i++) {
            /* Every entry must be reachable by its own name, which fails if
             * the generator ever emits a duplicate slug. */
            TEST_ASSERT_EQUAL_PTR(&t[i], nx8_setting_find((nx8_model_t)m, t[i].name));
            TEST_ASSERT_TRUE(strlen(t[i].name) > 1);
            TEST_ASSERT_TRUE(t[i].segment >= 1);
            if (t[i].bit) TEST_ASSERT_TRUE(t[i].bit <= 8);
            else TEST_ASSERT_TRUE(t[i].min <= t[i].max);
        }
    }
}

void test_lookup_is_case_insensitive_and_safe(void) {
    TEST_ASSERT_NOT_NULL(nx8_setting_find(NX8_MODEL_NX6V2, "QUICK-ARM"));
    TEST_ASSERT_NULL(nx8_setting_find(NX8_MODEL_NX6V2, "no-such-setting"));
    TEST_ASSERT_NULL(nx8_setting_find(NX8_MODEL_NX6V2, NULL));
}
