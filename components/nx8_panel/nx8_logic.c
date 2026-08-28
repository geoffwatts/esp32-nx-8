#include "nx8_panel/nx8_logic.h"

void nx8_parse_partition(const uint8_t *msg, nx8_partition_t *out) {
    const uint8_t f1 = msg[3]; /* bit1 fire, bit6 armed, bit7 instant */
    const uint8_t f2 = msg[4]; /* bit0 alarm, bit1 siren, bit3 memory, bit4 tamper */
    const uint8_t f3 = msg[5]; /* bit2 stay, bit3 chime, bit4 entry, bit6/7 exit */
    const uint8_t f5 = msg[8]; /* bit0 bypass, bit2 ready, bit4 pin accepted, bit7 tone */

    out->armed = (f1 & 0x40) != 0;
    out->alarm = (f2 & 0x01) != 0;
    out->stay = (f3 & 0x04) != 0;
    out->ready_to_arm = (f5 & 0x04) != 0;

    /* The acceptance beep and "valid PIN accepted" both mean the panel is
     * mid-transition, so its armed bit cannot be trusted this instant. */
    out->stable = (f5 & 0x90) == 0;

    out->siren = (f2 & 0x02) != 0;
    out->alarm_memory = (f2 & 0x08) != 0;
    out->tamper = (f2 & 0x10) != 0;
    out->fire = (f1 & 0x02) != 0;
    out->instant = (f1 & 0x80) != 0;
    out->chime = (f3 & 0x08) != 0;
    out->entry_delay = (f3 & 0x10) != 0;
    out->exit_delay = (f3 & 0xc0) != 0;
    out->bypass_active = (f5 & 0x01) != 0;
    out->last_user = msg[7];
}

nx8_arm_state_t nx8_state_from_partition(const nx8_partition_t *p) {
    if (p->alarm) return NX8_ARM_TRIGGERED;
    if (p->armed && p->entry_delay) return NX8_ARM_PENDING;
    if (p->exit_delay) return NX8_ARM_ARMING;
    if (p->armed) return p->stay ? NX8_ARM_ARMED_STAY : NX8_ARM_ARMED_AWAY;
    return NX8_ARM_DISARMED;
}

int nx8_target_from_partition(const nx8_partition_t *p) {
    if (!p->armed) return NX8_TGT_OFF;
    return p->stay ? NX8_TGT_STAY : NX8_TGT_AWAY;
}

uint64_t nx8_zone_bitmap(const uint8_t *msg, int zone_count) {
    uint64_t bits = 0;

    for (int z = 0; z < zone_count && z < 48; z++) {
        if (msg[2 + z / 8] & (1u << (z % 8))) bits |= (uint64_t)1 << z;
    }
    return bits;
}

nx8_send_action_t nx8_decide_send(const nx8_send_ctx_t *ctx) {
    /*
     * Nothing outstanding: the request already matches what the panel last told
     * us, or it has already been acknowledged.
     *
     * `target` only means anything while the panel is stable. It is not updated
     * mid-transition, so throughout an exit or entry delay it still holds the
     * state from before the transition began. Trusting it there silently
     * dropped exactly the request a user is most likely to make in a hurry:
     * hitting disarm during the exit delay to call off an arming. The API
     * returned success and the UI and Home Assistant both showed the disarm,
     * while nothing was ever transmitted and the panel armed anyway.
     */
    if (ctx->stable && ctx->want == ctx->target) return NX8_SEND_NOTHING;

    /* This one holds mid-transition too: it is what stops us undoing an arm or
     * disarm somebody just made at a physical keypad. */
    if (ctx->want == ctx->acked) return NX8_SEND_NOTHING;

    /* Already in the requested mode. Stop asking, or a target abandoned after
     * its retries gets picked up again while the panel is mid-transition. */
    if (ctx->want == ctx->current) return NX8_SEND_CLEAR_TARGET;

    if (ctx->want == NX8_TGT_OFF) {
        /*
         * The critical one. The disarm message is "code + off"; sending it to
         * an already-disarmed panel ARMS it. Never emit a disarm unless the
         * panel says it is armed.
         */
        if (ctx->current == NX8_TGT_OFF) return NX8_SEND_CLEAR_TARGET;

        /* No code means the message would carry 0000 -- an invalid-code
         * attempt, which repeated is a lockout. */
        if (!ctx->code_set) return NX8_SEND_NOTHING;

        if (ctx->require_ready_to_disarm && !ctx->ready_to_arm) return NX8_SEND_NOTHING;
    } else if (!ctx->ready_to_arm) {
        /* Arming a panel that is not ready is what the flag exists to stop. */
        return NX8_SEND_NOTHING;
    }

    /* Bounded retries: this command carries the user's code. */
    if (ctx->attempts >= ctx->max_attempts) return NX8_SEND_GIVE_UP;

    switch (ctx->want) {
        case NX8_TGT_AWAY: return NX8_SEND_ARM_AWAY;
        case NX8_TGT_STAY: return NX8_SEND_ARM_STAY;
        case NX8_TGT_OFF:  return NX8_SEND_DISARM;
        default:           return NX8_SEND_NOTHING;
    }
}

const char *nx8_arm_state_name(nx8_arm_state_t state) {
    switch (state) {
        case NX8_ARM_DISARMED:   return "Disarmed";
        case NX8_ARM_ARMING:     return "Arming";
        case NX8_ARM_PENDING:    return "Entry Delay";
        case NX8_ARM_ARMED_AWAY: return "Armed Away";
        case NX8_ARM_ARMED_STAY: return "Armed Stay";
        case NX8_ARM_TRIGGERED:  return "ALARM";
        default:                 return "Unknown";
    }
}

const char *nx8_arm_state_ha(nx8_arm_state_t state) {
    switch (state) {
        case NX8_ARM_DISARMED:   return "disarmed";
        case NX8_ARM_ARMING:     return "arming";
        case NX8_ARM_PENDING:    return "pending";
        case NX8_ARM_ARMED_AWAY: return "armed_away";
        case NX8_ARM_ARMED_STAY: return "armed_home";
        case NX8_ARM_TRIGGERED:  return "triggered";
        default:                 return "unavailable";
    }
}

/* ---------------------------------------------------------------- framing */

int nx8_header_len(uint8_t type) {
    return (type & 0x80) ? 3 : 2;
}

void nx8_trace_hide_range(uint8_t type, int *from, int *to) {
    int hdr = nx8_header_len(type);

    *from = 0;
    *to = 0;

    switch (nx8_base_type(type)) {
        case 0x70:
            /* Panel -> keypad. Layout unknown, so blank the whole payload. */
            *from = 2;
            *to = NX8_TRACE_HIDE_TO_END;
            break;
        case 0x50:
            /*
             * Keypad -> panel: code plus function. Layout known, so blank only
             * the two packed code bytes. The function byte stays visible -- it
             * is what tells a disarm apart from a request to enter installer
             * programming, and it is not a secret.
             */
            *from = hdr + 2;
            *to = hdr + 4;
            break;
        case 0x60:
            /*
             * Programming location data, either direction. The eight data bytes
             * are a window into the panel's configuration memory, and some of
             * that memory is code material: location 42 is the go-to-program
             * code, and the window that starts at location 41 reaches it.
             *
             * Blank the data and keep the three bytes that identify it -- the
             * read/write flags, the location number and its type/size byte --
             * so a trace still shows which location was touched and which way
             * it went, which is the part worth reading and none of it secret.
             */
            *from = hdr + 3;
            *to = NX8_TRACE_HIDE_TO_END;
            break;
        default:
            break;
    }
}
