#pragma once
/**
 * In-RAM log ring.
 *
 * Tees everything written through ESP_LOG* into a circular buffer in internal
 * RAM, while still letting it out of the UART. That makes the recent log
 * readable on a device that is screwed to a wall with no serial cable on it.
 *
 * RAM, not flash, deliberately: the keypad bus produces a few kilobytes per
 * second when tracing is on, which would wear a flash ring out in about a year.
 * Flash is for low-rate *events*, which is a separate concern.
 */

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

/**
 * @brief Start capturing log output into a ring of @p capacity bytes.
 *
 * Call once, as early in start-up as possible. Oldest output is overwritten.
 */
esp_err_t diag_init(size_t capacity);

/**
 * @brief Copy the buffered log out, oldest first.
 *
 * @param out    destination; always NUL-terminated when @p max > 0
 * @param max    size of @p out including the terminator
 * @return number of bytes written, excluding the terminator. If the buffer
 *         holds more than @p max, the oldest content is dropped so the newest
 *         always survives.
 */
size_t diag_log_read(char *out, size_t max);

/** @brief Bytes currently buffered. */
size_t diag_log_size(void);

/** @brief Bytes lost to overwriting since start-up. */
size_t diag_log_dropped(void);

void diag_log_clear(void);

/**
 * @brief Human-readable name for a reset reason.
 *
 * Shared because it is wanted in three places -- the boot log, the event log,
 * and the health telemetry -- and a device nobody looks at is exactly the one
 * where "why did it restart" has to be answerable after the fact.
 */
const char *diag_reset_reason_name(int reason);
