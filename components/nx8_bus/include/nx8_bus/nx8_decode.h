#pragma once
/**
 * NetworX bus frame decoder — the pure half of the receive path.
 *
 * Turns runs of (level, duration) into 9-bit symbols. Framing is one start bit
 * low, nine data bits least-significant first, one stop bit high; the ninth bit
 * marks the first symbol of a message.
 *
 * Deliberately free of ESP-IDF: state lives in a caller-owned struct rather
 * than in file statics, so the same code runs inside the RMT interrupt on the
 * device and under a test runner on a host. Nothing here allocates, blocks or
 * logs.
 */

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    NX8_DECODE_IDLE = 0, /*!< waiting for a start bit */
    NX8_DECODE_DATA,     /*!< clocking in the nine data bits */
    NX8_DECODE_STOP,     /*!< expecting the stop bit */
} nx8_decode_state_t;

/** Called for each complete symbol. Runs in the caller's context, ISR included. */
typedef void (*nx8_decode_emit_fn)(uint16_t symbol, void *user);

typedef struct {
    uint32_t bit_ticks;
    uint32_t half_bit_ticks;
    bool inverted; /*!< true when the wire is low while the bus is idle */
    nx8_decode_emit_fn emit;
    void *user;

    nx8_decode_state_t state;
    uint16_t value;
    uint8_t bits;

    uint32_t framing_errors; /*!< stop bit was not high */
    uint32_t symbols;
} nx8_decoder_t;

void nx8_decode_init(nx8_decoder_t *decoder, uint32_t bit_time_ticks, bool inverted,
                     nx8_decode_emit_fn emit, void *user);

/** Abandon any half-received symbol; use after transmitting. */
void nx8_decode_reset(nx8_decoder_t *decoder);

/**
 * @brief Feed one run of constant level.
 *
 * @param level    0 or 1 as seen on the wire, before inversion
 * @param duration length in the same ticks as bit_time_ticks. Zero means the
 *                 line went idle here, which completes any symbol in flight and
 *                 resynchronises -- that is how a receiver reports end of
 *                 reception.
 */
void nx8_decode_run(nx8_decoder_t *decoder, int level, uint32_t duration);

/**
 * @brief Report that reception has ended and the line is back at bus idle.
 *
 * Completes any symbol still in flight against the idle level, which is what a
 * hardware UART does with a byte whose high bits run into idle.
 *
 * Prefer this to nx8_decode_run(d, level, 0) at the end of a transaction: the
 * caller then does not have to work out which wire level counts as idle, and
 * cannot pass a level it never actually observed. The RMT receive buffer pads
 * with zero-duration entries whose level field is meaningless, and feeding one
 * of those in as a real level flushed the symbol in flight against a bit the
 * line never carried.
 */
void nx8_decode_idle(nx8_decoder_t *decoder);
