#include "nx8_panel/nx8_panel.h"
#include "nx8_panel/nx8_logic.h"
#include "nx8_panel/nx8_survey.h"
#include "storage/settings.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "evlog/evlog.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "nx8_panel";

/* Longest message we decode is the ten-byte partition status plus its CRC. */
#define NX8_MSG_MAX 16

#define NX8_MAX_OBSERVERS 4

/* The panel's own address; every keypad message is sent to it. */
#define NX8_PANEL_ADDR 0x08


/* The reference firmware only ever transmits while the panel reports "ready to
 * arm", which also blocks disarming whenever a zone is open -- including the
 * entry delay, the one moment a remote disarm is most wanted. Arming still
 * requires it, since arming a not-ready panel is what the flag is there to
 * prevent. Set to 1 to restore the original behaviour. */
#define NX8_REQUIRE_READY_TO_DISARM 0

/* How long the panel gets to acknowledge, and how many times we ask. The
 * command carries the user's PIN, so this must be bounded: repeated invalid
 * attempts trip a lockout. */
#define NX8_ACK_TIMEOUT_MS 150
#define NX8_MAX_SEND_ATTEMPTS 4
#define NX8_RETRY_GAP_MS 500

/* The panel broadcasts constantly, so this much quiet means something is
 * wrong. Recovery attempts are spaced out so an unplugged bus does not spin. */
#define NX8_BUS_SILENCE_US (10 * 1000 * 1000)
#define NX8_BUS_RESTART_US (30 * 1000 * 1000)

/* Long enough to see every enrolled keypad polled several times: the panel
 * comes round to each one every second or two. */
#define NX8_SURVEY_MS 60000

/*
 * When to suspect we have been de-enrolled.
 *
 * Polls arrive every second or two, so ten minutes is hundreds of misses. The
 * bus must also be alive and the panel must be polling somebody else -- a
 * silent bus means the panel is off or unplugged, and moving address in
 * response to that would be exactly wrong.
 */
#define NX8_UNPOLLED_US (600 * 1000 * 1000LL)

/* Never churn: at most one automatic re-survey per hour. */
#define NX8_RESURVEY_GAP_US (3600 * 1000 * 1000LL)

typedef struct {
    nx8_panel_observer_t cb;
    void *ctx;
} observer_t;

static nx8_panel_config_t s_cfg;
static bool s_ready;

static SemaphoreHandle_t s_mutex;
static SemaphoreHandle_t s_send_ok; /*!< given when the bus is free to talk on */
static SemaphoreHandle_t s_acked;   /*!< given when the panel acknowledges a command */

static nx8_panel_status_t s_status;
static nx8_panel_status_t s_last_notified;

static observer_t s_observers[NX8_MAX_OBSERVERS];
static int s_observer_count;
static TaskHandle_t s_notify_task;

/* Arming handshake state, owned by the receive task and read by the send task. */
static volatile int s_currentstate = NX8_TGT_OFF;
static volatile int s_new_target = NX8_TGT_OFF;
static volatile int s_acked_target = NX8_ACK_STABLE;
static volatile int s_target = NX8_TGT_OFF;
/* Whether the panel's last status was mid-transition. The send task needs it:
 * s_target goes stale for the whole of an exit or entry delay. */
static volatile bool s_stable = true;
static volatile bool s_r2arm;
static bool s_first_status = true;

/* Outgoing messages. The keypad address is filled in by nx8_panel_init(). */
static uint8_t s_ack_poll[3] = {NX8_PANEL_ADDR, 0x44, 0x00};
/*
 * Two bytes, not three. Captured from a real keypad answering a 0x70 on a live
 * NX-6v2: `08 40`, checksum 48 50. We sent a trailing 0x00 as well, which makes
 * it a different message with a different checksum (48 98) -- copied by analogy
 * from the poll acknowledgement, which genuinely is three bytes (`08 44 00`,
 * checksum 4c a0, and that one matches the capture exactly).
 *
 * Harmless while unenrolled, because the panel never addresses a 0x70 to us.
 * The moment it does, this is the difference between acknowledging and not.
 */
static const uint8_t s_ack_panel[2] = {NX8_PANEL_ADDR, 0x40};

/*
 * Installer programming. One request is outstanding at a time: the caller fills
 * s_prog_tx, the send task puts it on the wire in the next slot the panel
 * offers, and the receive task drops the answer into s_prog_reply. Routed
 * through the send task rather than transmitted directly because the transmit
 * window is a single binary semaphore -- a second consumer would race the
 * arm/disarm path for it.
 */
/*
 * Address, type and source, then the longest body we send: a write, which is
 * flags, location, descriptor and the eight-byte window.
 *
 * Sized by arithmetic rather than by eye, because getting it wrong by one byte
 * did not fail loudly. The overflow landed on the semaphore handle declared
 * next to it and the write was simply never transmitted -- which read, from the
 * outside, exactly like the panel refusing writes from an unenrolled device.
 */
#define NX8_PROG_HDR  3
#define NX8_PROG_BODY (3 + NX8_PROG_WINDOW)
static uint8_t s_prog_tx[NX8_PROG_HDR + NX8_PROG_BODY];
_Static_assert(sizeof(s_prog_tx) >= NX8_PROG_HDR + NX8_PROG_BODY, "prog tx buffer too small");
static size_t s_prog_tx_len;
static SemaphoreHandle_t s_prog_done;
/* Callers own this lock through every request and reply in a transaction. */
static SemaphoreHandle_t s_prog_mutex;
static uint32_t s_prog_tx_generation; /* protected by s_cmd_mutex */
static esp_err_t s_prog_tx_result;     /* protected by s_cmd_mutex */

/* The history reply path is separate. The status mutex guards its cursor,
 * reply and pending request. Neither bus task takes the transaction lock. */
static SemaphoreHandle_t s_event_done;
static int s_latest_event_index = -1;
static int s_requested_event_index = -1;
static uint32_t s_event_request_generation;
static nx8_panel_event_t s_event_reply;
static bool s_event_valid;
/*
 * Given by the send task once a queued programming frame has actually reached
 * the wire. The queue is one slot deep and the transmit window only opens after
 * a panel broadcast -- about every 400 ms -- so a caller that queues a frame and
 * moves on will have its frame overwritten by whatever it does next. That is
 * precisely what happened to every write: queued, then clobbered by the read
 * issued to verify it, and never sent at all.
 */
static SemaphoreHandle_t s_prog_sent;
static nx8_prog_location_t s_prog_reply;
static bool s_prog_reply_valid;
/*
 * Whether the panel has been *proved* to be in programming mode, by answering a
 * location read since the last nx8_prog_enter().
 *
 * This gates the exit, and it has to. Leaving programming mode is the Exit key,
 * and on a NetworX keypad Exit and Away are the same key: the panel decides
 * what it means from the mode it is in. Sending it when we are not in
 * programming mode does not exit anything -- it arms the house. Which is
 * exactly what happened, on every console disconnect, until this existed.
 */
static volatile bool s_prog_active;

/* The answer to a user-code query, filled in by the receive task. */
static nx8_user_t s_user_reply;
static bool s_user_reply_valid;

/** Digits pack two per byte, low nibble first; 0xff is an absent pair. */
static void user_unpack(const uint8_t *b, int n, char *out) {
    int at = 0;
    for (int i = 0; i < n; i++) {
        if (b[i] == NX8_USER_EMPTY) continue;
        out[at++] = (char)('0' + (b[i] & 0x0f));
        out[at++] = (char)('0' + (b[i] >> 4));
    }
    out[at] = '\0';
}

static uint8_t s_cmd_stay[5] = {NX8_PANEL_ADDR, 0xd1, NX8_DEFAULT_KEYPAD_ADDR, 0x00, 0x01};
static uint8_t s_cmd_away[5] = {NX8_PANEL_ADDR, 0xd1, NX8_DEFAULT_KEYPAD_ADDR, 0x02, 0x01};
static uint8_t s_cmd_off[8] = {NX8_PANEL_ADDR, 0xd0, NX8_DEFAULT_KEYPAD_ADDR, 0x00, 0x01, 0, 0, 0};
static bool s_code_set;

/* Guards the command buffers and s_code_set against the UI task rewriting the
 * PIN while the send task is copying it. */
static SemaphoreHandle_t s_cmd_mutex;

#if CONFIG_NX8_R128_EXPERIMENTAL_STAY
/* Wait briefly for an ignored frame, then allow a full exit delay (up to
 * 255 seconds) once the panel reports that arming has started. */
#define NX8_R128_STAY_START_TIMEOUT_US (6 * 1000000LL)
#define NX8_R128_STAY_EXIT_TIMEOUT_US (270 * 1000000LL)
static int64_t s_r128_stay_until_us; /*!< command mutex; written by the send task */
static bool s_r128_saw_arming;       /*!< send task only */
#endif

/* Attempts made at the current target; reset once it is acknowledged. */
static int s_attempts;

static nx8_panel_diag_t s_diag;

/* ------------------------------------------------------------------ trace */

static nx8_trace_mode_t s_trace;

/* Address and type of the message being traced, so trace_flush() can decide
 * whether it is worth printing. */
static uint8_t s_trace_addr;
static uint8_t s_trace_type;

/* One message is accumulated here and flushed as a single log line, so the
 * bytes of a message stay together rather than being interleaved with whatever
 * else is logging. */
static char s_trace_line[160];
static size_t s_trace_len;
static int64_t s_trace_prev_us;

/* Position within the message being traced, and whether its payload carries
 * user code material. */
static int s_trace_index;
/* Half-open range of symbol indices to blank out, so a trace can show the
 * shape of a code-bearing message without showing the code. */
static int s_trace_hide_from;
static int s_trace_hide_to;
static bool s_trace_show_secrets;

void nx8_panel_set_trace_secrets(bool show) {
    s_trace_show_secrets = show;
    if (show) ESP_LOGW(TAG, "trace will include user code bytes IN CLEAR");
}

bool nx8_panel_trace_secrets(void) { return s_trace_show_secrets; }

void nx8_panel_set_trace(nx8_trace_mode_t mode) {
    s_trace = mode;
    ESP_LOGI(TAG, "bus trace: %s", nx8_trace_mode_name(mode));
}

nx8_trace_mode_t nx8_panel_trace_mode(void) { return s_trace; }

const char *nx8_trace_mode_name(nx8_trace_mode_t mode) {
    switch (mode) {
        case NX8_TRACE_KEYPADS: return "keypads only";
        case NX8_TRACE_ALL:     return "everything";
        default:                return "off";
    }
}

/**
 * Trace a message we are about to transmit.
 *
 * The receive path never sees these: reception is reset around a transmission
 * so we do not decode our own echo. That left our own frames as the one thing
 * a bus trace could not show, which is unhelpful precisely when what we send is
 * the thing under suspicion.
 */
static void trace_tx(const uint8_t *msg, size_t len) {
    if (!s_trace) return;

    char line[96];
    size_t at = 0;
    int hdr = len > 1 ? nx8_header_len(msg[1]) : 2;
    int from = 0, to = 0;
    if (len > 1 && !s_trace_show_secrets) nx8_trace_hide_range(msg[1], &from, &to);

    for (size_t i = 0; i < len && at < sizeof(line) - 4; i++) {
        bool hide = ((int)i >= from && (int)i < to);
        int n = snprintf(line + at, sizeof(line) - at, i ? " %s" : "%s", hide ? ".." : "");
        if (!hide) n = snprintf(line + at, sizeof(line) - at, i ? " %02x" : "%02x", msg[i]);
        if (n > 0) at += (size_t)n;
    }
    (void)hdr;
    ESP_LOGI(TAG, "      TX -> %s", line);
}

/** Is this message worth printing under the current filter? */
static bool trace_interesting(void) {
    if (s_trace == NX8_TRACE_ALL) return true;
    if (s_trace != NX8_TRACE_KEYPADS) return false;

    /* Panel status broadcasts go to 0x00-0x07 and are pure noise here. */
    if (s_trace_addr <= 0x07) return false;

    /* Supervision runs constantly and says nothing about keypresses. */
    if (s_trace_type == 0x10 || s_trace_type == 0x44 || s_trace_type == 0x96) return false;
    return true;
}

static void trace_flush(void) {
    if (!s_trace_len) return;
    if (trace_interesting()) ESP_LOGI(TAG, "%s", s_trace_line);
    s_trace_len = 0;
}

/** Append to the message being traced, if there is one. */
static void trace_note(const char *fmt, ...) {
    if (!s_trace || !s_trace_len || s_trace_len >= sizeof(s_trace_line) - 2) return;

    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(s_trace_line + s_trace_len, sizeof(s_trace_line) - s_trace_len, fmt, ap);
    va_end(ap);
    if (n > 0) s_trace_len += (size_t)n < sizeof(s_trace_line) - s_trace_len
                                  ? (size_t)n : sizeof(s_trace_line) - s_trace_len - 1;
}

static void trace_symbol(uint16_t sym) {
    if (!s_trace) return;

    if (sym & 0x100) {
        /* Ninth bit set: a new message begins, so the previous one is done. */
        trace_flush();

        int64_t now = esp_timer_get_time();
        int64_t gap_ms = s_trace_prev_us ? (now - s_trace_prev_us) / 1000 : 0;
        s_trace_prev_us = now;

        int n = snprintf(s_trace_line, sizeof(s_trace_line), "%5lld %9lld: %03x",
                         (long long)gap_ms, (long long)(now / 1000), sym);
        s_trace_len = n > 0 ? (size_t)n : 0;
        s_trace_index = 1;
        s_trace_hide_from = s_trace_hide_to = 0;
        s_trace_addr = (uint8_t)(sym & 0xff);
        s_trace_type = 0;
        return;
    }

    if (!s_trace_len || s_trace_len >= sizeof(s_trace_line) - 4) return;

    /*
     * Second symbol is the message type. Two kinds carry user code material and
     * neither may reach the RAM ring in clear -- these lines are readable over
     * the network console, so anything printed here is effectively public.
     *
     *   0x70  pin-return, panel -> keypad. Layout unknown, so blank the lot.
     *   0xd0  code + function, keypad -> panel. Layout known, so blank just the
     *         two packed code bytes and leave the function byte visible; that
     *         byte is what distinguishes a disarm from a request to enter
     *         installer programming, and it is not a secret.
     *
     * Bit 7 of the type means a source-address byte follows, which shifts the
     * payload along by one.
     */
    if (s_trace_index == 1) {
        s_trace_type = (uint8_t)(sym & 0xff);
        if (nx8_base_type(s_trace_type) == 0x63 || !s_trace_show_secrets) {
            nx8_trace_hide_range(s_trace_type, &s_trace_hide_from, &s_trace_hide_to);
        }
    }

    int n;
    if (s_trace_index >= s_trace_hide_from && s_trace_index < s_trace_hide_to) {
        n = snprintf(s_trace_line + s_trace_len, sizeof(s_trace_line) - s_trace_len, " ..");
    } else {
        n = snprintf(s_trace_line + s_trace_len, sizeof(s_trace_line) - s_trace_len, " %02x", sym);
    }
    if (n > 0) s_trace_len += (size_t)n;
    s_trace_index++;
}

/* Receive-side scratch, owned by the receive task. */
static uint8_t s_msg[NX8_MSG_MAX];
/* Bytes of header before the payload: address + type, plus a source address
 * when the type has bit 7 set. */
static int s_hdr_len = 2;
static uint16_t s_pushback;
static bool s_have_pushback;

/* Message starts seen per destination address; diagnostics only. */
static uint32_t s_addr_census[256];

void nx8_panel_addr_census(uint32_t out[256]) {
    memcpy(out, (const void *)s_addr_census, sizeof(s_addr_census));
}

/* Tick at which each zone stops being reported as open. */
static TickType_t s_zone_deadline[NX8_MAX_ZONES];

/* ------------------------------------------------------------- publishing */

/**
 * Hand the status change to the notify task.
 *
 * Observers must never run on the bus tasks: the UI observer waits on the LVGL
 * lock, which a full-screen redraw holds for tens of milliseconds, and a
 * receive task stalled that long stops answering the panel's supervision polls.
 */
/* Address survey state. While surveying we answer nothing, so what the panel
 * sees on the bus is exactly what it would see without us. */
static nx8_survey_t s_survey;
static bool s_surveying;
static int64_t s_survey_end_us;
static int64_t s_last_polled_us;  /*!< when the panel last polled *us* */
static int64_t s_last_survey_us;
static bool s_addr_committed;

static void survey_tick(void);

/** Point every outgoing message at @p addr. */
static void set_keypad_addr(uint8_t addr) {
    s_cfg.keypad_addr = addr;
    s_cmd_stay[2] = s_cmd_away[2] = s_cmd_off[2] = addr;
}

static void publish(void) {
    if (s_notify_task) xTaskNotifyGive(s_notify_task);
}

static void nx8_notify_task(void *arg) {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        nx8_panel_status_t snapshot;
        observer_t observers[NX8_MAX_OBSERVERS];
        int count;
        bool changed;

        xSemaphoreTake(s_mutex, portMAX_DELAY);
        s_status.code_set = s_code_set;
        changed = memcmp(&s_status, &s_last_notified, sizeof(s_status)) != 0;
        if (changed) s_last_notified = s_status;
        snapshot = s_status;
        count = s_observer_count;
        memcpy(observers, s_observers, sizeof(observers));
        xSemaphoreGive(s_mutex);

        if (!changed) continue;
        /* Call them outside the lock: observers block on the LVGL lock and on
         * the network. */
        for (int i = 0; i < count; i++) {
            observers[i].cb(&snapshot, observers[i].ctx);
        }
    }
}

/* ---------------------------------------------------------------- parsing */

/**
 * Partition status, message 0x18.  Byte layout follows the NX-584 partition
 * status message: s_msg[2] is the partition number and s_msg[3..8] are the
 * condition flag bytes.
 */
static void parse_partition(void) {
    const uint8_t f1 = s_msg[3]; /* bit1 fire, bit6 armed, bit7 instant */
    const uint8_t f2 = s_msg[4]; /* bit0 alarm, bit1 siren, bit3 memory, bit4 tamper */
    const uint8_t f3 = s_msg[5]; /* bit2 stay, bit3 chime, bit4 entry, bit6/7 exit */
    const uint8_t user = s_msg[7];
    const uint8_t f5 = s_msg[8]; /* bit0 bypass, bit2 ready, bit4 pin accepted, bit7 tone */

    const bool armed = f1 & 0x40;
    const bool alarm = f2 & 0x01;
    const bool stay = f3 & 0x04;
    const bool entry = f3 & 0x10;
    const bool exit_delay = f3 & 0xc0;

    /* The acceptance beep and the "valid PIN accepted" flag both mean the panel
     * is mid-transition, so its armed bit cannot be trusted this instant. */
    const bool stable = (f5 & 0x90) == 0;
    s_stable = stable;

    s_r2arm = (f5 & 0x04) != 0;
    s_currentstate = armed ? (stay ? NX8_TGT_STAY : NX8_TGT_AWAY) : NX8_TGT_OFF;

    if (stable) {
        s_target = s_currentstate;
        if (s_first_status) {
            /* Adopt whatever the panel is doing rather than fighting it. Not
             * guarded like the resets below: this fires once, on the first
             * status message after boot, and arming is refused outright for the
             * first NX8_ARM_GRACE_MS regardless. */
            s_new_target = s_currentstate;
            s_first_status = false;
        }
        if (s_acked_target >= 0) {
            /*
             * The command we sent was acknowledged and the panel has settled,
             * so stop asking for it -- but only if it is still what is being
             * asked for. This runs on the receive task while a user request can
             * land from the UI, MQTT or the console at any moment, and
             * overwriting one here dropped it with no error and no log entry.
             * Comparing first keeps the intent ("retire the target I completed")
             * without touching a target somebody has since replaced.
             */
            if (s_new_target == s_acked_target) s_new_target = s_currentstate;
            s_acked_target = NX8_ACK_STABLE;
        }
    } else if (s_acked_target == NX8_ACK_STABLE) {
        /* Someone armed or disarmed at a physical keypad. Track it so the send
         * task does not immediately undo it with a stale target. */
        s_acked_target = s_new_target;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_status.armed = armed;
    s_status.stay = stay;
    s_status.alarm = alarm;
    s_status.siren = (f2 & 0x02) != 0;
    s_status.alarm_memory = (f2 & 0x08) != 0;
    s_status.tamper = (f2 & 0x10) != 0;
    s_status.fire = (f1 & 0x02) != 0;
    s_status.instant = (f1 & 0x80) != 0;
    s_status.chime = (f3 & 0x08) != 0;
    s_status.entry_delay = entry;
    s_status.exit_delay = exit_delay;
    s_status.ready_to_arm = s_r2arm;
    s_status.bypass_active = (f5 & 0x01) != 0;
    s_status.last_user = user;

    nx8_arm_state_t previous = s_status.state;

    if (alarm) {
        s_status.state = NX8_ARM_TRIGGERED;
    } else if (armed && entry) {
        s_status.state = NX8_ARM_PENDING;
    } else if (exit_delay) {
        s_status.state = NX8_ARM_ARMING;
    } else if (armed) {
        s_status.state = stay ? NX8_ARM_ARMED_STAY : NX8_ARM_ARMED_AWAY;
    } else {
        s_status.state = NX8_ARM_DISARMED;
    }
    nx8_arm_state_t now = s_status.state;
    xSemaphoreGive(s_mutex);

    if (now != previous) {
        switch (now) {
            case NX8_ARM_TRIGGERED:
                evlog_add(EVLOG_ALARM, "TRIGGERED (zones 0x%llx)",
                          (unsigned long long)s_status.zones_open);
                break;
            case NX8_ARM_ARMED_AWAY:
            case NX8_ARM_ARMED_STAY:
                evlog_add(EVLOG_ARM, "%s by user %u", nx8_arm_state_name(now), user);
                break;
            case NX8_ARM_DISARMED:
                if (previous != NX8_ARM_UNKNOWN) evlog_add(EVLOG_DISARM, "by user %u", user);
                break;
            case NX8_ARM_ARMING:
                /* Exit delay. This used to fall into `default` and record
                 * nothing, so an arm was invisible unless it ran all the way
                 * to armed -- exactly the case that needed explaining. */
                evlog_add(EVLOG_ARM, "exit delay started (user %u)", user);
                break;
            case NX8_ARM_PENDING:
                evlog_add(EVLOG_ALARM, "entry delay started");
                break;
            default:
                evlog_add(EVLOG_BUS, "state -> %s", nx8_arm_state_name(now));
                break;
        }
    }

    publish();
}

/** Read a zone bitmap out of the six payload bytes of a status message. */
static uint64_t zone_bitmap(void) {
    uint64_t bits = 0;
    for (int z = 0; z < s_cfg.zone_count; z++) {
        if (s_msg[2 + z / 8] & (1u << (z % 8))) bits |= (uint64_t)1 << z;
    }
    return bits;
}

/** Triggered zones, message 0x04. */
static void parse_zones(void) {
    uint64_t bits = zone_bitmap();
    TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(s_cfg.zone_hold_ms);

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    for (int z = 0; z < s_cfg.zone_count; z++) {
        if (bits & ((uint64_t)1 << z)) {
            /* The panel reports the trip, not the duration, so hold the zone
             * open for a while and let each fresh report extend it. */
            s_zone_deadline[z] = deadline;
            s_status.zones_open |= (uint64_t)1 << z;
        }
    }
    xSemaphoreGive(s_mutex);

    publish();
}

/** Bypassed zones, message 0x07. Reported as-is, with no hold time. */
static void parse_bypass(void) {
    uint64_t bits = zone_bitmap();

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_status.zones_bypassed = bits;
    xSemaphoreGive(s_mutex);

    publish();
}

static void expire_zones(void) {
    TickType_t now = xTaskGetTickCount();
    bool any = false;

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    for (int z = 0; z < s_cfg.zone_count; z++) {
        if ((s_status.zones_open & ((uint64_t)1 << z)) &&
            (int32_t)(now - s_zone_deadline[z]) >= 0) {
            s_status.zones_open &= ~((uint64_t)1 << z);
            any = true;
        }
    }
    xSemaphoreGive(s_mutex);

    if (any) publish();
}

/* ----------------------------------------------------------- receive task */

/**
 * Pull the next symbol, honouring a one-symbol pushback so a message that ends
 * early can hand the next message's start symbol back to the top-level loop.
 */
static bool next_symbol(uint16_t *out, TickType_t timeout) {
    if (s_have_pushback) {
        /* Already traced when it was first read. */
        *out = s_pushback;
        s_have_pushback = false;
        return true;
    }
    if (nx8_bus_read(out, timeout) != ESP_OK) return false;
    trace_symbol(*out);
    return true;
}

/**
 * Read payload bytes into s_msg[from..to).  A symbol with the ninth bit set is
 * the start of a new message, which means we lost sync: push it back and let
 * the caller abandon this one instead of eating into the next.
 */
static bool read_payload(int from, int to) {
    for (int i = from; i < to; i++) {
        uint16_t sym;
        if (!next_symbol(&sym, pdMS_TO_TICKS(500))) {
            s_diag.timeouts++;
            trace_note("  <- timed out");
            return false;
        }
        if (sym & 0x100) {
            s_pushback = sym;
            s_have_pushback = true;
            s_diag.resyncs++;
            trace_note("  <- truncated");
            return false;
        }
        s_msg[i] = (uint8_t)sym;
    }
    return true;
}

/** Read the two trailing CRC bytes and verify them over s_msg[0..len). */
static bool crc_ok(int len) {
    if (!read_payload(len, len + 2)) return false;

    uint16_t crc = nx8_bus_crc(s_msg, len);
    if (s_msg[len] == (crc & 0xff) && s_msg[len + 1] == (crc >> 8)) {
        s_diag.messages++;
        return true;
    }

    /* Worth calling out separately from a timeout or a lost sync: a steady
     * stream of CRC failures means the bit time or the RX polarity is wrong,
     * whereas silence means the wiring is. Both used to look identical. */
    s_diag.crc_failures++;
    if (nx8_base_type(s_msg[1]) == 0x63) trace_note("  <- CRC FAIL");
    else trace_note("  <- CRC FAIL (want %02x %02x)", crc & 0xff, crc >> 8);
    return false;
}

/*
 * Decode a panel broadcast.
 *
 * @return true only if the whole message, CRC included, was consumed. That is
 *         the one condition under which the bus is known to be idle -- see the
 *         send window at the call site.
 */
static bool handle_status_message(void) {
    bool clean = false;

    /* parse_zones()/parse_partition() and the lengths below all assume the
     * payload starts at s_msg[2]. The panel has never been seen to broadcast
     * status in long form; if it ever does, skip it rather than misparse it. */
    if (s_hdr_len != 2) {
        trace_note("  (long-form status, skipped)");
        return false;
    }

    switch (s_msg[1]) {
        case 0x04: /* triggered zones */
            trace_note("  zones");
            if (read_payload(2, 8) && crc_ok(8)) { parse_zones(); clean = true; }
            break;
        case 0x07: /* bypassed zones */
            trace_note("  bypass");
            if (read_payload(2, 8) && crc_ok(8)) { parse_bypass(); clean = true; }
            break;
        case 0x18: /* partition status */
            trace_note("  partition");
            if (!read_payload(2, 10)) break;
            if (s_msg[2] == 0) {
                if (crc_ok(10)) { parse_partition(); clean = true; }
            } else {
                clean = read_payload(10, 12); /* another partition; drop its CRC */
            }
            break;
        case 0x01:
            if (read_payload(2, 12)) clean = crc_ok(12);
            break;
        case 0x00: case 0x02: case 0x03: case 0x05: case 0x06:
        case 0x08: case 0x09: case 0x0a: case 0x0b: case 0x0c:
        /* 0x0d appears on a live NX-6v2 and is the same eight-byte shape;
         * without this it fell to `default` and its payload was skipped. */
        case 0x0d:
            if (read_payload(2, 8)) clean = crc_ok(8);
            break;
        default:
            /* Unknown length: nothing to do but wait for the next start symbol.
             * Note this leaves the payload unread, so the bus is emphatically
             * NOT idle when we return. */
            break;
    }

    return clean;
}

static void handle_panel_event_reply(const uint8_t *payload) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    bool requested = payload[1] == s_requested_event_index;
    uint32_t generation = s_event_request_generation;
    xSemaphoreGive(s_mutex);
    if (!requested) return;

    trace_note("  panel event");
    s_diag.panel_event_replies++;
    esp_err_t err = nx8_bus_send(s_ack_panel, sizeof(s_ack_panel));
    if (err != ESP_OK) ESP_LOGW(TAG, "panel event ack failed: %s", esp_err_to_name(err));

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (payload[1] == s_requested_event_index && generation == s_event_request_generation) {
        s_event_valid = nx8_r128_event_parse(payload, NX8_R128_EVENT_LEN, &s_event_reply);
        s_requested_event_index = -1;
        xSemaphoreGive(s_event_done);
    }
    xSemaphoreGive(s_mutex);
}

static void handle_message_for_us(void) {
    const int hdr = s_hdr_len;

    switch (nx8_base_type(s_msg[1])) {
        case 0x10: { /* supervision poll -- an unanswered one trips the panel's service LED */
            trace_note("  POLL for us");
            if (!crc_ok(hdr)) break;

            int64_t t0 = esp_timer_get_time();
            esp_err_t err = nx8_bus_send(s_ack_poll, sizeof(s_ack_poll));
            if (err != ESP_OK) {
                s_diag.poll_ack_failures++;
                ESP_LOGW(TAG, "could not answer supervision poll (%" PRIu32 " so far): %s",
                         s_diag.poll_ack_failures, esp_err_to_name(err));
                break;
            }
            s_diag.poll_acks++;
            /* How long the panel waited for us is the number that decides
             * whether enrolment holds; see the RX-latency note in the README. */
            trace_note("  acked in %lld ms", (long long)((esp_timer_get_time() - t0) / 1000));
            break;
        }
        case 0x40: /* our last command was accepted */
            trace_note("  ACK for us");
            if (crc_ok(hdr)) xSemaphoreGive(s_acked);
            break;
        case 0x60: /* programming location data, or the ack for a write */
            trace_note("  location data");
            if (read_payload(hdr, hdr + 3 + NX8_PROG_WINDOW) &&
                crc_ok(hdr + 3 + NX8_PROG_WINDOW)) {
                s_prog_reply_valid =
                    nx8_prog_parse(&s_msg[hdr], 3 + NX8_PROG_WINDOW, &s_prog_reply);
                if (s_prog_done) xSemaphoreGive(s_prog_done);
            }
            break;
        case 0x63: /* R128 history record, captured in short form */
            if (s_msg[1] == 0x63 && read_payload(hdr, hdr + NX8_R128_EVENT_LEN) &&
                crc_ok(hdr + NX8_R128_EVENT_LEN)) {
                handle_panel_event_reply(&s_msg[hdr]);
            }
            break;
        case 0x70: /* PIN echo, or the answer to a user-code query */
            if (read_payload(hdr, hdr + 6) && crc_ok(hdr + 6)) {
                const uint8_t *p = &s_msg[hdr];
                s_user_reply.user = p[0];
                s_user_reply.present = !(p[1] == NX8_USER_EMPTY && p[2] == NX8_USER_EMPTY);
                user_unpack(&p[1], 2, s_user_reply.code);
                s_user_reply.authority = p[3];
                s_user_reply.partitions = p[4];
                s_user_reply_valid = true;
                if (s_prog_done) xSemaphoreGive(s_prog_done);
                esp_err_t err = nx8_bus_send(s_ack_panel, sizeof(s_ack_panel));
                if (err != ESP_OK) ESP_LOGW(TAG, "PIN echo ack failed: %s", esp_err_to_name(err));
            }
            break;
        default:
            break;
    }
}

static void mark_bus(bool ok) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (!ok) s_latest_event_index = -1;
    bool changed = s_status.bus_ok != ok;
    s_status.bus_ok = ok;
    xSemaphoreGive(s_mutex);

    if (!changed) return;
    evlog_add(EVLOG_BUS, ok ? "keypad bus active" : "keypad bus went quiet");
    publish();
}

/** Commit the surveyed address and start answering to it. */
static void survey_finish(void) {
    uint8_t preferred = s_addr_committed ? s_cfg.keypad_addr : 0;
    uint8_t chosen = nx8_survey_choose(&s_survey, preferred);

    s_surveying = false;
    s_last_survey_us = esp_timer_get_time();

    if (!chosen) {
        ESP_LOGE(TAG, "every keypad address is in use; staying at 0x%02x", s_cfg.keypad_addr);
        evlog_add(EVLOG_ERROR, "no free keypad address");
        return;
    }

    for (int i = 0; i < NX8_ADDR_COUNT; i++) {
        uint8_t addr = nx8_addr_from_index(i);
        const char *state = "free";
        switch (nx8_survey_state(&s_survey, addr)) {
            case NX8_ADDR_TAKEN:    state = "in use"; break;
            case NX8_ADDR_ORPHANED: state = "enrolled but silent"; break;
            default: break;
        }
        ESP_LOGI(TAG, "  0x%02x %-20s (%u polls, %u answers)", addr, state,
                 s_survey.polls[i], s_survey.answers[i]);
    }

    if (chosen != s_cfg.keypad_addr || !s_addr_committed) {
        ESP_LOGW(TAG, "keypad address 0x%02x -> 0x%02x", s_cfg.keypad_addr, chosen);
        evlog_add(EVLOG_BUS, "keypad address 0x%02x", chosen);
        set_keypad_addr(chosen);
        settings_save_keypad_addr(chosen);
    } else {
        ESP_LOGI(TAG, "keeping keypad address 0x%02x", chosen);
    }
    s_addr_committed = true;
}

static void survey_start(const char *why) {
    ESP_LOGW(TAG, "surveying the bus for a free keypad address (%s)", why);
    evlog_add(EVLOG_BUS, "address survey: %s", why);
    nx8_survey_reset(&s_survey);
    s_surveying = true;
    s_survey_end_us = esp_timer_get_time() + (int64_t)NX8_SURVEY_MS * 1000;
}

static void survey_tick(void) {
    static int64_t last_check_us;
    int64_t now = esp_timer_get_time();

    if (s_surveying) {
        if (now >= s_survey_end_us) survey_finish();
        return;
    }
    if (!s_addr_committed) return;

    /* Called from the message loop, so keep the common path free of locks. */
    if (now - last_check_us < 5 * 1000 * 1000) return;
    last_check_us = now;

    /*
     * Only suspect de-enrolment when the panel is demonstrably still
     * supervising somebody. A quiet bus means the panel is off, and changing
     * address because of that would move a working keypad for no reason.
     */
    bool bus_alive;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    bus_alive = s_status.bus_ok;
    xSemaphoreGive(s_mutex);
    if (!bus_alive) return;

    bool others_polled = false;
    for (int i = 0; i < NX8_ADDR_COUNT; i++) {
        if (nx8_addr_from_index(i) == s_cfg.keypad_addr) continue;
        if (s_survey.polls[i]) others_polled = true;
    }

    if (!nx8_survey_due(now, s_last_polled_us, s_last_survey_us, bus_alive, others_polled,
                        NX8_UNPOLLED_US, NX8_RESURVEY_GAP_US)) {
        return;
    }
    survey_start("panel stopped polling us");
}

static void nx8_receive_task(void *arg) {
    int64_t last_message_us = esp_timer_get_time();
    int64_t last_restart_us = last_message_us;

    /* This task has a 250 ms read timeout, so it always comes back round --
     * unless it is genuinely wedged, which is exactly what we want caught. */
    esp_task_wdt_add(NULL);

    for (;;) {
        esp_task_wdt_reset();
        uint16_t sym;

        /* A short timeout keeps zone hold times and the bus watchdog ticking
         * even when the panel goes quiet. */
        if (!next_symbol(&sym, pdMS_TO_TICKS(250))) {
            expire_zones();
            survey_tick();
            if (esp_timer_get_time() - last_message_us > NX8_BUS_SILENCE_US) {
                mark_bus(false);

                /* A panel this quiet is either unplugged or our receive
                 * channel died. The latter is recoverable and nothing else
                 * recovers it, so keep trying at a slow cadence. */
                if (nx8_bus_needs_restart() ||
                    esp_timer_get_time() - last_restart_us > NX8_BUS_RESTART_US) {
                    last_restart_us = esp_timer_get_time();
                    nx8_bus_restart_rx();
                }
            }
            continue;
        }

        /* Only a symbol with the ninth bit set starts a message. */
        if (!(sym & 0x100)) continue;

        /* The send task may only transmit in the window right after a status
         * broadcast, so close that window as soon as the bus is busy again. */
        xSemaphoreTake(s_send_ok, 0);

        s_msg[0] = (uint8_t)(sym & 0xff);
        s_addr_census[s_msg[0]]++;
        if (!next_symbol(&sym, pdMS_TO_TICKS(500))) continue;
        if (sym & 0x100) {
            s_pushback = sym;
            s_have_pushback = true;
            continue;
        }
        s_msg[1] = (uint8_t)sym;

        /*
         * Bit 7 of the type means a source-address byte follows. Confirmed by
         * capture: a keypad sends Cancel as either `d1 c0 04 01` or `51 04 01`,
         * and both forms check out against the CRC. Dispatching on the raw type
         * byte therefore drops every long-form message on the floor -- which
         * would be invisible right up until the panel polled us that way and we
         * failed to answer, lighting its service LED for no discoverable
         * reason.
         */
        s_hdr_len = nx8_header_len(s_msg[1]);
        if (s_hdr_len > 2) {
            if (!next_symbol(&sym, pdMS_TO_TICKS(500))) continue;
            if (sym & 0x100) {
                s_pushback = sym;
                s_have_pushback = true;
                continue;
            }
            s_msg[2] = (uint8_t)sym;
            s_diag.long_form++;
        }

        last_message_us = esp_timer_get_time();
        last_restart_us = last_message_us;
        mark_bus(true);

        /* Feed the survey before dispatch: a poll to a keypad followed by a
         * reply to the panel is what distinguishes a live address from an
         * enrolled-but-missing one. */
        if (s_msg[0] > 0x07 && nx8_base_type(s_msg[1]) == 0x10) {
            nx8_survey_saw_poll(&s_survey, s_msg[0]);
            if (s_msg[0] == s_cfg.keypad_addr) {
                s_last_polled_us = esp_timer_get_time();
                if (s_surveying && s_addr_committed) {
                    /* Still enrolled after all; keep what we have. */
                    ESP_LOGI(TAG, "polled during survey; keeping address 0x%02x",
                             s_cfg.keypad_addr);
                    s_surveying = false;
                }
            }
        } else if (s_msg[0] == NX8_PANEL_ADDR && nx8_base_type(s_msg[1]) == 0x44) {
            nx8_survey_saw_reply(&s_survey);
        } else {
            nx8_survey_saw_other(&s_survey);
        }

        if (s_msg[0] <= 0x07) {
            bool clean = handle_status_message();

            /*
             * Address zero is the panel's own broadcast slot and the bus is
             * quiet right after it, which is when a keypad may speak.
             *
             * Only when we actually reached the end of the message, though.
             * This used to open the window on the address alone: a message that
             * timed out mid-payload, failed its CRC, or had a type whose length
             * we do not know left the payload unread and the window opened
             * anyway. Worst of all is the pushback case, where read_payload()
             * bailed because a *new* message had already begun -- there the
             * window opened while the panel was mid-sentence to somebody else,
             * and our reply would land on top of it.
             */
            if (s_msg[0] == 0x00) {
                if (clean) {
                    xSemaphoreGive(s_send_ok);
                } else {
                    s_diag.send_windows_skipped++;
                    trace_note("  <- send window suppressed");
                }
            }
        } else if (s_msg[0] == NX8_PANEL_ADDR && s_msg[1] == 0x96 &&
                   s_msg[2] == NX8_PANEL_ADDR) {
            int end = s_hdr_len + NX8_R128_EVENT_CURSOR_LEN;
            uint8_t index;
            if (read_payload(s_hdr_len, end) && crc_ok(end) &&
                nx8_r128_event_cursor(&s_msg[s_hdr_len], NX8_R128_EVENT_CURSOR_LEN, &index)) {
                xSemaphoreTake(s_mutex, portMAX_DELAY);
                s_latest_event_index = index;
                xSemaphoreGive(s_mutex);
            }
        } else if (s_msg[0] == s_cfg.keypad_addr && !s_surveying) {
            handle_message_for_us();
        } else {
            /* Traffic for another keypad. We cannot decode its length, so the
             * rest of it arrives as stray symbols -- which is fine, and is
             * exactly what makes the address survey work. */
            trace_note("  (keypad %02x)", s_msg[0]);
        }

        expire_zones();
        survey_tick();
    }
}

/* -------------------------------------------------------------- send task */

static nx8_stay_path_t stay_path(void) {
    if (settings_load_model() != NX8_MODEL_R128) return NX8_STAY_LEGACY;
#if CONFIG_NX8_R128_EXPERIMENTAL_STAY
    /* A keypad address's low three bits encode its zero-based area. */
    if ((s_cfg.keypad_addr & 7u) == 0) return NX8_STAY_R128_EXPERIMENTAL;
    return NX8_STAY_UNAVAILABLE;
#else
    return NX8_STAY_UNAVAILABLE;
#endif
}

bool nx8_panel_stay_supported(void) { return stay_path() != NX8_STAY_UNAVAILABLE; }

#if CONFIG_NX8_R128_EXPERIMENTAL_STAY
static void check_r128_stay_result(void) {
    if (!s_r128_stay_until_us) return;

    nx8_panel_status_t status;
    nx8_panel_get_status(&status);
    nx8_arm_state_t state = status.bus_ok ? status.state : NX8_ARM_UNKNOWN;
    if (!s_stable && state != NX8_ARM_ARMING) state = NX8_ARM_UNKNOWN;
    int64_t now_us = esp_timer_get_time();
    if (state == NX8_ARM_ARMING && !s_r128_saw_arming) {
        xSemaphoreTake(s_cmd_mutex, portMAX_DELAY);
        s_r128_stay_until_us = now_us + NX8_R128_STAY_EXIT_TIMEOUT_US;
        xSemaphoreGive(s_cmd_mutex);
    }
    bool expired = now_us >= s_r128_stay_until_us;
    nx8_r128_stay_result_t result = nx8_r128_stay_result(&s_r128_saw_arming, state, expired);
    if (result == NX8_R128_STAY_WAITING) return;

    xSemaphoreTake(s_cmd_mutex, portMAX_DELAY);
    s_r128_stay_until_us = 0;
    if (s_new_target == NX8_TGT_STAY) {
        s_new_target = s_currentstate;
        s_acked_target = NX8_ACK_STABLE;
    }
    xSemaphoreGive(s_cmd_mutex);

    switch (result) {
        case NX8_R128_STAY_CONFIRMED:
            evlog_add(EVLOG_ARM, "Reliance Stay confirmed");
            break;
        case NX8_R128_STAY_WRONG_MODE:
            evlog_add(EVLOG_ERROR, "Reliance Stay requested, panel armed Away");
            break;
        case NX8_R128_STAY_CANCELED:
            evlog_add(EVLOG_ERROR, "Reliance Stay canceled");
            break;
        case NX8_R128_STAY_TIMEOUT:
            evlog_add(EVLOG_ERROR, "Reliance Stay outcome timed out");
            break;
        default:
            break;
    }
}

static void send_r128_stay(void) {
    nx8_panel_status_t status;
    nx8_panel_get_status(&status);

    xSemaphoreTake(s_cmd_mutex, portMAX_DELAY);
    if (s_new_target != NX8_TGT_STAY || s_r128_stay_until_us || s_surveying ||
        !status.bus_ok || status.state != NX8_ARM_DISARMED ||
        !s_stable || !s_r2arm || s_currentstate != NX8_TGT_OFF) {
        xSemaphoreGive(s_cmd_mutex);
        return;
    }

    uint8_t cmd[NX8_R128_STAY_FRAME_LEN];
    nx8_r128_stay_frame(s_cfg.keypad_addr, cmd);
    s_r128_saw_arming = false;
    s_r128_stay_until_us = esp_timer_get_time() + NX8_R128_STAY_START_TIMEOUT_US;
    s_acked_target = NX8_ACK_SENT;
    s_attempts = 0;
    xSemaphoreGive(s_cmd_mutex);

    xSemaphoreTake(s_acked, 0);
    trace_note("      TX -> experimental Reliance Stay (Area 1)");
    esp_err_t err = nx8_bus_send(cmd, sizeof(cmd));
    if (err == ESP_OK) {
        s_diag.commands_sent++;
        s_diag.r128_stay_sent++;
        if (xSemaphoreTake(s_acked, pdMS_TO_TICKS(NX8_ACK_TIMEOUT_MS)) != pdTRUE) {
            ESP_LOGW(TAG, "Reliance Stay not acknowledged");
        }
    } else {
        ESP_LOGW(TAG, "Reliance Stay send failed: %s", esp_err_to_name(err));
    }
    /* Any slot offered during RMT completion or the ACK wait is stale. */
    xSemaphoreTake(s_send_ok, 0);
}
#endif

/** Give up on the pending command and stop asking for it. */
static void abandon_target(int want, const char *why) {
    s_diag.commands_abandoned++;
    evlog_add(EVLOG_ERROR, "gave up on target %d: %s", want, why);
    ESP_LOGE(TAG, "giving up on target %d after %d attempts: %s",
             want, s_attempts, why);
    /* Same rule as everywhere else that retires a target from a background
     * task: giving up on what we were asked for must not discard what we are
     * being asked for now. */
    if (s_new_target == want) s_new_target = s_currentstate;
    s_acked_target = NX8_ACK_STABLE;
    s_attempts = 0;
}

static void nx8_send_task(void *arg) {
    /* Deliberately NOT watchdogged: it blocks on s_send_ok until the panel
     * offers a slot, which on a quiet bus is legitimately a long time. */
    int64_t retry_after_us = 0;
    for (;;) {
        TickType_t wait = portMAX_DELAY;
#if CONFIG_NX8_R128_EXPERIMENTAL_STAY
        check_r128_stay_result();
        if (s_r128_stay_until_us) wait = pdMS_TO_TICKS(1000);
#endif
        if (xSemaphoreTake(s_send_ok, wait) != pdTRUE) continue;

        /* Programming goes first: it is a foreground request with somebody
         * waiting on the answer, and it is rare. */
        xSemaphoreTake(s_cmd_mutex, portMAX_DELAY);
        size_t prog_len = s_prog_tx_len;
        uint32_t generation = s_prog_tx_generation;
        uint8_t prog[sizeof(s_prog_tx)];
        if (prog_len) {
            memcpy(prog, s_prog_tx, prog_len);
            s_prog_tx_len = 0;
        }
        xSemaphoreGive(s_cmd_mutex);

        if (prog_len) {
            trace_tx(prog, prog_len);
            esp_err_t perr = nx8_bus_send(prog, prog_len);
            if (perr != ESP_OK) {
                ESP_LOGW(TAG, "programming request not sent: %s", esp_err_to_name(perr));
            }
            xSemaphoreTake(s_cmd_mutex, portMAX_DELAY);
            if (generation == s_prog_tx_generation) {
                s_prog_tx_result = perr;
                xSemaphoreGive(s_prog_sent);
            }
            xSemaphoreGive(s_cmd_mutex);
            continue;
        }

        int want = s_new_target;
#if CONFIG_NX8_R128_EXPERIMENTAL_STAY
        if (want == NX8_TGT_STAY && s_r128_stay_until_us) continue;
#endif
        nx8_send_ctx_t decision = {
            .stay_path = want == NX8_TGT_STAY ? stay_path() : NX8_STAY_LEGACY,
            .current = s_currentstate,
            .target = s_target,
            .want = want,
            .acked = s_acked_target,
            .stable = s_stable,
            .ready_to_arm = s_r2arm,
            .code_set = s_code_set,
            .attempts = s_attempts,
            .max_attempts = NX8_MAX_SEND_ATTEMPTS,
            .require_ready_to_disarm = NX8_REQUIRE_READY_TO_DISARM,
        };

        /* The decision itself is pure and lives in nx8_logic.c, where its
         * awkward cases -- above all "never disarm an already-disarmed panel,
         * because that message arms it" -- are covered by host tests. */
        nx8_send_action_t action = nx8_decide_send(&decision);

        switch (action) {
            case NX8_SEND_NOTHING:
                continue;
            case NX8_SEND_CLEAR_TARGET:
                /* `want` was read at the top of this iteration; a request that
                 * arrived since is newer than the decision being acted on. */
                if (s_new_target == want) s_new_target = s_currentstate;
                s_attempts = 0;
                continue;
            case NX8_SEND_GIVE_UP:
                abandon_target(want, "no acknowledgement");
                continue;
#if CONFIG_NX8_R128_EXPERIMENTAL_STAY
            case NX8_SEND_R128_STAY:
                if (!s_attempts || esp_timer_get_time() >= retry_after_us) send_r128_stay();
                continue;
#endif
            default:
                break;
        }

        /* Reconsider a retry on a fresh slot after the gap. Sleeping here
         * would leave both the slot and the panel state stale. */
        if (s_attempts > 0 && esp_timer_get_time() < retry_after_us) continue;

        /* Snapshot the command under the transmit lock: the code bytes are
         * rewritten from the UI task, so clearing the code mid-flight would
         * otherwise put a 0000 code on the wire. */
        uint8_t cmd[sizeof(s_cmd_off)];
        size_t cmd_len = 0;

        xSemaphoreTake(s_cmd_mutex, portMAX_DELAY);
        switch (action) {
            case NX8_SEND_ARM_AWAY: memcpy(cmd, s_cmd_away, sizeof(s_cmd_away)); cmd_len = sizeof(s_cmd_away); break;
            case NX8_SEND_ARM_STAY: memcpy(cmd, s_cmd_stay, sizeof(s_cmd_stay)); cmd_len = sizeof(s_cmd_stay); break;
            case NX8_SEND_DISARM:   memcpy(cmd, s_cmd_off,  sizeof(s_cmd_off));  cmd_len = sizeof(s_cmd_off);  break;
            default: break;
        }
        bool have_code = s_code_set;
        xSemaphoreGive(s_cmd_mutex);

        if (!cmd_len || want != s_new_target || s_surveying) continue;
        if (action == NX8_SEND_DISARM) {
            if (!have_code || s_currentstate == NX8_TGT_OFF) continue;
        } else if (!s_r2arm || s_currentstate != NX8_TGT_OFF) {
            continue;
        }

        s_attempts++;
        s_acked_target = NX8_ACK_SENT;

        /* Drop any ack left over from an earlier exchange, or it would confirm
         * this command before it has even been sent. */
        xSemaphoreTake(s_acked, 0);

        s_diag.commands_sent++;
        evlog_add(EVLOG_ARM, "TRANSMITTING target %d (attempt %d)", want, s_attempts);
        esp_err_t err = nx8_bus_send(cmd, cmd_len);
        if (err != ESP_OK) {
            xSemaphoreTake(s_send_ok, 0);
            retry_after_us = esp_timer_get_time() + NX8_RETRY_GAP_MS * 1000LL;
            ESP_LOGW(TAG, "target %d attempt %d failed to transmit: %s",
                     want, s_attempts, esp_err_to_name(err));
            continue;
        }

        bool acknowledged = xSemaphoreTake(s_acked, pdMS_TO_TICKS(NX8_ACK_TIMEOUT_MS)) == pdTRUE;
        xSemaphoreTake(s_send_ok, 0);
        if (acknowledged) {
            s_acked_target = want;
            s_attempts = 0;
        } else {
            retry_after_us = esp_timer_get_time() + NX8_RETRY_GAP_MS * 1000LL;
            ESP_LOGW(TAG, "no acknowledgement for target %d (attempt %d of %d)",
                     want, s_attempts, NX8_MAX_SEND_ATTEMPTS);
        }
    }
}

/* ------------------------------------------------------------- public API */

const char *nx8_source_name(nx8_source_t source) {
    switch (source) {
        case NX8_SRC_TOUCH:   return "touchscreen";
        case NX8_SRC_MQTT:    return "home assistant";
        case NX8_SRC_CONSOLE: return "console";
        case NX8_SRC_STARTUP: return "startup";
        default:              return "unknown";
    }
}

static esp_err_t request_target(int target, nx8_source_t source) {
    static const char *names[] = {"?", "arm away", "arm stay", "disarm"};
    const char *what = (target >= 1 && target <= 3) ? names[target] : "?";

    ESP_RETURN_ON_FALSE(s_ready, ESP_ERR_INVALID_STATE, TAG, "panel not initialised");

    /* Arming during bring-up is far more likely to be spurious than wanted:
     * the touch controller has just come up under the panel screen's buttons.
     * Disarming is never blocked. */
    if (target != NX8_TGT_OFF) {
        int64_t up_ms = esp_timer_get_time() / 1000;
        if (up_ms < NX8_ARM_GRACE_MS) {
            ESP_LOGW(TAG, "refusing '%s' from %s: %lld ms into start-up",
                     what, nx8_source_name(source), (long long)up_ms);
            evlog_add(EVLOG_ERROR, "%s from %s refused (start-up)", what,
                      nx8_source_name(source));
            return ESP_ERR_NOT_FINISHED;
        }
    }

    /* Only ever move between disarmed and an armed mode, never between two
     * armed modes -- the panel will not accept that without a disarm first. */
    esp_err_t reject = ESP_OK;
    nx8_stay_path_t path = target == NX8_TGT_STAY ? stay_path() : NX8_STAY_LEGACY;
    xSemaphoreTake(s_cmd_mutex, portMAX_DELAY);
    if (path == NX8_STAY_UNAVAILABLE) reject = NX8_ERR_STAY_UNAVAILABLE;
#if CONFIG_NX8_R128_EXPERIMENTAL_STAY
    else if (target != NX8_TGT_OFF && s_r128_stay_until_us) reject = ESP_ERR_NOT_FINISHED;
#endif
    else if (target != NX8_TGT_OFF && s_currentstate != NX8_TGT_OFF) reject = ESP_ERR_INVALID_STATE;
    else if (target == NX8_TGT_OFF && s_currentstate == NX8_TGT_OFF) reject = ESP_ERR_NOT_SUPPORTED;
    else if (target == NX8_TGT_OFF && !s_code_set) reject = ESP_ERR_NOT_ALLOWED;
    else if (target != NX8_TGT_OFF && !s_r2arm) reject = ESP_ERR_NOT_FINISHED;

    if (reject == ESP_OK) s_new_target = target;
    xSemaphoreGive(s_cmd_mutex);

    if (reject != ESP_OK) {
        evlog_add(EVLOG_ERROR, "%s from %s refused: %s", what, nx8_source_name(source),
                  nx8_panel_error_text(reject));
        return reject;
    }

    evlog_add(target == NX8_TGT_OFF ? EVLOG_DISARM : EVLOG_ARM, "%s from %s", what,
              nx8_source_name(source));
    return ESP_OK;
}

esp_err_t nx8_panel_arm_away(nx8_source_t source) { return request_target(NX8_TGT_AWAY, source); }
esp_err_t nx8_panel_arm_stay(nx8_source_t source) { return request_target(NX8_TGT_STAY, source); }
esp_err_t nx8_panel_disarm(nx8_source_t source) { return request_target(NX8_TGT_OFF, source); }

esp_err_t nx8_panel_set_code(const char *code) {
    size_t len = code ? strlen(code) : 0;

    ESP_RETURN_ON_FALSE(s_cmd_mutex, ESP_ERR_INVALID_STATE, TAG, "panel not initialised");

    if (len == 0) {
        xSemaphoreTake(s_cmd_mutex, portMAX_DELAY);
        s_cmd_off[5] = s_cmd_off[6] = s_cmd_off[7] = 0;
        s_code_set = false;
        xSemaphoreGive(s_cmd_mutex);
        publish();
        return ESP_OK;
    }
    ESP_RETURN_ON_FALSE(len == 4 || len == 6, ESP_ERR_INVALID_ARG, TAG, "code must be 4 or 6 digits");
    for (size_t i = 0; i < len; i++) {
        ESP_RETURN_ON_FALSE(code[i] >= '0' && code[i] <= '9', ESP_ERR_INVALID_ARG, TAG, "code must be digits");
    }

    xSemaphoreTake(s_cmd_mutex, portMAX_DELAY);

    /* Two digits per byte, first digit in the low nibble. */
    s_cmd_off[5] = (uint8_t)((code[0] - '0') | ((code[1] - '0') << 4));
    s_cmd_off[6] = (uint8_t)((code[2] - '0') | ((code[3] - '0') << 4));
    if (len == 6) {
        /* Inferred from the spare trailing byte of the four-digit message and
         * not verified against a six-digit panel. */
        s_cmd_off[7] = (uint8_t)((code[4] - '0') | ((code[5] - '0') << 4));
        ESP_LOGW(TAG, "six-digit code packing is untested on hardware");
    } else {
        s_cmd_off[7] = 0;
    }
    s_code_set = true;
    xSemaphoreGive(s_cmd_mutex);

    publish();
    return ESP_OK;
}

bool nx8_panel_has_code(void) { return s_code_set; }

esp_err_t nx8_panel_add_observer(nx8_panel_observer_t cb, void *ctx) {
    ESP_RETURN_ON_FALSE(cb, ESP_ERR_INVALID_ARG, TAG, "no callback");
    ESP_RETURN_ON_FALSE(s_mutex, ESP_ERR_INVALID_STATE, TAG, "panel not initialised");

    /* ha_mqtt registers from a button callback long after the notify task is
     * running, so this cannot be an unguarded append -- the task would walk a
     * half-written function pointer. */
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    bool room = s_observer_count < NX8_MAX_OBSERVERS;
    if (room) s_observers[s_observer_count++] = (observer_t){.cb = cb, .ctx = ctx};
    xSemaphoreGive(s_mutex);

    ESP_RETURN_ON_FALSE(room, ESP_ERR_NO_MEM, TAG, "too many observers");
    return ESP_OK;
}

void nx8_panel_get_status(nx8_panel_status_t *out_status) {
    if (!out_status) return;
    if (!s_mutex) {
        memset(out_status, 0, sizeof(*out_status));
        return;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    *out_status = s_status;
    xSemaphoreGive(s_mutex);
}

uint8_t nx8_panel_zone_count(void) { return s_cfg.zone_count; }

uint8_t nx8_panel_keypad_addr(void) { return s_cfg.keypad_addr; }

bool nx8_panel_surveying(void) { return s_surveying; }

esp_err_t nx8_panel_init(const nx8_panel_config_t *config) {
    ESP_RETURN_ON_FALSE(config, ESP_ERR_INVALID_ARG, TAG, "no config");
    ESP_RETURN_ON_FALSE(!s_ready, ESP_ERR_INVALID_STATE, TAG, "already initialised");
    ESP_RETURN_ON_FALSE(config->zone_count >= 1 && config->zone_count <= NX8_MAX_ZONES,
                        ESP_ERR_INVALID_ARG, TAG, "zone_count must be 1..%d", NX8_MAX_ZONES);

    s_cfg = *config;

    /* A stored address wins over the compile-time default: the panel supervises
     * whatever it enrolled, so a rebuild must not silently move us. */
    uint8_t stored = 0;
    if (settings_load_keypad_addr(&stored) && nx8_addr_index(stored) >= 0) {
        s_cfg.keypad_addr = stored;
        s_addr_committed = true;
        ESP_LOGI(TAG, "keypad address 0x%02x (stored)", stored);
    }
    set_keypad_addr(s_cfg.keypad_addr);
    nx8_survey_reset(&s_survey);
    s_last_polled_us = esp_timer_get_time();

    s_mutex = xSemaphoreCreateMutex();
    s_cmd_mutex = xSemaphoreCreateMutex();
    s_prog_done = xSemaphoreCreateBinary();
    s_prog_sent = xSemaphoreCreateBinary();
    s_prog_mutex = xSemaphoreCreateMutex();
    s_event_done = xSemaphoreCreateBinary();
    s_send_ok = xSemaphoreCreateBinary();
    s_acked = xSemaphoreCreateBinary();
    ESP_RETURN_ON_FALSE(s_mutex && s_cmd_mutex && s_send_ok && s_acked &&
                        s_prog_done && s_prog_sent && s_prog_mutex && s_event_done,
                        ESP_ERR_NO_MEM, TAG, "no memory");

    memset(&s_status, 0, sizeof(s_status));
    memset(&s_last_notified, 0, sizeof(s_last_notified));
    s_status.state = NX8_ARM_UNKNOWN;
    s_last_notified.state = NX8_ARM_UNKNOWN;

    ESP_RETURN_ON_ERROR(nx8_bus_init(&s_cfg.bus), TAG, "bus init");

    s_ready = true;

    /* Nothing stored means a fresh device: listen before answering, so the
     * panel sees the bus exactly as it would without us. */
    if (!s_addr_committed) survey_start("no address stored");

    /* Lowest of the three: observers may block on the LVGL lock or on MQTT. */
    BaseType_t ok = xTaskCreate(nx8_notify_task, "nx8_notify", 4096, NULL, 4, &s_notify_task);
    if (ok == pdPASS) ok = xTaskCreate(nx8_receive_task, "nx8_rx", 4096, NULL, 6, NULL);
    /* Below the receive task: a poll we fail to answer is worse than a command
     * that waits one more bus slot. */
    if (ok == pdPASS) ok = xTaskCreate(nx8_send_task, "nx8_tx", 3072, NULL, 5, NULL);

    if (ok != pdPASS) {
        /* Without these the device answers no supervision polls at all, so
         * reporting success here would leave the caller none the wiser. */
        s_ready = false;
        ESP_LOGE(TAG, "could not start the bus tasks");
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "panel up: keypad address 0x%02x, %d zones", s_cfg.keypad_addr, s_cfg.zone_count);
    return ESP_OK;
}

void nx8_panel_get_diag(nx8_panel_diag_t *out_diag) {
    if (out_diag) *out_diag = s_diag;
}

/* ------------------------------------------------- installer programming */

/** How long to wait for the panel to answer a programming request. */
#define NX8_PROG_TIMEOUT_MS 2000

/**
 * Queue a frame and wait for the send result. The caller holds s_prog_mutex
 * until the whole transaction completes.
 */
static esp_err_t prog_queue(uint8_t type, const uint8_t *body, size_t len) {
    if (len + NX8_PROG_HDR > sizeof(s_prog_tx)) return ESP_ERR_INVALID_SIZE;

    xSemaphoreTake(s_cmd_mutex, portMAX_DELAY);
    xSemaphoreTake(s_prog_sent, 0);
    s_prog_tx_generation++;
    s_prog_tx[0] = NX8_PANEL_ADDR;
    s_prog_tx[1] = type;
    s_prog_tx[2] = s_cfg.keypad_addr;
    memcpy(&s_prog_tx[3], body, len);
    s_prog_tx_len = len + NX8_PROG_HDR;
    xSemaphoreGive(s_cmd_mutex);

    bool sent = xSemaphoreTake(s_prog_sent, pdMS_TO_TICKS(NX8_PROG_TIMEOUT_MS)) == pdTRUE;
    xSemaphoreTake(s_cmd_mutex, portMAX_DELAY);
    esp_err_t result = s_prog_tx_result;
    if (!sent) {
        s_prog_tx_len = 0;
        s_prog_tx_generation++; /* Discard a completion from a frame already in flight. */
        result = ESP_ERR_TIMEOUT;
    }
    xSemaphoreGive(s_cmd_mutex);
    if (!sent) ESP_LOGW(TAG, "no transmit window for a panel request");
    return result;
}

esp_err_t nx8_panel_latest_event(uint8_t *index) {
    if (!index) return ESP_ERR_INVALID_ARG;
    if (!s_ready) return ESP_ERR_INVALID_STATE;
    if (settings_load_model() != NX8_MODEL_R128) return ESP_ERR_NOT_SUPPORTED;

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    int latest = s_latest_event_index;
    xSemaphoreGive(s_mutex);
    if (latest < 0) return ESP_ERR_NOT_FOUND;
    *index = (uint8_t)latest;
    return ESP_OK;
}

esp_err_t nx8_panel_read_event(uint8_t index, nx8_panel_event_t *event) {
    if (!event) return ESP_ERR_INVALID_ARG;
    if (!s_ready || s_surveying) return ESP_ERR_INVALID_STATE;
    if (settings_load_model() != NX8_MODEL_R128) return ESP_ERR_NOT_SUPPORTED;

    xSemaphoreTake(s_prog_mutex, portMAX_DELAY);
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    xSemaphoreTake(s_event_done, 0);
    s_requested_event_index = index;
    s_event_request_generation++;
    xSemaphoreGive(s_mutex);

    const uint8_t body[] = {1, index};
    esp_err_t err = prog_queue(0xa3, body, sizeof(body));
    if (err == ESP_OK &&
        xSemaphoreTake(s_event_done, pdMS_TO_TICKS(NX8_PROG_TIMEOUT_MS)) != pdTRUE) {
        err = ESP_ERR_TIMEOUT;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (err == ESP_OK) {
        if (s_event_valid) *event = s_event_reply;
        else err = ESP_ERR_INVALID_RESPONSE;
    }
    s_requested_event_index = -1;
    xSemaphoreGive(s_mutex);
    xSemaphoreGive(s_prog_mutex);
    return err;
}

static esp_err_t prog_read_locked(uint8_t module, uint8_t location, nx8_prog_location_t *out) {
    uint8_t body[2];
    int n = nx8_prog_build_read(module, location, body);

    s_prog_reply_valid = false;
    xSemaphoreTake(s_prog_done, 0);

    /* 0xa0: a read request, long form so our address travels with it. */
    ESP_RETURN_ON_ERROR(prog_queue(0xa0, body, (size_t)n), TAG, "queue read");

    if (xSemaphoreTake(s_prog_done, pdMS_TO_TICKS(NX8_PROG_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGW(TAG, "no answer reading location %u", location);
        return ESP_ERR_TIMEOUT;
    }
    if (!s_prog_reply_valid) return ESP_ERR_INVALID_RESPONSE;
    if (s_prog_reply.location != location) return ESP_ERR_INVALID_RESPONSE;

    s_prog_active = true;
    *out = s_prog_reply;

    /*
     * A location longer than one window arrives in two messages. Without the
     * second, segments 9 and up were read from past the end of the buffer and
     * reported as though they were data -- location 40's fourteen segments
     * showed three bytes of the neighbouring location as timer values.
     */
    if (out->segments > NX8_PROG_WINDOW) {
        uint8_t cont[2] = {(uint8_t)(NX8_PROG_CONT | (module & 0x1f)), location};

        s_prog_reply_valid = false;
        xSemaphoreTake(s_prog_done, 0);
        if (prog_queue(0xa0, cont, sizeof(cont)) == ESP_OK &&
            xSemaphoreTake(s_prog_done, pdMS_TO_TICKS(NX8_PROG_TIMEOUT_MS)) == pdTRUE &&
            s_prog_reply_valid && s_prog_reply.location == location) {
            int want = out->segments - NX8_PROG_WINDOW;
            if (want > NX8_PROG_WINDOW) want = NX8_PROG_WINDOW;
            for (int i = 0; i < want; i++) {
                out->data[NX8_PROG_WINDOW + i] = s_prog_reply.data[i];
            }
            out->have = NX8_PROG_WINDOW + want;
        } else {
            ESP_LOGW(TAG, "location %u: no continuation, segments 9+ unknown", location);
        }
    }
    return ESP_OK;
}

static esp_err_t prog_set_locked(uint8_t module, uint8_t location, int segment, uint8_t value) {
    nx8_prog_location_t loc;
    uint8_t body[3 + NX8_PROG_WINDOW];

    /* One gate, below every console command rather than beside some of them. */
    if (nx8_prog_location_locked((nx8_model_t)settings_load_model(), location)) {
        ESP_LOGW(TAG, "refusing to write location %u", location);
        return ESP_ERR_NOT_ALLOWED;
    }

    /* Read immediately before writing: the window carries the neighbouring
     * locations and a stale copy would put stale bytes back into them. */
    ESP_RETURN_ON_ERROR(prog_read_locked(module, location, &loc), TAG, "read before write");

    if (!nx8_prog_set_segment(&loc, segment, value)) return ESP_ERR_INVALID_ARG;

    /* No short circuit when the value is already what was asked for. Skipping
     * the write there returned success without writing anything, and the
     * console reported it as "verified" -- which is precisely the claim it
     * could not make. Writing it and reading it back costs one bus slot. */

    int n = nx8_prog_build_write(&loc, body);
    if (n < 0) return ESP_ERR_INVALID_STATE;

    evlog_add(EVLOG_BUS, "prog write loc %u seg %d = %u", location, segment, value);
    ESP_RETURN_ON_ERROR(prog_queue(0xe0, body, (size_t)n), TAG, "write");

    /* Verify. A panel that silently ignored the write looks exactly like one
     * that took it, unless the value actually changed. */
    vTaskDelay(pdMS_TO_TICKS(200));
    nx8_prog_location_t after;
    ESP_RETURN_ON_ERROR(prog_read_locked(module, location, &after), TAG, "read back");
    if (after.data[segment] != value) {
        ESP_LOGE(TAG, "location %u segment %d still reads %u, wanted %u",
                 location, segment, after.data[segment], value);
        return ESP_ERR_INVALID_RESPONSE;
    }
    return ESP_OK;
}

esp_err_t nx8_prog_read(uint8_t module, uint8_t location, nx8_prog_location_t *out) {
    if (!s_ready) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_prog_mutex, portMAX_DELAY);
    esp_err_t result = prog_read_locked(module, location, out);
    xSemaphoreGive(s_prog_mutex);
    return result;
}

esp_err_t nx8_prog_set(uint8_t module, uint8_t location, int segment, uint8_t value) {
    if (!s_ready) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_prog_mutex, portMAX_DELAY);
    esp_err_t result = prog_set_locked(module, location, segment, value);
    xSemaphoreGive(s_prog_mutex);
    return result;
}

/*
 * Neither entering nor leaving programming mode exists here any more, because
 * neither was ever doing anything.
 *
 * Location reads and writes do not require programming mode. Verified against a
 * live NX-6V2 by submitting a go-to-program code the panel refuses -- its 0x70
 * reply came back 0x00 for refused -- and then reading and writing locations
 * anyway. Both worked. The panel serves configuration to any address that asks,
 * in any mode, with no credential.
 *
 * That mattered for safety, not just tidiness. The old code inferred "we are in
 * programming mode" from a location read succeeding, which proves nothing, and
 * then sent the exit key on that basis. The exit key is the Away key. It armed
 * the house twice.
 *
 * So the request is not sent, the exit is not sent, and nothing needs to track
 * a mode the panel does not require us to be in.
 */

/* --------------------------------------------------------------- user codes */

/*
 * Captured on a live NX-6V2 while adding and deleting a user at the keypad:
 *
 *   08 d5 c8 | 14                   read user 20
 *   c8 70    | 14 ff ff 23 70 03    empty: code bytes are 0xff
 *   08 d3 c8 | 14 ff 34 12 23       set user 20 to 4321
 *   c8 70    | 14 34 12 23 70 03    confirmed
 *
 * The reply is a 0x70, the same type the panel uses to answer a go-to-program
 * request, so which one arrived is decided by what was last asked for.
 */
static esp_err_t user_read_locked(uint8_t user, nx8_user_t *out) {
    uint8_t body[1] = {user};

    s_user_reply_valid = false;
    xSemaphoreTake(s_prog_done, 0);
    ESP_RETURN_ON_ERROR(prog_queue(0xd5, body, sizeof(body)), TAG, "queue user read");

    if (xSemaphoreTake(s_prog_done, pdMS_TO_TICKS(NX8_PROG_TIMEOUT_MS)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (!s_user_reply_valid || s_user_reply.user != user) return ESP_ERR_INVALID_RESPONSE;

    *out = s_user_reply;
    return ESP_OK;
}

static esp_err_t user_write_locked(uint8_t user, const char *code) {
    uint8_t body[5];
    size_t n = code ? strlen(code) : 0;

    if (nx8_user_locked(user)) {
        ESP_LOGW(TAG, "refusing to write user %u", user);
        return ESP_ERR_NOT_ALLOWED;
    }

    if (n != 0 && n != 4 && n != 6) return ESP_ERR_INVALID_ARG;

    /* Read first: the authority byte travels with the code and overwriting it
     * with a guess would change what the user is allowed to do. */
    nx8_user_t before;
    esp_err_t err = user_read_locked(user, &before);
    if (err != ESP_OK) return err;

    body[0] = user;
    body[1] = body[2] = body[3] = NX8_USER_EMPTY;
    for (size_t i = 0; i < n; i++) {
        if (code[i] < '0' || code[i] > '9') return ESP_ERR_INVALID_ARG;
        uint8_t d = (uint8_t)(code[i] - '0');
        /* Four digits occupy the last two bytes; six fill all three. */
        size_t slot = (n == 4 ? 1 : 0) + i / 2;
        if (i & 1) body[1 + slot] = (uint8_t)((body[1 + slot] & 0x0f) | (d << 4));
        else       body[1 + slot] = (uint8_t)((body[1 + slot] & 0xf0) | d);
    }
    body[4] = before.authority;

    evlog_add(EVLOG_BUS, "user %u code %s", user, n ? "set" : "cleared");
    ESP_RETURN_ON_ERROR(prog_queue(0xd3, body, sizeof(body)), TAG, "queue user write");

    /* Verify: a write that was ignored looks exactly like one that took. */
    vTaskDelay(pdMS_TO_TICKS(400));
    nx8_user_t after;
    ESP_RETURN_ON_ERROR(user_read_locked(user, &after), TAG, "read back");
    if (after.present != (n != 0)) return ESP_ERR_INVALID_RESPONSE;
    if (n && strcmp(after.code, code) != 0) return ESP_ERR_INVALID_RESPONSE;
    return ESP_OK;
}

esp_err_t nx8_user_read(uint8_t user, nx8_user_t *out) {
    if (!s_ready) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_prog_mutex, portMAX_DELAY);
    esp_err_t result = user_read_locked(user, out);
    xSemaphoreGive(s_prog_mutex);
    return result;
}

esp_err_t nx8_user_write(uint8_t user, const char *code) {
    if (!s_ready) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_prog_mutex, portMAX_DELAY);
    esp_err_t result = user_write_locked(user, code);
    xSemaphoreGive(s_prog_mutex);
    return result;
}

/* ------------------------------------------------------------ zone bypass */

/* The Bypass key, and the message that follows it carrying the zone. Captured
 * from a keypad: `d1 08 01` to enter bypass mode, `d2 <zone-1>` per zone, then
 * `d1 08 01` again to leave. */
#define NX8_BTN_BYPASS 0x08

static esp_err_t zone_bypass_locked(uint8_t zone, bool bypassed) {
    uint8_t enter[2] = {NX8_BTN_BYPASS, 0x01};
    uint8_t pick[1];

    if (zone < 1 || zone > nx8_panel_zone_count()) return ESP_ERR_INVALID_ARG;

    nx8_panel_status_t st;
    nx8_panel_get_status(&st);
    bool now = (st.zones_bypassed & ((uint64_t)1 << (zone - 1))) != 0;
    if (now == bypassed) return ESP_OK; /* a toggle sent here would undo it */

    pick[0] = (uint8_t)(zone - 1);

    ESP_RETURN_ON_ERROR(prog_queue(0xd1, enter, sizeof(enter)), TAG, "bypass mode");
    ESP_RETURN_ON_ERROR(prog_queue(0xd2, pick, sizeof(pick)), TAG, "zone");
    ESP_RETURN_ON_ERROR(prog_queue(0xd1, enter, sizeof(enter)), TAG, "leave");

    evlog_add(EVLOG_BUS, "zone %u %s", zone, bypassed ? "bypassed" : "unbypassed");

    /* Confirm from the panel's own bitmap rather than from having transmitted:
     * the status message is the only thing that actually says it took. */
    for (int i = 0; i < 20; i++) {
        vTaskDelay(pdMS_TO_TICKS(200));
        nx8_panel_get_status(&st);
        now = (st.zones_bypassed & ((uint64_t)1 << (zone - 1))) != 0;
        if (now == bypassed) return ESP_OK;
    }
    return ESP_ERR_INVALID_RESPONSE;
}

esp_err_t nx8_zone_bypass(uint8_t zone, bool bypassed) {
    if (!s_ready) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_prog_mutex, portMAX_DELAY);
    esp_err_t result = zone_bypass_locked(zone, bypassed);
    xSemaphoreGive(s_prog_mutex);
    return result;
}

const char *nx8_panel_error_text(esp_err_t err) {
    switch (err) {
        case ESP_OK:                 return "OK";
        case ESP_ERR_INVALID_STATE:  return "Disarm first";
        /* Distinct from the above: ESP_ERR_INVALID_STATE also means "not
         * initialised" and "no status decoded yet", so a disarm refused for the
         * one reason that is not an error at all -- the panel is already
         * disarmed -- used to come back as the nonsensical "Disarm first". */
        case ESP_ERR_NOT_SUPPORTED:  return "Already disarmed";
        case ESP_ERR_NOT_FINISHED:   return "Not ready to arm";
        case ESP_ERR_NOT_ALLOWED:    return "No code stored";
        case NX8_ERR_STAY_UNAVAILABLE: return "Stay disabled for this panel";
        default:                     return esp_err_to_name(err);
    }
}
