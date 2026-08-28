#pragma once
/**
 * Persistent event log.
 *
 * Low-rate records in the `evlog` flash partition, surviving reboots and power
 * cuts: what the alarm did while nobody was watching. Deliberately *not* where
 * bus traffic goes -- that is a few KB per second and would wear the flash out
 * in about a year, so it lives in the RAM ring in `diag` instead. At a few
 * events a day this partition will outlive the hardware.
 *
 * Each record carries both a wall-clock time and an uptime. Events written
 * before SNTP has succeeded have no wall clock, and are shown as an offset
 * rather than being given a fabricated date.
 *
 * Records are fixed size and written round-robin, oldest overwritten. Writes
 * happen on a dedicated task: erasing a flash sector takes tens of
 * milliseconds, which is long enough to make the keypad bus miss a
 * supervision poll, so callers never touch flash themselves.
 */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#define EVLOG_TEXT_MAX 46

typedef enum {
    EVLOG_BOOT = 0, /*!< start-up, with the reset reason */
    EVLOG_CRASH,    /*!< a core dump was found from the previous run */
    EVLOG_ARM,
    EVLOG_DISARM,
    EVLOG_ALARM,
    EVLOG_ZONE,
    EVLOG_BUS,      /*!< keypad bus went quiet or came back */
    EVLOG_NET,      /*!< Wi-Fi or broker transition */
    EVLOG_OTA,
    EVLOG_ERROR,
    EVLOG_TYPE_COUNT,
} evlog_type_t;

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint32_t seq;      /*!< increases forever; identifies write order */
    uint32_t uptime_s; /*!< seconds since the boot that wrote this */
    uint32_t unix_time;/*!< wall clock, or 0 if the clock was not yet set */
    uint8_t type;      /*!< evlog_type_t */
    uint8_t len;
    char text[EVLOG_TEXT_MAX];
} evlog_record_t;

_Static_assert(sizeof(evlog_record_t) == 64, "record must divide the flash sector evenly");

/** @brief Find the partition and work out where the next record goes. */
esp_err_t evlog_init(void);

/**
 * @brief Queue an event. Safe from any task, never touches flash inline.
 *
 * Drops the event rather than blocking if the writer is behind, which is the
 * right trade for a device whose first duty is answering the panel.
 */
void evlog_add(evlog_type_t type, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

/**
 * @brief Read back the most recent events, oldest first.
 * @return number of records written to @p out
 */
int evlog_read(evlog_record_t *out, int max);

/** @brief Short name for a record type, for display. */
const char *evlog_type_name(evlog_type_t type);

/** @brief Erase every record. */
esp_err_t evlog_clear(void);

/** @brief Records currently stored, and how many were dropped unwritten. */
void evlog_get_stats(uint32_t *out_stored, uint32_t *out_dropped);
