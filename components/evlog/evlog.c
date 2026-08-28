#include "evlog/evlog.h"

#include <stdarg.h>
#include <time.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <inttypes.h>

#include "spi_flash_mmap.h"

static const char *TAG = "evlog";

/* Bumped when unix_time was added: the field sits where text used to start, so
 * records from the previous layout would decode as nonsense. A changed magic
 * makes them simply invalid, which empties the log once. */
#define EVLOG_MAGIC 0x4c38584fUL
#define RECORDS_PER_SECTOR (SPI_FLASH_SEC_SIZE / sizeof(evlog_record_t))

/*
 * Records read per flash access. A whole sector is 64 records -- 4 KB -- which
 * is more stack than the main task has (CONFIG_ESP_MAIN_TASK_STACK_SIZE is
 * 3584 by default), and evlog_init() runs there. Read in small bites so this
 * is callable from any task.
 */
#define READ_CHUNK 8

/* Deep enough to absorb a burst (a boot writes several), shallow enough that a
 * stuck writer cannot eat much RAM. */
#define QUEUE_DEPTH 16

static const esp_partition_t *s_part;
static uint32_t s_slots;     /*!< records the partition holds */
static uint32_t s_next_slot; /*!< where the next record goes, modulo s_slots */
static uint32_t s_next_seq;
static uint32_t s_stored;
static uint32_t s_dropped;

static QueueHandle_t s_queue;

static bool record_valid(const evlog_record_t *rec) {
    return rec->magic == EVLOG_MAGIC && rec->len <= EVLOG_TEXT_MAX;
}

/**
 * Find where writing left off.
 *
 * Sequence numbers only ever increase, so the highest one marks the newest
 * record and the next slot after it is where to continue. Reading the whole
 * partition costs a few tens of milliseconds once, at start-up.
 */
static void scan(void) {
    evlog_record_t block[READ_CHUNK];
    uint32_t best_seq = 0;
    bool found = false;

    for (uint32_t base = 0; base < s_slots; base += READ_CHUNK) {
        uint32_t n = s_slots - base < READ_CHUNK ? s_slots - base : READ_CHUNK;

        if (esp_partition_read(s_part, base * sizeof(evlog_record_t), block,
                               n * sizeof(evlog_record_t)) != ESP_OK) {
            continue;
        }
        for (uint32_t i = 0; i < n; i++) {
            if (!record_valid(&block[i])) continue;
            s_stored++;
            if (!found || block[i].seq > best_seq) {
                best_seq = block[i].seq;
                s_next_slot = (base + i + 1) % s_slots;
                found = true;
            }
        }
    }

    s_next_seq = found ? best_seq + 1 : 1;
    ESP_LOGI(TAG, "%" PRIu32 " records, resuming at slot %" PRIu32 " seq %" PRIu32,
             s_stored, s_next_slot, s_next_seq);
}

static void write_record(evlog_record_t *rec) {
    size_t offset = s_next_slot * sizeof(evlog_record_t);

    /* Flash only clears bits, so the sector must be blank before its first
     * record. Erasing it drops the 64 oldest entries, which is the round-robin
     * behaviour we want. */
    if (s_next_slot % RECORDS_PER_SECTOR == 0) {
        if (esp_partition_erase_range(s_part, offset, SPI_FLASH_SEC_SIZE) != ESP_OK) {
            ESP_LOGE(TAG, "sector erase failed at 0x%x", (unsigned)offset);
            return;
        }
        if (s_stored > s_slots - RECORDS_PER_SECTOR) s_stored = s_slots - RECORDS_PER_SECTOR;
    }

    rec->seq = s_next_seq++;
    if (esp_partition_write(s_part, offset, rec, sizeof(*rec)) != ESP_OK) {
        ESP_LOGE(TAG, "write failed at 0x%x", (unsigned)offset);
        return;
    }

    s_next_slot = (s_next_slot + 1) % s_slots;
    if (s_stored < s_slots) s_stored++;
}

static void writer_task(void *arg) {
    evlog_record_t rec;

    for (;;) {
        if (xQueueReceive(s_queue, &rec, portMAX_DELAY) == pdTRUE) write_record(&rec);
    }
}

esp_err_t evlog_init(void) {
    if (s_part) return ESP_ERR_INVALID_STATE;

    s_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "evlog");
    if (!s_part) {
        ESP_LOGE(TAG, "no 'evlog' partition; events will not be kept");
        return ESP_ERR_NOT_FOUND;
    }

    s_slots = s_part->size / sizeof(evlog_record_t);
    scan();

    s_queue = xQueueCreate(QUEUE_DEPTH, sizeof(evlog_record_t));
    if (!s_queue) {
        s_part = NULL;
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(writer_task, "evlog", 3072, NULL, 3, NULL) != pdPASS) {
        vQueueDelete(s_queue);
        s_queue = NULL;
        s_part = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void evlog_add(evlog_type_t type, const char *fmt, ...) {
    time_t now = time(NULL);
    evlog_record_t rec = {
        .magic = EVLOG_MAGIC,
        .uptime_s = (uint32_t)(esp_timer_get_time() / 1000000),
        /* Zero until SNTP lands, and read back as "unknown" rather than 1970. */
        .unix_time = now > 1700000000 ? (uint32_t)now : 0,
        .type = (uint8_t)type,
    };

    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(rec.text, sizeof(rec.text), fmt, ap);
    va_end(ap);
    rec.len = (n > 0 && n < (int)sizeof(rec.text)) ? (uint8_t)n : (uint8_t)(sizeof(rec.text) - 1);

    /* Always mirror to the normal log, so this is visible even without flash. */
    ESP_LOGI(TAG, "[%s] %s", evlog_type_name(type), rec.text);

    if (!s_queue) return;
    if (xQueueSend(s_queue, &rec, 0) != pdTRUE) s_dropped++;
}

int evlog_read(evlog_record_t *out, int max) {
    evlog_record_t block[READ_CHUNK];
    int count = 0;

    if (!s_part || !out || max <= 0) return 0;

    /* Keep the newest `max` by sequence number, inserting each in order so the
     * caller gets them oldest-first without a second pass. */
    for (uint32_t base = 0; base < s_slots; base += READ_CHUNK) {
        uint32_t n = s_slots - base < READ_CHUNK ? s_slots - base : READ_CHUNK;

        if (esp_partition_read(s_part, base * sizeof(evlog_record_t), block,
                               n * sizeof(evlog_record_t)) != ESP_OK) {
            continue;
        }
        for (uint32_t i = 0; i < n; i++) {
            if (!record_valid(&block[i])) continue;

            if (count == max && block[i].seq <= out[0].seq) continue;

            int pos = count < max ? count : max - 1;
            if (count == max) {
                memmove(&out[0], &out[1], sizeof(out[0]) * (max - 1));
            } else {
                count++;
            }
            while (pos > 0 && out[pos - 1].seq > block[i].seq) {
                out[pos] = out[pos - 1];
                pos--;
            }
            out[pos] = block[i];
        }
    }
    return count;
}

const char *evlog_type_name(evlog_type_t type) {
    switch (type) {
        case EVLOG_BOOT:   return "boot";
        case EVLOG_CRASH:  return "crash";
        case EVLOG_ARM:    return "arm";
        case EVLOG_DISARM: return "disarm";
        case EVLOG_ALARM:  return "ALARM";
        case EVLOG_ZONE:   return "zone";
        case EVLOG_BUS:    return "bus";
        case EVLOG_NET:    return "net";
        case EVLOG_OTA:    return "ota";
        case EVLOG_ERROR:  return "error";
        default:           return "?";
    }
}

esp_err_t evlog_clear(void) {
    if (!s_part) return ESP_ERR_INVALID_STATE;

    esp_err_t err = esp_partition_erase_range(s_part, 0, s_part->size);
    if (err == ESP_OK) {
        s_next_slot = 0;
        s_stored = 0;
        /* Sequence numbers keep climbing so a half-erased partition can never
         * look newer than what follows it. */
    }
    return err;
}

void evlog_get_stats(uint32_t *out_stored, uint32_t *out_dropped) {
    if (out_stored) *out_stored = s_stored;
    if (out_dropped) *out_dropped = s_dropped;
}
