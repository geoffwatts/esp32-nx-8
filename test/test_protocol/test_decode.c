#include "unity.h"

#include <string.h>

#include "nx8_bus/nx8_decode.h"

#define BIT_TICKS 250

static uint16_t g_symbols[16];
static int g_count;

static void capture(uint16_t symbol, void *user) {
    (void)user;
    if (g_count < (int)(sizeof(g_symbols) / sizeof(g_symbols[0]))) g_symbols[g_count++] = symbol;
}

static nx8_decoder_t make_decoder(bool inverted) {
    nx8_decoder_t d;
    g_count = 0;
    memset(g_symbols, 0, sizeof(g_symbols));
    nx8_decode_init(&d, BIT_TICKS, inverted, capture, NULL);
    return d;
}

/** Clock one 9-bit value in as the wire would carry it: start low, nine data
 *  bits least-significant first, stop high. One run per bit, unmerged. */
static void feed_symbol(nx8_decoder_t *d, uint16_t value) {
    nx8_decode_run(d, 0, BIT_TICKS); /* start */
    for (int i = 0; i < 9; i++) nx8_decode_run(d, (value >> i) & 1, BIT_TICKS);
    nx8_decode_run(d, 1, BIT_TICKS); /* stop */
}

void test_decodes_a_single_symbol(void) {
    nx8_decoder_t d = make_decoder(false);

    feed_symbol(&d, 0x1c0);

    TEST_ASSERT_EQUAL_INT(1, g_count);
    TEST_ASSERT_EQUAL_HEX16(0x1c0, g_symbols[0]);
    TEST_ASSERT_EQUAL_UINT32(0, d.framing_errors);
}

void test_decodes_a_whole_captured_message(void) {
    nx8_decoder_t d = make_decoder(false);
    const uint16_t message[] = {0x1c0, 0x10, 0xd0, 0x91};

    for (unsigned i = 0; i < sizeof(message) / sizeof(message[0]); i++) feed_symbol(&d, message[i]);

    TEST_ASSERT_EQUAL_INT(4, g_count);
    TEST_ASSERT_EQUAL_HEX16_ARRAY(message, g_symbols, 4);
}

/* Only the first symbol of a message carries the ninth bit; that is how the
 * parser finds message boundaries and reads the destination address. */
void test_ninth_bit_marks_a_message_start(void) {
    nx8_decoder_t d = make_decoder(false);

    feed_symbol(&d, 0x1d8);
    feed_symbol(&d, 0x70);

    TEST_ASSERT_TRUE(g_symbols[0] & 0x100);
    TEST_ASSERT_FALSE(g_symbols[1] & 0x100);
    TEST_ASSERT_EQUAL_HEX8(0xd8, g_symbols[0] & 0xff);
}

/* Real captures arrive with equal adjacent bits merged into one long run,
 * because the receiver only reports transitions. */
void test_merged_runs_decode_the_same(void) {
    nx8_decoder_t d = make_decoder(false);

    /* 0x1c0 is 0b1_1100_0000: start plus six zero bits low, then three ones
     * and the stop bit high. */
    nx8_decode_run(&d, 0, BIT_TICKS * 7);
    nx8_decode_run(&d, 1, BIT_TICKS * 4);

    TEST_ASSERT_EQUAL_INT(1, g_count);
    TEST_ASSERT_EQUAL_HEX16(0x1c0, g_symbols[0]);
}

void test_inverted_wiring_decodes_the_same(void) {
    nx8_decoder_t d = make_decoder(true);

    nx8_decode_run(&d, 1, BIT_TICKS * 7); /* inverted: high on the wire is a zero */
    nx8_decode_run(&d, 0, BIT_TICKS * 4);

    TEST_ASSERT_EQUAL_INT(1, g_count);
    TEST_ASSERT_EQUAL_HEX16(0x1c0, g_symbols[0]);
}

/* Timing is never exact. A quarter of a bit either way must still decode, or
 * the driver would be at the mercy of the panel's crystal. */
void test_tolerates_skewed_bit_timing(void) {
    nx8_decoder_t d = make_decoder(false);

    nx8_decode_run(&d, 0, BIT_TICKS * 7 + BIT_TICKS / 4);
    nx8_decode_run(&d, 1, BIT_TICKS * 4 - BIT_TICKS / 4);

    TEST_ASSERT_EQUAL_INT(1, g_count);
    TEST_ASSERT_EQUAL_HEX16(0x1c0, g_symbols[0]);
}

/* A zero duration is how the receiver reports "the line went idle here". The
 * trailing high bits genuinely occurred, so the symbol is complete. */
void test_idle_completes_a_symbol_ending_in_ones(void) {
    nx8_decoder_t d = make_decoder(false);

    /* Start bit, then four low data bits (0-3), then the line goes idle. Data
     * bits 4-8 are therefore high, which is 0x1f0. */
    nx8_decode_run(&d, 0, BIT_TICKS);
    for (int i = 0; i < 4; i++) nx8_decode_run(&d, 0, BIT_TICKS);
    nx8_decode_run(&d, 1, 0);

    TEST_ASSERT_EQUAL_INT(1, g_count);
    TEST_ASSERT_EQUAL_HEX16(0x1f0, g_symbols[0]);
}

void test_stop_bit_low_is_a_framing_error(void) {
    nx8_decoder_t d = make_decoder(false);

    nx8_decode_run(&d, 0, BIT_TICKS);
    for (int i = 0; i < 9; i++) nx8_decode_run(&d, 1, BIT_TICKS);
    nx8_decode_run(&d, 0, BIT_TICKS); /* stop bit should be high */

    TEST_ASSERT_EQUAL_INT(0, g_count);
    TEST_ASSERT_EQUAL_UINT32(1, d.framing_errors);
}

/* One bad frame must not swallow the next one. */
void test_resynchronises_after_a_framing_error(void) {
    nx8_decoder_t d = make_decoder(false);

    nx8_decode_run(&d, 0, BIT_TICKS);
    for (int i = 0; i < 9; i++) nx8_decode_run(&d, 1, BIT_TICKS);
    nx8_decode_run(&d, 0, BIT_TICKS); /* framing error */
    nx8_decode_run(&d, 1, 0);         /* line settles */

    feed_symbol(&d, 0x108);

    TEST_ASSERT_EQUAL_INT(1, g_count);
    TEST_ASSERT_EQUAL_HEX16(0x108, g_symbols[0]);
}

void test_idle_high_alone_emits_nothing(void) {
    nx8_decoder_t d = make_decoder(false);

    nx8_decode_run(&d, 1, BIT_TICKS * 100);
    nx8_decode_run(&d, 1, 0);

    TEST_ASSERT_EQUAL_INT(0, g_count);
    TEST_ASSERT_EQUAL_UINT32(0, d.framing_errors);
}

void test_reset_drops_a_partial_symbol(void) {
    nx8_decoder_t d = make_decoder(false);

    nx8_decode_run(&d, 0, BIT_TICKS); /* start bit, then nothing */
    nx8_decode_reset(&d);
    feed_symbol(&d, 0x108);

    TEST_ASSERT_EQUAL_INT(1, g_count);
    TEST_ASSERT_EQUAL_HEX16(0x108, g_symbols[0]);
}

/*
 * The RMT receive buffer pads unused halves of a symbol word with a zero
 * duration, and the level field beside that padding means nothing. The receive
 * path used to feed those in as real runs, so a symbol still in flight was
 * flushed against a bit the line never carried. With partial reception enabled
 * that padding can appear at a chunk boundary mid-message, not just at the end.
 */
void test_idle_flushes_against_the_idle_level(void) {
    nx8_decoder_t d = make_decoder(false);

    /* Start bit plus four zero data bits, then reception ends. */
    nx8_decode_run(&d, 0, BIT_TICKS);
    for (int i = 0; i < 4; i++) nx8_decode_run(&d, 0, BIT_TICKS);
    nx8_decode_idle(&d);

    /* The remaining data bits and the stop bit are all idle-high, so the symbol
     * completes with its high bits set and no framing error. */
    TEST_ASSERT_EQUAL_INT(1, g_count);
    TEST_ASSERT_EQUAL_HEX16(0x1F0, g_symbols[0]);
    TEST_ASSERT_EQUAL_UINT32(0, d.framing_errors);
}

/* Nothing in flight: ending reception is a no-op, not a spurious symbol. */
void test_idle_with_nothing_in_flight_emits_nothing(void) {
    nx8_decoder_t d = make_decoder(false);

    nx8_decode_idle(&d);

    TEST_ASSERT_EQUAL_INT(0, g_count);
    TEST_ASSERT_EQUAL_UINT32(0, d.framing_errors);
}

/*
 * Polarity is the decoder's business, not the caller's. Passing a raw wire
 * level for the end of reception meant the caller had to know which level was
 * idle; getting it wrong on an inverted bus turned every flush into a framing
 * error.
 */
void test_idle_is_polarity_independent(void) {
    for (int inverted = 0; inverted <= 1; inverted++) {
        nx8_decoder_t d = make_decoder(inverted != 0);

        nx8_decode_run(&d, inverted ? 1 : 0, BIT_TICKS); /* start bit */
        nx8_decode_idle(&d);

        TEST_ASSERT_EQUAL_INT(1, g_count);
        TEST_ASSERT_EQUAL_UINT32(0, d.framing_errors);
    }
}
