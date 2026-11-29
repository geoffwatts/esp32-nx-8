#include "unity.h"

#include <string.h>

#include "nx8_panel/nx8_logic.h"

/*
 * A partition status message (type 0x18): address, type, partition number,
 * then the condition flag bytes. Only armed / alarm / stay / ready / stable are
 * confirmed against hardware -- see the note in nx8_logic.h.
 */
static void make_message(uint8_t *msg, uint8_t f1, uint8_t f2, uint8_t f3, uint8_t f5) {
    memset(msg, 0, 10);
    msg[0] = 0x00; /* broadcast */
    msg[1] = 0x18;
    msg[2] = 0x00; /* partition 1 */
    msg[3] = f1;
    msg[4] = f2;
    msg[5] = f3;
    msg[8] = f5;
}

void test_disarmed_and_ready(void) {
    uint8_t msg[10];
    nx8_partition_t p;

    make_message(msg, 0x00, 0x00, 0x00, 0x04); /* ready to arm */
    nx8_parse_partition(msg, &p);

    TEST_ASSERT_FALSE(p.armed);
    TEST_ASSERT_TRUE(p.ready_to_arm);
    TEST_ASSERT_TRUE(p.stable);
    TEST_ASSERT_EQUAL(NX8_ARM_DISARMED, nx8_state_from_partition(&p));
    TEST_ASSERT_EQUAL_INT(NX8_TGT_OFF, nx8_target_from_partition(&p));
}

void test_armed_away(void) {
    uint8_t msg[10];
    nx8_partition_t p;

    make_message(msg, 0x40, 0x00, 0x00, 0x00); /* armed, not stay */
    nx8_parse_partition(msg, &p);

    TEST_ASSERT_TRUE(p.armed);
    TEST_ASSERT_FALSE(p.stay);
    TEST_ASSERT_EQUAL(NX8_ARM_ARMED_AWAY, nx8_state_from_partition(&p));
    TEST_ASSERT_EQUAL_INT(NX8_TGT_AWAY, nx8_target_from_partition(&p));
}

void test_armed_stay(void) {
    uint8_t msg[10];
    nx8_partition_t p;

    make_message(msg, 0x40, 0x00, 0x04, 0x00); /* armed + entryguard */
    nx8_parse_partition(msg, &p);

    TEST_ASSERT_EQUAL(NX8_ARM_ARMED_STAY, nx8_state_from_partition(&p));
    TEST_ASSERT_EQUAL_INT(NX8_TGT_STAY, nx8_target_from_partition(&p));
}

/* An alarm outranks everything: whatever else the panel says, this is what the
 * user and Home Assistant need to see. */
void test_alarm_wins_over_armed_state(void) {
    uint8_t msg[10];
    nx8_partition_t p;

    make_message(msg, 0x40, 0x01, 0x04, 0x00);
    nx8_parse_partition(msg, &p);

    TEST_ASSERT_TRUE(p.alarm);
    TEST_ASSERT_EQUAL(NX8_ARM_TRIGGERED, nx8_state_from_partition(&p));
}

void test_entry_delay_reports_pending(void) {
    uint8_t msg[10];
    nx8_partition_t p;

    make_message(msg, 0x40, 0x00, 0x10, 0x00); /* armed + entry */
    nx8_parse_partition(msg, &p);

    TEST_ASSERT_EQUAL(NX8_ARM_PENDING, nx8_state_from_partition(&p));
}

void test_exit_delay_reports_arming(void) {
    uint8_t msg[10];
    nx8_partition_t p;

    make_message(msg, 0x40, 0x00, 0x40, 0x00); /* exit1 */
    nx8_parse_partition(msg, &p);

    TEST_ASSERT_EQUAL(NX8_ARM_ARMING, nx8_state_from_partition(&p));
}

/*
 * The acceptance beep and "valid code accepted" both mean the panel is
 * mid-transition. Trusting the armed bit during that window is what makes a
 * command bounce back to the state it just left.
 */
void test_transition_flags_clear_stable(void) {
    uint8_t msg[10];
    nx8_partition_t p;

    make_message(msg, 0x40, 0x00, 0x00, 0x80); /* tone on */
    nx8_parse_partition(msg, &p);
    TEST_ASSERT_FALSE(p.stable);

    make_message(msg, 0x40, 0x00, 0x00, 0x10); /* valid code accepted */
    nx8_parse_partition(msg, &p);
    TEST_ASSERT_FALSE(p.stable);

    make_message(msg, 0x40, 0x00, 0x00, 0x04); /* just ready to arm */
    nx8_parse_partition(msg, &p);
    TEST_ASSERT_TRUE(p.stable);
}

/* Only bits 0-5 of the first payload byte are confirmed; the reference
 * firmware never read further. */
void test_zone_bitmap_first_byte(void) {
    uint8_t msg[8];

    memset(msg, 0, sizeof(msg));
    msg[1] = 0x04;
    msg[2] = 0x05; /* zones 1 and 3 */

    TEST_ASSERT_EQUAL_HEX64(0x05, nx8_zone_bitmap(msg, 8));
}

void test_zone_bitmap_respects_the_zone_count(void) {
    uint8_t msg[8];

    memset(msg, 0, sizeof(msg));
    msg[2] = 0xff;

    TEST_ASSERT_EQUAL_HEX64(0x0f, nx8_zone_bitmap(msg, 4));
    TEST_ASSERT_EQUAL_HEX64(0xff, nx8_zone_bitmap(msg, 8));
}

void test_zone_bitmap_stops_at_zone_48(void) {
    const uint8_t msg[] = {0, 4, 0, 0, 0, 0, 0, 0x80, 0xff, 0xff};
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(1) << 47, nx8_zone_bitmap(msg, NX8_MAX_ZONES));
}

void test_zone_bank_decodes_zone_96_bypass_and_clear(void) {
    const uint8_t bypass[] = {0x0b, 0, 0, 0, 0x80, 0, 0, 0, 0, 0};
    const uint8_t clear[] = {0x0b, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    nx8_zone_bank_t report;

    TEST_ASSERT_TRUE(nx8_parse_zone_bank(bypass, sizeof(bypass), &report));
    TEST_ASSERT_EQUAL_UINT8(11, report.bank);
    TEST_ASSERT_EQUAL_HEX8(0, report.active);
    TEST_ASSERT_EQUAL_HEX8(0x80, report.bypassed);
    TEST_ASSERT_TRUE(nx8_parse_zone_bank(clear, sizeof(clear), &report));
    TEST_ASSERT_EQUAL_HEX8(0, report.active);
    TEST_ASSERT_EQUAL_HEX8(0, report.bypassed);
}

void test_zone_bank_accepts_zone_128_and_rejects_invalid_reports(void) {
    uint8_t payload[] = {15, 0x80, 0, 0, 0, 0, 0, 0, 0, 0};
    nx8_zone_bank_t report;

    TEST_ASSERT_TRUE(nx8_parse_zone_bank(payload, sizeof(payload), &report));
    TEST_ASSERT_EQUAL_UINT8(15, report.bank);
    TEST_ASSERT_EQUAL_HEX8(0x80, report.active);
    TEST_ASSERT_FALSE(nx8_parse_zone_bank(NULL, sizeof(payload), &report));
    TEST_ASSERT_FALSE(nx8_parse_zone_bank(payload, sizeof(payload), NULL));
    TEST_ASSERT_FALSE(nx8_parse_zone_bank(payload, sizeof(payload) - 1, &report));
    TEST_ASSERT_FALSE(nx8_parse_zone_bank(payload, sizeof(payload) + 1, &report));
    payload[0] = 16;
    TEST_ASSERT_FALSE(nx8_parse_zone_bank(payload, sizeof(payload), &report));
}

void test_ha_state_names_are_the_ones_home_assistant_expects(void) {
    TEST_ASSERT_EQUAL_STRING("disarmed", nx8_arm_state_ha(NX8_ARM_DISARMED));
    TEST_ASSERT_EQUAL_STRING("armed_away", nx8_arm_state_ha(NX8_ARM_ARMED_AWAY));
    TEST_ASSERT_EQUAL_STRING("armed_home", nx8_arm_state_ha(NX8_ARM_ARMED_STAY));
    TEST_ASSERT_EQUAL_STRING("arming", nx8_arm_state_ha(NX8_ARM_ARMING));
    TEST_ASSERT_EQUAL_STRING("pending", nx8_arm_state_ha(NX8_ARM_PENDING));
    TEST_ASSERT_EQUAL_STRING("triggered", nx8_arm_state_ha(NX8_ARM_TRIGGERED));
    TEST_ASSERT_EQUAL_STRING("unavailable", nx8_arm_state_ha(NX8_ARM_UNKNOWN));
}
