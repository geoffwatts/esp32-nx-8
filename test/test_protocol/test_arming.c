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
