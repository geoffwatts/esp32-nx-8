#include "unity.h"

#include <string.h>

#include "nx8_panel/nx8_logic.h"

/* A request that is genuinely due: panel disarmed, ready, code stored. */
static nx8_send_ctx_t base_ctx(void) {
    nx8_send_ctx_t ctx = {
        .current = NX8_TGT_OFF,
        .target = NX8_TGT_OFF,
        .want = NX8_TGT_OFF,
        .acked = NX8_ACK_STABLE,
        .stable = true,
        .ready_to_arm = true,
        .code_set = true,
        .attempts = 0,
        .max_attempts = 4,
        .require_ready_to_disarm = false,
    };
    return ctx;
}

/*
 * THE important one.
 *
 * The disarm message is "code + off". Sending it to a panel that is already
 * disarmed does not disarm it -- it ARMS it. Anything that lets a disarm reach
 * the wire while current == OFF is a bug that arms someone's house.
 */
void test_never_disarms_an_already_disarmed_panel(void) {
    nx8_send_ctx_t ctx = base_ctx();
    ctx.current = NX8_TGT_OFF;
    ctx.want = NX8_TGT_OFF;

    /* Even with everything else screaming "send it": nothing acknowledged, a
     * stale published target, retries available. */
    ctx.target = NX8_TGT_AWAY;
    ctx.acked = NX8_ACK_SENT;
    ctx.attempts = 0;

    TEST_ASSERT_NOT_EQUAL(NX8_SEND_DISARM, nx8_decide_send(&ctx));
}

void test_disarms_an_armed_panel(void) {
    nx8_send_ctx_t ctx = base_ctx();
    ctx.current = NX8_TGT_AWAY;
    ctx.target = NX8_TGT_AWAY;
    ctx.want = NX8_TGT_OFF;

    TEST_ASSERT_EQUAL(NX8_SEND_DISARM, nx8_decide_send(&ctx));
}

/* Without a code the message would carry 0000, and repeated invalid-code
 * attempts trip a lockout on the panel. */
void test_does_not_disarm_without_a_code(void) {
    nx8_send_ctx_t ctx = base_ctx();
    ctx.current = NX8_TGT_AWAY;
    ctx.target = NX8_TGT_AWAY;
    ctx.want = NX8_TGT_OFF;
    ctx.code_set = false;

    TEST_ASSERT_EQUAL(NX8_SEND_NOTHING, nx8_decide_send(&ctx));
}

void test_arms_away_when_ready(void) {
    nx8_send_ctx_t ctx = base_ctx();
    ctx.want = NX8_TGT_AWAY;

    TEST_ASSERT_EQUAL(NX8_SEND_ARM_AWAY, nx8_decide_send(&ctx));
}

void test_arms_stay_when_ready(void) {
    nx8_send_ctx_t ctx = base_ctx();
    ctx.want = NX8_TGT_STAY;

    TEST_ASSERT_EQUAL(NX8_SEND_ARM_STAY, nx8_decide_send(&ctx));
}

/* On a Hills Reliance 128 the legacy Stay button arms Away instead. When Stay
 * is marked unavailable, the send task must clear the target and never emit
 * the legacy Stay button. */
void test_refuses_stay_when_stay_is_unavailable(void) {
    nx8_send_ctx_t ctx = base_ctx();
    ctx.stay_unavailable = true;
    ctx.want = NX8_TGT_STAY;
    TEST_ASSERT_EQUAL(NX8_SEND_CLEAR_TARGET, nx8_decide_send(&ctx));

    ctx.ready_to_arm = false;
    TEST_ASSERT_EQUAL(NX8_SEND_CLEAR_TARGET, nx8_decide_send(&ctx));

    ctx.current = NX8_TGT_AWAY;
    ctx.target = NX8_TGT_AWAY;
    TEST_ASSERT_EQUAL(NX8_SEND_CLEAR_TARGET, nx8_decide_send(&ctx));
}

void test_stay_unavailable_keeps_away_and_pin_disarm(void) {
    nx8_send_ctx_t ctx = base_ctx();
    ctx.stay_unavailable = true;
    ctx.want = NX8_TGT_AWAY;
    ctx.code_set = false;
    TEST_ASSERT_EQUAL(NX8_SEND_ARM_AWAY, nx8_decide_send(&ctx));

    ctx.current = NX8_TGT_AWAY;
    ctx.target = NX8_TGT_AWAY;
    ctx.want = NX8_TGT_OFF;
    TEST_ASSERT_EQUAL(NX8_SEND_NOTHING, nx8_decide_send(&ctx));

    ctx.code_set = true;
    TEST_ASSERT_EQUAL(NX8_SEND_DISARM, nx8_decide_send(&ctx));

    /* A panel armed Stay at a physical keypad can still be disarmed with a PIN. */
    ctx.current = NX8_TGT_STAY;
    ctx.target = NX8_TGT_STAY;
    TEST_ASSERT_EQUAL(NX8_SEND_DISARM, nx8_decide_send(&ctx));

    ctx.current = NX8_TGT_OFF;
    TEST_ASSERT_NOT_EQUAL(NX8_SEND_DISARM, nx8_decide_send(&ctx));
}

/* Ready-to-arm is what stops us arming a panel with an open door. */
void test_does_not_arm_when_not_ready(void) {
    nx8_send_ctx_t ctx = base_ctx();
    ctx.want = NX8_TGT_AWAY;
    ctx.ready_to_arm = false;

    TEST_ASSERT_EQUAL(NX8_SEND_NOTHING, nx8_decide_send(&ctx));
}

/* Disarming is allowed while not ready on purpose: the entry delay is exactly
 * when a zone is open and a remote disarm matters most. */
void test_disarms_even_when_not_ready(void) {
    nx8_send_ctx_t ctx = base_ctx();
    ctx.current = NX8_TGT_AWAY;
    ctx.target = NX8_TGT_AWAY;
    ctx.want = NX8_TGT_OFF;
    ctx.ready_to_arm = false;

    TEST_ASSERT_EQUAL(NX8_SEND_DISARM, nx8_decide_send(&ctx));
}

void test_ready_gate_on_disarm_can_be_restored(void) {
    nx8_send_ctx_t ctx = base_ctx();
    ctx.current = NX8_TGT_AWAY;
    ctx.target = NX8_TGT_AWAY;
    ctx.want = NX8_TGT_OFF;
    ctx.ready_to_arm = false;
    ctx.require_ready_to_disarm = true;

    TEST_ASSERT_EQUAL(NX8_SEND_NOTHING, nx8_decide_send(&ctx));
}

void test_nothing_to_do_when_already_in_the_requested_state(void) {
    nx8_send_ctx_t ctx = base_ctx();
    ctx.current = NX8_TGT_AWAY;
    ctx.target = NX8_TGT_AWAY;
    ctx.want = NX8_TGT_AWAY;

    TEST_ASSERT_EQUAL(NX8_SEND_NOTHING, nx8_decide_send(&ctx));
}

/* A target already acknowledged must not be re-sent, or every command would
 * go out twice. */
void test_does_not_resend_an_acknowledged_target(void) {
    nx8_send_ctx_t ctx = base_ctx();
    ctx.current = NX8_TGT_OFF;
    ctx.target = NX8_TGT_OFF;
    ctx.want = NX8_TGT_AWAY;
    ctx.acked = NX8_TGT_AWAY;

    TEST_ASSERT_EQUAL(NX8_SEND_NOTHING, nx8_decide_send(&ctx));
}

/*
 * Retries are bounded because the disarm message carries the user's code.
 * Unbounded retries were a real bug: nothing cleared the "sent" marker, so a
 * command repeated on every bus slot forever, which on a panel is an
 * invalid-code lockout.
 */
void test_gives_up_after_the_retry_limit(void) {
    nx8_send_ctx_t ctx = base_ctx();
    ctx.current = NX8_TGT_AWAY;
    ctx.target = NX8_TGT_AWAY;
    ctx.want = NX8_TGT_OFF;
    ctx.acked = NX8_ACK_SENT;
    ctx.attempts = 4;

    TEST_ASSERT_EQUAL(NX8_SEND_GIVE_UP, nx8_decide_send(&ctx));
}

void test_retries_below_the_limit(void) {
    nx8_send_ctx_t ctx = base_ctx();
    ctx.current = NX8_TGT_AWAY;
    ctx.target = NX8_TGT_AWAY;
    ctx.want = NX8_TGT_OFF;
    ctx.acked = NX8_ACK_SENT;
    ctx.attempts = 3;

    TEST_ASSERT_EQUAL(NX8_SEND_DISARM, nx8_decide_send(&ctx));
}

/*
 * A target abandoned after its retries used to be picked up again while the
 * panel was mid-transition, because the published target still disagreed with
 * the panel's actual state. That is a slow retry loop, not progress.
 */
void test_clears_a_target_the_panel_has_already_reached(void) {
    nx8_send_ctx_t ctx = base_ctx();
    ctx.current = NX8_TGT_AWAY;
    ctx.target = NX8_TGT_OFF; /* stale: no stable status since the change */
    ctx.want = NX8_TGT_AWAY;
    ctx.acked = NX8_ACK_STABLE;

    TEST_ASSERT_EQUAL(NX8_SEND_CLEAR_TARGET, nx8_decide_send(&ctx));
}

/* Going straight from one armed mode to another is not something the panel
 * accepts; it has to be disarmed first. */
void test_does_not_switch_between_armed_modes(void) {
    nx8_send_ctx_t ctx = base_ctx();
    ctx.current = NX8_TGT_AWAY;
    ctx.target = NX8_TGT_AWAY;
    ctx.want = NX8_TGT_STAY;
    ctx.ready_to_arm = false; /* an armed panel does not report ready */

    TEST_ASSERT_EQUAL(NX8_SEND_NOTHING, nx8_decide_send(&ctx));
}

/* ------------------------------------------------- mid-transition requests */

/*
 * The panel is in its exit delay and the user changes their mind.
 *
 * `target` is only refreshed on a stable status, so for the whole of the delay
 * it still reads OFF -- the state from before the arming began. Matching `want`
 * against it made this request look like a no-op: nx8_panel_disarm() returned
 * ESP_OK, the screen and Home Assistant both showed "disarmed", nothing went
 * out on the wire, and the panel finished arming. The next door to open sets
 * off the siren.
 */
void test_disarm_during_exit_delay_is_actually_sent(void) {
    nx8_send_ctx_t ctx = base_ctx();
    ctx.stable = false;             /* mid-transition */
    ctx.current = NX8_TGT_AWAY;     /* armed bit already set during the delay */
    ctx.target = NX8_TGT_OFF;       /* stale: last stable status was disarmed */
    ctx.want = NX8_TGT_OFF;
    ctx.acked = NX8_ACK_STABLE;

    TEST_ASSERT_EQUAL(NX8_SEND_DISARM, nx8_decide_send(&ctx));
}

/* The same shape during an entry delay: someone comes home and disarms from
 * their phone before reaching the keypad. */
void test_disarm_during_entry_delay_is_actually_sent(void) {
    nx8_send_ctx_t ctx = base_ctx();
    ctx.stable = false;
    ctx.current = NX8_TGT_AWAY;
    ctx.target = NX8_TGT_OFF;
    ctx.want = NX8_TGT_OFF;

    TEST_ASSERT_EQUAL(NX8_SEND_DISARM, nx8_decide_send(&ctx));
}

/* A stable panel that is already where it was asked to be still short-circuits;
 * the fix must not turn every settled state into a retransmission. */
void test_stable_panel_matching_the_target_still_does_nothing(void) {
    nx8_send_ctx_t ctx = base_ctx();
    ctx.stable = true;
    ctx.current = NX8_TGT_AWAY;
    ctx.target = NX8_TGT_AWAY;
    ctx.want = NX8_TGT_AWAY;

    TEST_ASSERT_EQUAL(NX8_SEND_NOTHING, nx8_decide_send(&ctx));
}

/*
 * The safety property, restated for the mid-transition path specifically.
 * Relaxing the `target` shortcut must not open a route to disarming a panel
 * that is already disarmed, because that message arms it.
 */
void test_mid_transition_never_disarms_a_disarmed_panel(void) {
    nx8_send_ctx_t ctx = base_ctx();
    ctx.stable = false;
    ctx.current = NX8_TGT_OFF;
    ctx.want = NX8_TGT_OFF;
    ctx.target = NX8_TGT_AWAY;
    ctx.acked = NX8_ACK_SENT;

    TEST_ASSERT_NOT_EQUAL(NX8_SEND_DISARM, nx8_decide_send(&ctx));
}

/*
 * Somebody disarmed at a physical keypad. We must not undo it, and that guard
 * has to survive mid-transition, which is precisely when it applies.
 */
void test_mid_transition_does_not_undo_a_keypad_action(void) {
    nx8_send_ctx_t ctx = base_ctx();
    ctx.stable = false;
    ctx.current = NX8_TGT_AWAY;
    ctx.target = NX8_TGT_OFF;
    ctx.want = NX8_TGT_OFF;
    ctx.acked = NX8_TGT_OFF; /* already acknowledged this very target */

    TEST_ASSERT_EQUAL(NX8_SEND_NOTHING, nx8_decide_send(&ctx));
}

/* Retry limits still apply mid-transition -- this message carries the code. */
void test_mid_transition_still_respects_the_retry_limit(void) {
    nx8_send_ctx_t ctx = base_ctx();
    ctx.stable = false;
    ctx.current = NX8_TGT_AWAY;
    ctx.target = NX8_TGT_OFF;
    ctx.want = NX8_TGT_OFF;
    ctx.attempts = 4;
    ctx.max_attempts = 4;

    TEST_ASSERT_EQUAL(NX8_SEND_GIVE_UP, nx8_decide_send(&ctx));
}
