#include "nx8_bus/nx8_decode.h"

/* A run longer than a whole frame carries no more information, and the cap
 * keeps the loop below bounded when the line sits idle for milliseconds. */
#define MAX_RUN_BITS 16

/* Start bit, nine data bits, stop bit. */
#define FRAME_BITS 11

static void push_bit(nx8_decoder_t *d, int bit) {
    switch (d->state) {
        case NX8_DECODE_IDLE:
            if (!bit) { /* start bit */
                d->state = NX8_DECODE_DATA;
                d->value = 0;
                d->bits = 0;
            }
            break;

        case NX8_DECODE_DATA:
            if (bit) d->value |= (uint16_t)(1u << d->bits);
            if (++d->bits >= 9) d->state = NX8_DECODE_STOP;
            break;

        case NX8_DECODE_STOP:
            if (bit) {
                d->symbols++;
                if (d->emit) d->emit(d->value, d->user);
            } else {
                d->framing_errors++;
            }
            d->state = NX8_DECODE_IDLE;
            break;
    }
}

/**
 * Complete whatever is in flight using the level the line settled on.
 *
 * Reaching here means that level held for longer than a frame, so those
 * trailing bits genuinely occurred: a byte whose high bits run into idle is a
 * complete byte, and decoding it is what a hardware UART would do.
 */
static void terminate(nx8_decoder_t *d, int bit) {
    for (int i = 0; i < FRAME_BITS && d->state != NX8_DECODE_IDLE; i++) push_bit(d, bit);
    d->state = NX8_DECODE_IDLE;
}

void nx8_decode_init(nx8_decoder_t *decoder, uint32_t bit_time_ticks, bool inverted,
                     nx8_decode_emit_fn emit, void *user) {
    decoder->bit_ticks = bit_time_ticks ? bit_time_ticks : 1;
    decoder->half_bit_ticks = decoder->bit_ticks / 2;
    decoder->inverted = inverted;
    decoder->emit = emit;
    decoder->user = user;
    decoder->state = NX8_DECODE_IDLE;
    decoder->value = 0;
    decoder->bits = 0;
    decoder->framing_errors = 0;
    decoder->symbols = 0;
}

void nx8_decode_reset(nx8_decoder_t *decoder) {
    decoder->state = NX8_DECODE_IDLE;
    decoder->value = 0;
    decoder->bits = 0;
}

void nx8_decode_idle(nx8_decoder_t *decoder) {
    /* Idle is high by definition: the decoder sits in IDLE waiting for a low
     * start bit. */
    terminate(decoder, 1);
}

void nx8_decode_run(nx8_decoder_t *decoder, int level, uint32_t duration) {
    int bit = decoder->inverted ? !level : (level != 0);

    if (duration == 0) {
        terminate(decoder, bit);
        return;
    }

    /* An idle-high run says nothing and can be arbitrarily long. */
    if (bit && decoder->state == NX8_DECODE_IDLE) return;

    uint32_t nbits = (duration + decoder->half_bit_ticks) / decoder->bit_ticks;
    if (nbits == 0) nbits = 1;
    if (nbits > MAX_RUN_BITS) nbits = MAX_RUN_BITS;

    for (uint32_t i = 0; i < nbits; i++) push_bit(decoder, bit);
}
