#pragma once
/**
 * NetworX keypad-bus protocol layer.
 *
 * Presents the panel as one partition's arming state plus a set of zones, and
 * accepts arm/disarm requests.  The wire behaviour is a port of
 * HomeAccessoryKid's NX-8-alarm firmware; see docs/PROTOCOL.md. We enrol on
 * the bus as a keypad at
 * address 0x d8, answer the panel's supervision polls, decode the broadcast
 * status messages, and arm or disarm by emulating keypad button presses.
 *
 * Two tasks are started by nx8_panel_init():
 *   - a receive task that decodes the bus and updates the status snapshot
 *   - a send task that waits for a free bus slot and issues pending commands
 */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "nx8_bus/nx8_bus.h"
#include "nx8_panel/nx8_logic.h"

/** Zones carried in a status-04 message: six payload bytes, eight zones each. */
#define NX8_MAX_ZONES 48

/** Default keypad address. Must be a slot the panel is not already using; see
 *  docs/reference/NX6v2_Compatibility_and_Lessons_Learned.md for enrolment. */
#define NX8_DEFAULT_KEYPAD_ADDR 0xd8

typedef struct {
    nx8_arm_state_t state;

    /* Raw partition flags, useful as entity attributes. */
    bool armed;
    bool stay;
    bool alarm;
    bool siren;
    bool alarm_memory;
    bool tamper;
    bool fire;
    bool instant;
    bool chime;
    bool entry_delay;
    bool exit_delay;
    bool ready_to_arm;
    bool bypass_active;
    uint8_t last_user;

    uint64_t zones_open;     /*!< Bit n set => zone n+1 is faulted */
    uint64_t zones_bypassed; /*!< Bit n set => zone n+1 is bypassed */

    bool bus_ok;             /*!< A valid message arrived recently */
    bool code_set;           /*!< A disarm code is stored */
} nx8_panel_status_t;

typedef struct {
    nx8_bus_config_t bus;
    uint8_t keypad_addr;      /*!< Our address on the bus */
    uint8_t zone_count;       /*!< Zones to track, 1..NX8_MAX_ZONES */
    uint32_t zone_hold_ms;    /*!< How long a zone stays "open" after its last report */
} nx8_panel_config_t;

#define NX8_PANEL_DEFAULT_CONFIG()                  \
    {                                               \
        .bus = NX8_BUS_DEFAULT_CONFIG(),            \
        .keypad_addr = NX8_DEFAULT_KEYPAD_ADDR,     \
        .zone_count = 8,                            \
        .zone_hold_ms = 60000,                      \
    }

/**
 * Invoked whenever the status snapshot changes, on a dedicated notify task
 * rather than on the bus tasks -- so an observer may block on the LVGL lock or
 * on the network without disturbing bus timing. It is not LVGL's task either,
 * so take the LVGL lock before touching widgets.
 */
typedef void (*nx8_panel_observer_t)(const nx8_panel_status_t *status, void *ctx);

esp_err_t nx8_panel_init(const nx8_panel_config_t *config);

/** Register a status observer. Call during start-up; the list is not locked. */
esp_err_t nx8_panel_add_observer(nx8_panel_observer_t cb, void *ctx);

void nx8_panel_get_status(nx8_panel_status_t *out_status);

uint8_t nx8_panel_zone_count(void);

/** Address this device answers to on the bus. */
uint8_t nx8_panel_keypad_addr(void);

/** True while listening silently to work out a free address. */
bool nx8_panel_surveying(void);

/**
 * @brief Store the user code used for disarming.
 *
 * NetworX codes are four or six digits. Passing NULL or an empty string
 * forgets the code, after which nx8_panel_disarm() will fail.
 */
esp_err_t nx8_panel_set_code(const char *code);

bool nx8_panel_has_code(void);

/** Where a request came from, so the event log can say who armed the alarm. */
typedef enum {
    NX8_SRC_UNKNOWN = 0,
    NX8_SRC_TOUCH,   /*!< a button on this device's screen */
    NX8_SRC_MQTT,    /*!< Home Assistant, over the broker */
    NX8_SRC_CONSOLE, /*!< the network console */
    NX8_SRC_STARTUP, /*!< internal, during bring-up */
} nx8_source_t;

const char *nx8_source_name(nx8_source_t source);

/** Whether this build offers Stay for the selected panel model. */
bool nx8_panel_stay_supported(void);

#define NX8_ERR_STAY_UNAVAILABLE 0x8100

/**
 * @brief Queue an arm or disarm request; the send task issues it on the next
 *        free bus slot. Experimental Reliance Stay sends once and observes
 *        panel status. Other requests retry until the panel acknowledges.
 *
 * Every call is recorded to the event log with its source, accepted or not.
 * An alarm that arms itself must never again be something the logs cannot
 * explain.
 *
 * @return ESP_OK                 request accepted
 *         ESP_ERR_INVALID_STATE  panel is already in that mode, or is armed and
 *                                would have to be disarmed first
 *         ESP_ERR_NOT_FINISHED   panel does not report "ready to arm"
 *         ESP_ERR_NOT_ALLOWED    disarm requested with no code stored
 *         NX8_ERR_STAY_UNAVAILABLE Stay disabled for the selected model
 */
esp_err_t nx8_panel_arm_away(nx8_source_t source);
esp_err_t nx8_panel_arm_stay(nx8_source_t source);
esp_err_t nx8_panel_disarm(nx8_source_t source);

/**
 * @brief Refuse arming for this long after boot.
 *
 * Bring-up is when a spurious request is most likely: the touch controller has
 * just initialised under the panel screen's buttons, and Home Assistant is
 * discovering the entity. Disarming is never blocked -- refusing a disarm is
 * the dangerous direction.
 */
#define NX8_ARM_GRACE_MS 30000

/** Human-readable reason for a failed arm/disarm call, for the UI to show. */
const char *nx8_panel_error_text(esp_err_t err);

/**
 * @brief Log every message seen on the bus, in the reference firmware's format.
 *
 *     <gap_ms> <uptime_ms>: <addr> <type> <payload...>  <note>
 *      49      7637: 1c0 10 d0 91
 *      12      7649: 108 44 00 4c a0  ack
 *
 * The first symbol prints as three digits because its ninth bit marks the
 * start of a message; its low byte is the destination address. That is what
 * the enrolment procedure needs: it shows which keypad addresses the panel
 * already polls, so NX8_KEYPAD_ADDR can be set to a free one. A collision
 * produces no error of any kind, so there is no other way to check.
 *
 * Messages addressed to other keypads are included -- the whole point.
 *
 * Off by default. When on, output goes out at INFO so it needs no log-level
 * changes, and it is verbose: a busy bus is tens of lines per second.
 */
typedef enum {
    NX8_TRACE_OFF = 0,
    /**
     * Only traffic to or from a keypad, minus the supervision trio (poll 0x10,
     * ack 0x44, and the 0x96 a real keypad emits every cycle). The panel
     * broadcasts status twenty-odd times a second, which buries anything
     * interesting and fills the log ring in seconds; this leaves keypresses
     * and little else.
     */
    NX8_TRACE_KEYPADS,
    NX8_TRACE_ALL,
} nx8_trace_mode_t;

void nx8_panel_set_trace(nx8_trace_mode_t mode);

nx8_trace_mode_t nx8_panel_trace_mode(void);

const char *nx8_trace_mode_name(nx8_trace_mode_t mode);

static inline bool nx8_panel_trace_enabled(void) {
    return nx8_panel_trace_mode() != NX8_TRACE_OFF;
}

/**
 * @brief Include user code bytes in the trace instead of redacting them.
 *
 * The pin-return message (type 0x70) carries code material, for codes entered
 * on the physical keypads as well as this one, and traced lines reach the RAM
 * log ring and anything that can read it remotely. Redacted by default; turn
 * this on only for protocol work on a bus you are watching directly.
 */
void nx8_panel_set_trace_secrets(bool show);

bool nx8_panel_trace_secrets(void);

/**
 * Copy the per-destination-address message census.
 *
 * A count of every message start seen, indexed by destination address. Answers
 * two questions nothing else does: which keypad addresses are actually live on
 * this bus (useful before enrolling), and whether traffic seen at an address
 * that is not a legal keypad slot is a real device or a framing artefact. A
 * real device accumulates steadily; mis-framing arrives in bursts next to a
 * resync.
 *
 * @param out  Array of 256 counters, filled in by the call.
 */
void nx8_panel_addr_census(uint32_t out[256]);

/** Counters for the diagnostics screen. */
typedef struct {
    uint32_t r128_stay_sent;    /*!< experimental frames transmitted */
    uint32_t messages;          /*!< complete messages parsed */
    uint32_t crc_failures;
    /* Messages whose type had bit 7 set, i.e. carried a source address. */
    uint32_t long_form;
    /* Transmit slots we declined to use because the preceding broadcast was
     * not cleanly decoded, so the bus could not be assumed idle. */
    uint32_t send_windows_skipped;      /*!< decoded but the checksum did not match */
    uint32_t resyncs;           /*!< a message start arrived mid-message */
    uint32_t timeouts;          /*!< a message stopped part-way through */
    uint32_t panel_event_replies;
    uint32_t poll_acks;         /*!< supervision polls answered */
    uint32_t poll_ack_failures; /*!< ...and ones we failed to answer */
    uint32_t commands_sent;
    uint32_t commands_abandoned;
} nx8_panel_diag_t;

void nx8_panel_get_diag(nx8_panel_diag_t *out_diag);

/** Most recent R128 record index advertised since the bus became active. */
esp_err_t nx8_panel_latest_event(uint8_t *index);

/** Read one R128 record by index from the enrolled keypad address. */
esp_err_t nx8_panel_read_event(uint8_t index, nx8_panel_event_t *event);

/* ------------------------------------------------- installer programming */

/*
 * There is deliberately no "enter programming mode" here.
 *
 * Reads and writes do not need it: a panel that has just refused a
 * go-to-program code still serves and accepts them. And the key that leaves
 * programming mode is the Away key, so sending it on a mistaken belief about
 * the panel's state arms the house -- which it did, twice, before this was
 * understood.
 */

/**
 * Read one programming location.
 *
 * The panel replies with eight bytes starting at the location's own data, so
 * @p out carries the neighbouring locations in its tail as well; see
 * nx8_prog_build_write() for why that matters on the way back.
 *
 * Requires the panel to be in programming mode, and requires the panel to be
 * answering this device -- unlike arming, which is fire-and-forget, a read is
 * worthless without the reply.
 */
esp_err_t nx8_prog_read(uint8_t module, uint8_t location, nx8_prog_location_t *out);

/**
 * Change one segment of a location.
 *
 * Re-reads the location first and edits the window in place, because a write
 * stores all eight bytes and the tail belongs to the locations that follow.
 * Then reads it back and fails unless the value took, since a panel that
 * ignores a write is otherwise indistinguishable from one that accepted it.
 */
esp_err_t nx8_prog_set(uint8_t module, uint8_t location, int segment, uint8_t value);

/* --------------------------------------------------------------- user codes */

/** Empty digit in a packed user code; a slot with no code reads as all of them. */
#define NX8_USER_EMPTY 0xff


typedef struct {
    uint8_t user;          /*!< 1-based, as the keypad numbers them */
    bool present;          /*!< false when the slot holds no code */
    char code[7];          /*!< NUL-terminated digits, empty when absent */
    uint8_t authority;     /*!< authority byte, meaning not yet decoded */
    uint8_t partitions;    /*!< as reported; not yet decoded either */
} nx8_user_t;

/**
 * Read one user's code back from the panel.
 *
 * User codes are not in the programming location space -- they have their own
 * message, 0xd5, answered with the code in clear.
 */
esp_err_t nx8_user_read(uint8_t user, nx8_user_t *out);

/**
 * Set or clear one user's code.
 *
 * @param code  four or six digits, or NULL/empty to delete the user.
 */
esp_err_t nx8_user_write(uint8_t user, const char *code);

/* ------------------------------------------------------------ zone bypass */

/**
 * Bypass or unbypass one zone.
 *
 * The panel has no separate unbypass: `0xd2 <zone-1>` toggles, the way the
 * Bypass key does at a keypad. So this reads the bypass bitmap first and sends
 * nothing when the zone is already where it was asked to be -- otherwise
 * "bypass this" applied twice would quietly unbypass it.
 *
 * @param zone 1-based, as the keypad and the panel's own LEDs number them.
 */
esp_err_t nx8_zone_bypass(uint8_t zone, bool bypassed);
