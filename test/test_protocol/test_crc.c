#include "unity.h"

#include "nx8_bus/nx8_crc.h"

/*
 * Frames lifted from the capture in
 * docs/reference/NX6v2_Compatibility_and_Lessons_Learned.md, which shows real
 * traffic with its checksum bytes:
 *
 *     1c0 10 d0 91      -> message c0 10, crc d0 91
 *     108 44 00 4c a0   -> message 08 44 00, crc 4c a0
 */

void test_crc_matches_a_captured_poll(void) {
    const uint8_t poll[] = {0xc0, 0x10};
    uint16_t crc = nx8_bus_crc(poll, sizeof(poll));

    TEST_ASSERT_EQUAL_HEX8(0xd0, crc & 0xff);
    TEST_ASSERT_EQUAL_HEX8(0x91, crc >> 8);
}

void test_crc_matches_a_captured_ack(void) {
    const uint8_t ack[] = {0x08, 0x44, 0x00};
    uint16_t crc = nx8_bus_crc(ack, sizeof(ack));

    TEST_ASSERT_EQUAL_HEX8(0x4c, crc & 0xff);
    TEST_ASSERT_EQUAL_HEX8(0xa0, crc >> 8);
}

void test_crc_of_nothing_is_zero(void) {
    TEST_ASSERT_EQUAL_HEX16(0, nx8_bus_crc((const uint8_t *)"", 0));
}

/* Fletcher-16 is position dependent; a plain sum would not be. That property
 * is the whole reason it catches transposed bytes on a noisy bus. */
void test_crc_detects_transposed_bytes(void) {
    const uint8_t a[] = {0x08, 0x44, 0x00};
    const uint8_t b[] = {0x44, 0x08, 0x00};

    TEST_ASSERT_NOT_EQUAL(nx8_bus_crc(a, sizeof(a)), nx8_bus_crc(b, sizeof(b)));
}

void test_crc_detects_a_single_flipped_bit(void) {
    const uint8_t a[] = {0x08, 0xd1, 0xd8, 0x02, 0x01};
    const uint8_t b[] = {0x08, 0xd1, 0xd8, 0x03, 0x01};

    TEST_ASSERT_NOT_EQUAL(nx8_bus_crc(a, sizeof(a)), nx8_bus_crc(b, sizeof(b)));
}
