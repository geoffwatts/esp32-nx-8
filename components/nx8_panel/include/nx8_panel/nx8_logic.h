#pragma once
/**
 * Panel protocol logic, free of ESP-IDF so it can be exercised on a host.
 *
 * The message byte layouts and the arming decision live here rather than
 * inside the task that uses them. Both are things a mistake in is expensive:
 * the disarm message is "code + off", and sending it when the panel is already
 * disarmed *arms* it instead.
 */

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

/* Internal target numbering, kept from the reference firmware. */
#define NX8_TGT_AWAY 1
#define NX8_TGT_STAY 2
#define NX8_TGT_OFF 3

/* Sentinels for the acknowledgement tracker. */
#define NX8_ACK_SENT (-2)   /*!< on the wire, not acknowledged yet */
#define NX8_ACK_STABLE (-1) /*!< nothing outstanding */

typedef enum {
    NX8_ARM_UNKNOWN = 0, /*!< no partition status decoded yet */
    NX8_ARM_DISARMED,
    NX8_ARM_ARMING,  /*!< exit delay running */
    NX8_ARM_PENDING, /*!< entry delay running */
    NX8_ARM_ARMED_AWAY,
    NX8_ARM_ARMED_STAY,
    NX8_ARM_TRIGGERED,
} nx8_arm_state_t;

/**
 * Partition condition flags.
 *
 * Only `armed`, `alarm`, `stay`, `ready_to_arm` and `stable` are confirmed
 * against real hardware -- those are what the reference firmware used. The rest
 * are extrapolated from the NX-584 *serial* protocol onto the *keypad bus* and
 * should be treated as unverified until a capture says otherwise.
 */
typedef struct {
    bool armed;
    bool alarm;
    bool stay;
    bool ready_to_arm;
    bool stable; /*!< false while the panel is mid-transition */

    /* Unverified from here down. */
    bool siren;
    bool alarm_memory;
    bool tamper;
    bool fire;
    bool instant;
    bool chime;
    bool entry_delay;
    bool exit_delay;
    bool bypass_active;
    uint8_t last_user;
} nx8_partition_t;

/** Decode a partition status message (type 0x18) starting at its address byte. */
void nx8_parse_partition(const uint8_t *msg, nx8_partition_t *out);

/** Map decoded flags onto the state reported to the UI and Home Assistant. */
nx8_arm_state_t nx8_state_from_partition(const nx8_partition_t *p);

/** Internal target matching a set of flags: NX8_TGT_AWAY / STAY / OFF. */
int nx8_target_from_partition(const nx8_partition_t *p);

/** Local date and time in an R128 system status report. The year is absent. */
#define NX8_R128_CLOCK_STATUS_LEN 10
typedef struct {
    uint8_t month;
    uint8_t day;
    uint8_t hour;
    uint8_t minute;
    uint8_t second;
} nx8_panel_clock_t;

bool nx8_r128_clock_parse(const uint8_t *payload, int len, nx8_panel_clock_t *out);

/** Compare a parsed report with local wall time after allowing for sample age. */
bool nx8_r128_clock_needs_sync(const nx8_panel_clock_t *panel, const struct tm *local,
                               unsigned sample_age_seconds);

/** Native panel date and time write body, without header or CRC. */
#define NX8_CLOCK_BODY_LEN 11
void nx8_clock_build_body(const struct tm *local, uint8_t out[NX8_CLOCK_BODY_LEN]);

/**
 * Zone bitmap from a status message's six payload bytes.
 *
 * Only bits 0-5 of the first payload byte are confirmed; the reference firmware
 * never read further. Anything beyond that is an assumption.
 */
uint64_t nx8_zone_bitmap(const uint8_t *msg, int zone_count);

/* ------------------------------------------------------- send decision */

typedef enum {
    NX8_SEND_NOTHING = 0, /*!< no command is due */
    NX8_SEND_ARM_AWAY,
    NX8_SEND_ARM_STAY,
    NX8_SEND_DISARM,
    NX8_SEND_GIVE_UP,      /*!< retries exhausted; stop asking */
    NX8_SEND_CLEAR_TARGET, /*!< already in the requested state */
} nx8_send_action_t;

typedef struct {
    int current; /*!< what the panel reports now */
    int target;  /*!< last stable state we published */
    int want;    /*!< what was requested */
    int acked;   /*!< NX8_ACK_* or an acknowledged target */
    bool stable; /*!< false while the panel is mid-transition */
    bool ready_to_arm;
    bool code_set;
    int attempts;
    int max_attempts;
    bool require_ready_to_disarm;
} nx8_send_ctx_t;

/**
 * @brief Decide what the send task should do with the current request.
 *
 * Pure: no side effects, so the awkward cases can be enumerated in a test
 * rather than reasoned about in a task that only runs on real hardware.
 */
nx8_send_action_t nx8_decide_send(const nx8_send_ctx_t *ctx);

const char *nx8_arm_state_name(nx8_arm_state_t state);

/** Home Assistant alarm_control_panel state string. */
const char *nx8_arm_state_ha(nx8_arm_state_t state);

/* ---------------------------------------------------------------- framing */

/** Sentinel for "hide the rest of the message". */
#define NX8_TRACE_HIDE_TO_END 0x7fffffff

/**
 * Bytes of header before the payload, given a message type byte.
 *
 * Bit 7 of the type means one extra header byte follows -- confirmed by
 * capture, where a keypad sent the same Cancel press as both `d1 c0 04 01` and
 * `51 04 01`, and both validated against the CRC.
 *
 * @return 2 normally, 3 when the type carries the extra byte.
 */
int nx8_header_len(uint8_t type);

/** The message type with the extra-header-byte flag masked off. */
static inline uint8_t nx8_base_type(uint8_t type) { return (uint8_t)(type & 0x7f); }

/**
 * Which symbol indices of a message must not be printed in a trace.
 *
 * Trace lines reach a RAM ring readable over the network console, so anything
 * a trace prints is effectively public. Two message types carry user code
 * material and neither may appear in clear.
 *
 * Writes a half-open index range [from, to); an empty range means print all.
 */
void nx8_trace_hide_range(uint8_t type, int *from, int *to);

/**
 * Is this programming location too dangerous to write?
 *
 * Locations 42 and 43 hold the go-to-program code and its authorisation. They
 * are not secret -- anything on the bus can read location 42 without a
 * credential -- but they are the only way into keypad programming, and there is
 * no keypad-side recovery from losing them: the factory-default procedure
 * requires already being in programming mode, and neither manual documents a
 * jumper or a power-up reset.
 *
 * Enforced here rather than in whichever console command happens to be in
 * front of the user, because it was enforced in two of them and forgotten in
 * the third -- the named one, which is the one anybody would actually reach for.
 */
/**
 * Is this user slot too dangerous to write?
 *
 * User 1 is normally the master code -- the one that opens user programming at
 * the keypad. Losing it is not the same class of mistake as losing any other
 * code, so it is changed at the keypad where a mistake is visible immediately.
 *
 * Here rather than in whichever interface happens to be in front of you: the
 * equivalent rule for the go-to-program code was written into two console
 * commands and forgotten in the third, and there is a screen now as well.
 */
static inline bool nx8_user_locked(uint8_t user) { return user == 1; }

static inline bool nx8_prog_location_locked(uint8_t location) {
    return location == 42 || location == 43;
}

/* ------------------------------------------------- installer programming */

/** Data bytes a location reply carries. The panel always sends eight. */
#define NX8_PROG_WINDOW 8

/* Locations longer than one window are fetched in two: the panel answers a
 * second request with the continuation flag set. Fourteen segments is the
 * longest the NX-6V2 documents (location 40). */
#define NX8_PROG_MAX_SEGMENTS 16

/** Message flags, in the byte after the type and source. */
#define NX8_PROG_READ  0x00 /*!< a read request, and the reply to one */
#define NX8_PROG_WRITE 0x20 /*!< store this window */
#define NX8_PROG_CONT  0x40 /*!< segments 9 and up of a longer location */

/** How a location's segments are interpreted. */
typedef enum {
    NX8_PROG_FEATURE = 0, /*!< eight on/off bits per segment */
    NX8_PROG_NUMERIC = 2, /*!< one number per segment */
} nx8_prog_type_t;

typedef struct {
    uint8_t module;
    uint8_t location;
    uint8_t flags;
    nx8_prog_type_t type;
    int segments; /*!< how many of the window bytes belong to this location */
    uint8_t data[NX8_PROG_MAX_SEGMENTS];
    int have; /*!< bytes of data actually fetched */
} nx8_prog_location_t;

/**
 * Decode a location reply, starting at its flags byte.
 *
 * @param payload  message body after address, type and source
 * @param len      bytes available
 * @return true if the payload was long enough to decode.
 */
bool nx8_prog_parse(const uint8_t *payload, int len, nx8_prog_location_t *out);

/**
 * Build the body of a read request: flags, then the location.
 *
 * @return bytes written to @p out, which must have room for two.
 */
int nx8_prog_build_read(uint8_t module, uint8_t location, uint8_t *out);

/**
 * Build the body of a write, from a location that was just read.
 *
 * The panel returns eight bytes starting at the location's own data, so the
 * tail belongs to whatever follows it in memory -- and a write stores the whole
 * window. The window handed back here therefore has to be one that was read
 * moments ago, modified in place: writing a stale one silently overwrites the
 * neighbouring locations, and location 42 is the go-to-program code.
 *
 * @return bytes written, or -1 if the location is not one that was read.
 */
int nx8_prog_build_write(const nx8_prog_location_t *loc, uint8_t *out);

/**
 * Set one segment in a window read from the panel.
 *
 * @param segment  zero-based, and must be within the location's own segments
 *                 rather than the spill-over tail.
 * @return false if the segment is outside this location.
 */
bool nx8_prog_set_segment(nx8_prog_location_t *loc, int segment, uint8_t value);
