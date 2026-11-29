#include "nx8_panel/nx8_logic.h"

#include <string.h>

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

    if (ctx->want == NX8_TGT_STAY) {
        if (ctx->stay_path == NX8_STAY_UNAVAILABLE) return NX8_SEND_CLEAR_TARGET;
        if (ctx->stay_path == NX8_STAY_R128_EXPERIMENTAL) {
            if (ctx->current != NX8_TGT_OFF) return NX8_SEND_CLEAR_TARGET;
            if (!ctx->stable) return NX8_SEND_NOTHING;
            return NX8_SEND_R128_STAY;
        }
    }

    /* Bounded retries: the disarm command carries the user's code. */
    if (ctx->attempts >= ctx->max_attempts) return NX8_SEND_GIVE_UP;

    switch (ctx->want) {
        case NX8_TGT_AWAY: return NX8_SEND_ARM_AWAY;
        case NX8_TGT_STAY: return NX8_SEND_ARM_STAY;
        case NX8_TGT_OFF:  return NX8_SEND_DISARM;
        default:           return NX8_SEND_NOTHING;
    }
}

void nx8_r128_stay_frame(uint8_t keypad_addr, uint8_t out[NX8_R128_STAY_FRAME_LEN]) {
    const uint8_t frame[NX8_R128_STAY_FRAME_LEN] = {
        0x08, 0xd0, keypad_addr, 0x02, 0x01, 0x12, 0x82, 0x62
    };
    memcpy(out, frame, sizeof(frame));
}

nx8_r128_stay_result_t nx8_r128_stay_result(bool *saw_arming, nx8_arm_state_t state,
                                         bool expired) {
    if (state == NX8_ARM_ARMED_STAY) return NX8_R128_STAY_CONFIRMED;
    if (state == NX8_ARM_ARMED_AWAY) return NX8_R128_STAY_WRONG_MODE;
    if (state == NX8_ARM_ARMING) *saw_arming = true;
    if (state == NX8_ARM_DISARMED && *saw_arming) return NX8_R128_STAY_CANCELED;
    return expired ? NX8_R128_STAY_TIMEOUT : NX8_R128_STAY_WAITING;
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
        case 0x63: /* Panel history is available through the authenticated console. */
            *from = hdr;
            *to = NX8_TRACE_HIDE_TO_END;
            break;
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

/* ------------------------------------------------- installer programming */

bool nx8_prog_parse(const uint8_t *payload, int len, nx8_prog_location_t *out) {
    /* flags, location, descriptor, then the window. */
    if (len < 3 + NX8_PROG_WINDOW) return false;

    out->flags = payload[0];
    out->module = (uint8_t)(payload[0] & 0x1f);
    out->location = payload[1];

    /*
     * Descriptor byte: segment count minus one in the low nibble, data type in
     * the high one. Checked against the manual's own wording for every location
     * read so far -- location 23 comes back 0x04 and is described as "five
     * segments of feature selection data".
     */
    out->type = (nx8_prog_type_t)(payload[2] >> 4);
    out->segments = (payload[2] & 0x0f) + 1;

    for (int i = 0; i < NX8_PROG_WINDOW; i++) out->data[i] = payload[3 + i];
    out->have = NX8_PROG_WINDOW;
    return true;
}

int nx8_prog_build_read(uint8_t module, uint8_t location, uint8_t *out) {
    out[0] = (uint8_t)(NX8_PROG_READ | (module & 0x1f));
    out[1] = location;
    return 2;
}

int nx8_prog_build_write(const nx8_prog_location_t *loc, uint8_t *out) {
    if (loc->segments <= 0) return -1;

    out[0] = (uint8_t)(NX8_PROG_WRITE | (loc->module & 0x1f));
    out[1] = loc->location;
    out[2] = (uint8_t)(((uint8_t)loc->type << 4) | ((loc->segments - 1) & 0x0f));
    for (int i = 0; i < NX8_PROG_WINDOW; i++) out[3 + i] = loc->data[i];
    return 3 + NX8_PROG_WINDOW;
}

bool nx8_prog_set_segment(nx8_prog_location_t *loc, int segment, uint8_t value) {
    /*
     * Only this location's own segments. The rest of the window belongs to the
     * locations that follow, and although a write does store them, changing one
     * here would be editing a neighbour by accident.
     */
    if (segment < 0 || segment >= loc->segments) return false;
    if (segment >= NX8_PROG_WINDOW) return false;

    loc->data[segment] = value;
    return true;
}

bool nx8_r128_event_cursor(const uint8_t *payload, int len, uint8_t *index) {
    if (len != NX8_R128_EVENT_CURSOR_LEN || payload[0] != 2 ||
        payload[1] != 0 || payload[2] != 1) return false;
    *index = payload[3];
    return true;
}

bool nx8_r128_event_parse(const uint8_t *payload, int len, nx8_panel_event_t *out) {
    if (len != NX8_R128_EVENT_LEN || payload[0] != 1) return false;

    nx8_panel_event_t event = {
        .index = payload[1],
        .type = payload[2],
        .subject = payload[3],
        .month = (payload[4] >> 5) | ((payload[5] & 1) << 3),
        .day = (payload[5] >> 1) & 0x1f,
        .hour = payload[4] & 0x1f,
        .minute = payload[6] & 0x3f,
    };
    if (event.month < 1 || event.month > 12 || event.day < 1 ||
        event.hour > 23 || event.minute > 59) return false;

    *out = event;
    return true;
}
