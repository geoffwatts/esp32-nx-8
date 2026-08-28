#pragma once
/**
 * NetworX keypad-bus protocol layer.
 *
 * Presents the panel as one partition's arming state plus a set of zones, and
 * accepts arm/disarm requests.  The wire behaviour is a port of
 * HomeAccessoryKid's NX-8-alarm firmware: we enrol on the bus as a keypad at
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

/** Zones carried in a status-04 message: six payload bytes, eight zones each. */
#define NX8_MAX_ZONES 48

/** Default keypad address. Must be a slot the panel is not already using; see
 *  the enrolment notes in NX-8-alarm/NX6v2_Compatibility_and_Lessons_Learned.md */
#define NX8_DEFAULT_KEYPAD_ADDR 0xd8

typedef enum {
    NX8_ARM_UNKNOWN = 0, /*!< No partition status decoded yet */
    NX8_ARM_DISARMED,
    NX8_ARM_ARMING,      /*!< Exit delay running */
    NX8_ARM_PENDING,     /*!< Entry delay running */
    NX8_ARM_ARMED_AWAY,
    NX8_ARM_ARMED_STAY,
    NX8_ARM_TRIGGERED,
} nx8_arm_state_t;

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

/**
 * @brief Store the user code used for disarming.
 *
 * NetworX codes are four or six digits. Passing NULL or an empty string
 * forgets the code, after which nx8_panel_disarm() will fail.
 */
esp_err_t nx8_panel_set_code(const char *code);

bool nx8_panel_has_code(void);

/**
 * @brief Queue an arm or disarm request; the send task issues it on the next
 *        free bus slot and retries until the panel acknowledges.
 *
 * @return ESP_OK                 request accepted
 *         ESP_ERR_INVALID_STATE  panel is already in that mode, or is armed and
 *                                would have to be disarmed first
 *         ESP_ERR_NOT_FINISHED   panel does not report "ready to arm"
 *         ESP_ERR_NOT_ALLOWED    disarm requested with no code stored
 */
esp_err_t nx8_panel_arm_away(void);
esp_err_t nx8_panel_arm_stay(void);
esp_err_t nx8_panel_disarm(void);

/** Human-readable reason for a failed arm/disarm call, for the UI to show. */
const char *nx8_panel_error_text(esp_err_t err);

const char *nx8_arm_state_name(nx8_arm_state_t state);

/** Home Assistant alarm_control_panel state string for the current mode. */
const char *nx8_arm_state_ha(nx8_arm_state_t state);
