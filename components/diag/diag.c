#include "diag/diag.h"

#include "esp_system.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"

static const char *TAG = "diag";

/* One formatted log line. Anything longer is truncated into the ring rather
 * than being dropped, so the timestamp and tag always survive. */
#define DIAG_LINE_MAX 256

static char *s_ring;
static size_t s_cap;
static size_t s_head;    /*!< next write position */
static size_t s_len;     /*!< bytes currently held, <= s_cap */
static size_t s_dropped;

static vprintf_like_t s_next;

/* The hook runs on whatever task logged, so the ring needs guarding. A
 * spinlock rather than a mutex: this must not block a caller that is holding
 * the log lock, and the critical section is a bounded memcpy. */
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;

static void ring_write(const char *data, size_t len) {
    if (!s_ring || !len) return;

    /* A line longer than the whole ring can only keep its tail. */
    if (len > s_cap) {
        data += len - s_cap;
        len = s_cap;
    }

    portENTER_CRITICAL(&s_lock);
    size_t first = s_cap - s_head;
    if (first > len) first = len;
    memcpy(s_ring + s_head, data, first);
    if (len > first) memcpy(s_ring, data + first, len - first);

    s_head = (s_head + len) % s_cap;
    if (s_len + len > s_cap) {
        s_dropped += s_len + len - s_cap;
        s_len = s_cap;
    } else {
        s_len += len;
    }
    portEXIT_CRITICAL(&s_lock);
}

static int diag_vprintf(const char *fmt, va_list args) {
    char line[DIAG_LINE_MAX];
    va_list copy;

    /* Format once for the ring, then hand the original list to the real
     * printf -- a va_list cannot be walked twice. */
    va_copy(copy, args);
    int n = vsnprintf(line, sizeof(line), fmt, copy);
    va_end(copy);

    if (n > 0) ring_write(line, (size_t)n < sizeof(line) - 1 ? (size_t)n : sizeof(line) - 1);

    return s_next ? s_next(fmt, args) : vprintf(fmt, args);
}

esp_err_t diag_init(size_t capacity) {
    if (s_ring) return ESP_ERR_INVALID_STATE;
    if (capacity < DIAG_LINE_MAX) capacity = DIAG_LINE_MAX;

    /* Internal RAM: this has to work when the log is about to explain why
     * something else could not allocate. */
    s_ring = heap_caps_malloc(capacity, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s_ring) return ESP_ERR_NO_MEM;

    s_cap = capacity;
    s_head = 0;
    s_len = 0;
    s_dropped = 0;

    s_next = esp_log_set_vprintf(diag_vprintf);
    ESP_LOGI(TAG, "capturing log into %u bytes of RAM", (unsigned)capacity);
    return ESP_OK;
}

size_t diag_log_read(char *out, size_t max) {
    if (!out || !max) return 0;
    out[0] = '\0';
    if (!s_ring) return 0;

    /* Bounded critical section: at most `max` bytes of memcpy with interrupts
     * off. A few microseconds, well inside the bus's 250 us bit period. */
    portENTER_CRITICAL(&s_lock);
    size_t len = s_len;
    size_t start = (s_head + s_cap - len) % s_cap;

    /* Keep the newest when the caller's buffer is the smaller of the two. */
    if (len > max - 1) {
        size_t skip = len - (max - 1);
        start = (start + skip) % s_cap;
        len -= skip;
    }

    size_t first = s_cap - start;
    if (first > len) first = len;
    memcpy(out, s_ring + start, first);
    if (len > first) memcpy(out + first, s_ring, len - first);
    portEXIT_CRITICAL(&s_lock);

    out[len] = '\0';
    return len;
}

size_t diag_log_size(void) { return s_len; }

size_t diag_log_dropped(void) { return s_dropped; }

void diag_log_clear(void) {
    portENTER_CRITICAL(&s_lock);
    s_head = 0;
    s_len = 0;
    s_dropped = 0;
    portEXIT_CRITICAL(&s_lock);
}

const char *diag_reset_reason_name(int reason) {
    switch (reason) {
        case ESP_RST_POWERON:   return "power-on";
        case ESP_RST_EXT:       return "external reset";
        case ESP_RST_SW:        return "software restart";
        case ESP_RST_PANIC:     return "PANIC";
        case ESP_RST_INT_WDT:   return "interrupt watchdog";
        case ESP_RST_TASK_WDT:  return "task watchdog";
        case ESP_RST_WDT:       return "watchdog";
        case ESP_RST_BROWNOUT:  return "BROWNOUT";
        case ESP_RST_DEEPSLEEP: return "deep sleep";
        case ESP_RST_SDIO:      return "sdio";
        default:                return "unknown";
    }
}
