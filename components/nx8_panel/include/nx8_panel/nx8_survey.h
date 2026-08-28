#pragma once
/**
 * Keypad address survey.
 *
 * Works out which bus addresses are in use by watching the panel supervise the
 * keypads it already knows about, so a fresh device can pick a free slot
 * without anyone reading a trace by hand.
 *
 * Three states are distinguishable from the traffic alone:
 *
 *   TAKEN     polled, and something answered  -> a live keypad
 *   ORPHANED  polled, never answered          -> enrolled but missing
 *   FREE      never polled                    -> available
 *
 * ORPHANED matters: after a settings wipe that is almost certainly *us*, and
 * drifting to a different address would leave a phantom keypad in permanent
 * trouble on the panel. Our own previous address is therefore reclaimed, while
 * somebody else's missing keypad is left alone -- claiming it would mask a
 * real fault.
 *
 * Pure bookkeeping, so it is exercised by the host tests.
 */

#include <stdbool.h>
#include <stdint.h>

/* NetworX keypad addresses run from 0xc0 upwards in steps of eight. */
#define NX8_ADDR_FIRST 0xc0
#define NX8_ADDR_STEP 8
#define NX8_ADDR_COUNT 8

typedef enum {
    NX8_ADDR_FREE = 0,
    NX8_ADDR_ORPHANED,
    NX8_ADDR_TAKEN,
} nx8_addr_state_t;

typedef struct {
    uint8_t polls[NX8_ADDR_COUNT];
    uint8_t answers[NX8_ADDR_COUNT];
    int pending; /*!< index awaiting a reply, or -1 */
} nx8_survey_t;

void nx8_survey_reset(nx8_survey_t *survey);

/** @return index into the survey arrays, or -1 if not a keypad address. */
int nx8_addr_index(uint8_t addr);

static inline uint8_t nx8_addr_from_index(int index) {
    return (uint8_t)(NX8_ADDR_FIRST + index * NX8_ADDR_STEP);
}

/** Record that the panel polled @p addr. */
void nx8_survey_saw_poll(nx8_survey_t *survey, uint8_t addr);

/** Record a keypad answering; credits the most recent poll. */
void nx8_survey_saw_reply(nx8_survey_t *survey);

/** Anything else on the bus clears the pending poll, so a reply must follow it. */
void nx8_survey_saw_other(nx8_survey_t *survey);

nx8_addr_state_t nx8_survey_state(const nx8_survey_t *survey, uint8_t addr);

/**
 * @brief Choose an address once observation is done.
 *
 * @param preferred the address already in use, or 0 if none
 * @return the address to use, or 0 if every slot is taken
 */
uint8_t nx8_survey_choose(const nx8_survey_t *survey, uint8_t preferred);

/**
 * @brief Whether to go looking for a new address because ours went quiet.
 *
 * Only true when the panel is demonstrably still supervising somebody else. A
 * silent bus means the panel is off or unplugged, and moving address in
 * response to that is exactly the wrong answer.
 *
 * @param last_polled_us when the panel last polled us. **Seed this with the
 *        boot time, never zero** -- "never polled yet" must not read as "polled
 *        infinitely long ago", or a device re-surveys the moment it starts and
 *        goes deaf for the length of a survey.
 * @param last_survey_us when a survey last finished, or 0 if never
 */
bool nx8_survey_due(int64_t now_us, int64_t last_polled_us, int64_t last_survey_us,
                    bool bus_alive, bool others_polled, int64_t unpolled_us,
                    int64_t resurvey_gap_us);
