#pragma once
/**
 * Wall clock.
 *
 * Without this the device only knows how long it has been running, so an event
 * log reads "alarm at 431 s" -- impossible to line up against a camera, a
 * doorbell, or anything a person remembers. SNTP fixes that, at the cost of
 * needing a network: events recorded before the first sync keep only their
 * uptime, and are displayed that way rather than being given a fabricated date.
 */

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#include "esp_err.h"

/** @brief Start SNTP. Safe to call before the network is up; it retries. */
esp_err_t timesync_start(void);

/** @brief True once the clock has been set from a time server. */
bool timesync_valid(void);

/** @brief True after an SNTP callback on this boot and with a usable system clock. */
bool timesync_received(void);

/**
 * @brief Apply a POSIX timezone string, e.g. "EST5EDT,M3.2.0,M11.1.0".
 *
 * Stored so it survives a reboot. Note this is the POSIX form, not an
 * "America/New_York" style name -- the device has no zone database.
 */
esp_err_t timesync_set_timezone(const char *posix_tz);

const char *timesync_timezone(void);

/**
 * @brief Format a unix timestamp as local time.
 *
 * @param unix_time seconds since the epoch, or 0 if unknown
 * @param uptime_s  fallback, used when @p unix_time is 0
 * Produces "MM-DD HH:MM:SS" when the time is known, "+1234s" when it is not.
 */
void timesync_format(time_t unix_time, uint32_t uptime_s, char *out, size_t len);

/** @brief Current time as "YYYY-MM-DD HH:MM:SS TZ", or a note that it is unset. */
void timesync_now_string(char *out, size_t len);
