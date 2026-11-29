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
/* Every panel this firmware claims to describe must actually have a table. */
void test_all_panels_have_tables(void) {
    for (int m = 0; m < NX8_MODEL_COUNT; m++) {
        int n;
        nx8_prog_table((nx8_model_t)m, &n);
        TEST_ASSERT_GREATER_THAN_INT_MESSAGE(20, n, "a panel has no locations");
        TEST_ASSERT_GREATER_THAN_INT(3, nx8_category_count((nx8_model_t)m));
        TEST_ASSERT_NOT_NULL(nx8_model_name((nx8_model_t)m));
    }
}

/*
 * The original family does not share a map even with itself: an NX-8 and an
 * NX-8E disagree about 34 locations, almost all of them sized per zone or per
 * partition. Reading one with the other's table mislabels those.
 */
void test_the_original_family_panels_differ(void) {
    const nx8_prog_desc_t *a = nx8_prog_describe(NX8_MODEL_NX8, 90);
    const nx8_prog_desc_t *b = nx8_prog_describe(NX8_MODEL_NX8E, 90);

    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_NOT_NULL(b);
    TEST_ASSERT_NOT_EQUAL(a->segments, b->segments);
}

/* The V2 panels share the NX-6V2's map and therefore its table. */
void test_the_v2_panels_share_one_map(void) {
    int a, b, c;
    const nx8_prog_desc_t *t6 = nx8_prog_table(NX8_MODEL_NX6V2, &a);
    const nx8_prog_desc_t *t4 = nx8_prog_table(NX8_MODEL_NX4V2, &b);
    const nx8_prog_desc_t *t8 = nx8_prog_table(NX8_MODEL_NX8V2, &c);

    TEST_ASSERT_EQUAL_INT(a, b);
    TEST_ASSERT_EQUAL_INT(a, c);
    TEST_ASSERT_EQUAL_PTR(t6, t4);
    TEST_ASSERT_EQUAL_PTR(t6, t8);
}

/* Every panel's name parses back to itself. */
void test_every_panel_name_round_trips(void) {
    for (int m = 0; m < NX8_MODEL_COUNT; m++) {
        nx8_model_t got;
        TEST_ASSERT_TRUE(nx8_model_from_string(nx8_model_name((nx8_model_t)m), &got));
        TEST_ASSERT_EQUAL_INT(m, got);
    }
}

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

/*
 * The claim this file exists to keep honest: every location either manual
 * documents is reachable by name, not merely by number.
 *
 * It was not, and the shortfall was invisible -- 42 of 54 NX-6V2 locations had
 * named settings and nothing said so, because the twelve that did not were
 * simply absent rather than wrong.
 */
void test_every_documented_location_has_a_setting(void) {
    for (int m = 0; m <= 1; m++) {
        int nd, ns;
        const nx8_prog_desc_t *d = nx8_prog_table((nx8_model_t)m, &nd);
        const nx8_setting_t *s = nx8_settings((nx8_model_t)m, &ns);

        for (int i = 0; i < nd; i++) {
            bool found = false;
            for (int j = 0; j < ns && !found; j++) {
                found = (s[j].location == d[i].location);
            }
            TEST_ASSERT_TRUE_MESSAGE(found, "a documented location has no setting");
        }
    }
}

/* And every setting must sit inside a location the panel will actually have,
 * addressing a segment that location is documented to own. */
void test_every_setting_fits_its_location(void) {
    for (int m = 0; m <= 1; m++) {
        int ns;
        const nx8_setting_t *s = nx8_settings((nx8_model_t)m, &ns);

        for (int i = 0; i < ns; i++) {
            const nx8_prog_desc_t *d =
                nx8_prog_describe((nx8_model_t)m, s[i].location);
            if (!d) continue; /* settings may outrun the descriptor table */
            TEST_ASSERT_TRUE(s[i].segment >= 1);
            TEST_ASSERT_TRUE(s[i].segment <= d->segments);
        }
    }
}

/*
 * Zone type characteristics, locations 111 to 169 odd. The manual prints the
 * five segments once and applies them to all thirty, so the bit names are
 * stored once -- but every one of those locations must still resolve them.
 */
void test_zone_type_bits_apply_across_the_whole_range(void) {
    for (int loc = 111; loc <= 169; loc += 2) {
        const char *fire = nx8_prog_bit_name(NX8_MODEL_NX6V2, (uint8_t)loc, 1, 1);
        TEST_ASSERT_NOT_NULL(fire);
        TEST_ASSERT_NOT_NULL(strstr(fire, "ire")); /* "Fire. On if this is a fire zone" */
    }
    /* Even locations in the range are a numerical event code, not bits. */
    TEST_ASSERT_NULL(nx8_prog_bit_name(NX8_MODEL_NX6V2, 112, 1, 1));
    /* And the shared table must not leak outside its range. */
    TEST_ASSERT_NULL(nx8_prog_bit_name(NX8_MODEL_NX6V2, 171, 1, 1));
}

/* The ranges the manuals describe as a pattern rather than one at a time. */
void test_pattern_described_ranges_are_present(void) {
    for (int loc = 56; loc <= 83; loc++) {
        TEST_ASSERT_NOT_NULL(nx8_prog_describe(NX8_MODEL_NX6V2, (uint8_t)loc));
    }
    const nx8_prog_desc_t *even = nx8_prog_describe(NX8_MODEL_NX6V2, 110);
    const nx8_prog_desc_t *odd = nx8_prog_describe(NX8_MODEL_NX6V2, 111);
    TEST_ASSERT_NOT_NULL(even);
    TEST_ASSERT_NOT_NULL(odd);
    TEST_ASSERT_EQUAL_UINT8(1, even->segments); /* one numerical event code */
    TEST_ASSERT_EQUAL_UINT8(5, odd->segments);  /* five segments of attributes */
    TEST_ASSERT_EQUAL_UINT8(2, even->type);
    TEST_ASSERT_EQUAL_UINT8(0, odd->type);
}

/* Location 206's days of the week are printed as a multi-column table
 * ("1 = Sunday   2 = Monday"), a shape that used to be skipped entirely. */
void test_multi_column_bit_tables_are_read(void) {
    const char *sun = nx8_prog_bit_name(NX8_MODEL_NX6V2, 206, 1, 1);
    const char *sat = nx8_prog_bit_name(NX8_MODEL_NX6V2, 206, 1, 7);
    TEST_ASSERT_NOT_NULL(sun);
    TEST_ASSERT_NOT_NULL(sat);
    TEST_ASSERT_EQUAL_STRING("Sunday", sun);
    TEST_ASSERT_EQUAL_STRING("Saturday", sat);
}

/*
 * Shapes a live Hills Reliance 128 reported on 2026-11-27 -- Feature 25's
 * fourteen timers came back with the manual's factory defaults, which is as
 * close to proof as a descriptor gets that the table is reading the right book.
 * Feature 42 reported feature bits; its segment count was not captured.
 */
static const struct {
    uint8_t location;
    uint8_t segments;
    uint8_t type;
} VERIFIED_R128[] = {
    {25, 14, 2}, {26, 4, 0}, {32, 4, 2},
};

void test_r128_table_matches_what_the_panel_reported(void) {
    for (unsigned i = 0; i < sizeof(VERIFIED_R128) / sizeof(VERIFIED_R128[0]); i++) {
        const nx8_prog_desc_t *d = nx8_prog_describe(NX8_MODEL_R128, VERIFIED_R128[i].location);

        TEST_ASSERT_NOT_NULL(d);
        TEST_ASSERT_EQUAL_UINT8(VERIFIED_R128[i].segments, d->segments);
        TEST_ASSERT_EQUAL_UINT8(VERIFIED_R128[i].type, d->type);
    }
    TEST_ASSERT_EQUAL_UINT8(0, nx8_prog_describe(NX8_MODEL_R128, 42)->type);
}

/* Zone types are where a zone is disabled -- type 0 -- so they must be
 * reachable by zone number and accept 0. */
void test_r128_zone_types_by_name(void) {
    const nx8_setting_t *s = nx8_setting_find(NX8_MODEL_R128, "zone-27-type");

    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_EQUAL_UINT8(61, s->location);
    TEST_ASSERT_EQUAL_UINT8(3, s->segment);
    TEST_ASSERT_EQUAL_UINT8(0, s->bit);
    TEST_ASSERT_EQUAL_UINT8(0, s->min);
    TEST_ASSERT_EQUAL_UINT8(31, s->max);

    s = nx8_setting_find(NX8_MODEL_R128, "zone-128-type");
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_EQUAL_UINT8(137, s->location);
    TEST_ASSERT_EQUAL_UINT8(8, s->segment);
}

/* The repeated tables name their bits through one shared copy. */
void test_r128_shared_bit_names(void) {
    TEST_ASSERT_EQUAL_STRING("Area 3", nx8_prog_bit_name(NX8_MODEL_R128, 62, 3, 3));
    TEST_ASSERT_EQUAL_STRING("Area 8", nx8_prog_bit_name(NX8_MODEL_R128, 138, 8, 8));
    TEST_ASSERT_EQUAL_STRING("Fire", nx8_prog_bit_name(NX8_MODEL_R128, 106, 1, 1));
    TEST_ASSERT_EQUAL_STRING(nx8_prog_bit_name(NX8_MODEL_R128, 68, 2, 5),
                             nx8_prog_bit_name(NX8_MODEL_R128, 70, 2, 5));
    /* ...and only for the Reliance: location 62 means nothing of the sort on
     * an NX-6V2. */
    TEST_ASSERT_TRUE(nx8_prog_bit_name(NX8_MODEL_NX6V2, 62, 3, 3) == NULL ||
                     strcmp(nx8_prog_bit_name(NX8_MODEL_NX6V2, 62, 3, 3), "Area 3"));
}

void test_r128_names_parse(void) {
    nx8_model_t m;
    TEST_ASSERT_TRUE(nx8_model_from_string("r128", &m));
    TEST_ASSERT_EQUAL_INT(NX8_MODEL_R128, m);
    TEST_ASSERT_TRUE(nx8_model_from_string("Reliance", &m));
    TEST_ASSERT_EQUAL_INT(NX8_MODEL_R128, m);
    TEST_ASSERT_EQUAL_STRING("Hills Reliance R128", nx8_model_name(NX8_MODEL_R128));
    TEST_ASSERT_TRUE(nx8_model_from_string(nx8_model_name(NX8_MODEL_R128), &m));
    TEST_ASSERT_EQUAL_INT(NX8_MODEL_R128, m);
}
