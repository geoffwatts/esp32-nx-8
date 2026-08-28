#include "ota/ota.h"

#include <string.h>

#include "esp_app_desc.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "evlog/evlog.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "ota";

/* Long enough for a slow LAN server, short enough that a wedged download does
 * not hold the slot forever. */
#define OTA_TIMEOUT_MS 30000

/* Give the reboot a moment so the final status reaches the broker and screen. */
#define REBOOT_DELAY_MS 1500

#define URL_MAX 256

static SemaphoreHandle_t s_lock;
static ota_status_t s_status;
static char s_url[URL_MAX];
static volatile bool s_busy;

static void set_status(ota_state_t state, int percent, const char *detail) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.state = state;
    s_status.percent = percent;
    if (detail) {
        strncpy(s_status.detail, detail, sizeof(s_status.detail) - 1);
        s_status.detail[sizeof(s_status.detail) - 1] = '\0';
    }
    xSemaphoreGive(s_lock);
}

static void ota_task(void *arg) {
    esp_http_client_config_t http_cfg = {
        .url = s_url,
        .timeout_ms = OTA_TIMEOUT_MS,
        .keep_alive_enable = true,
        .crt_bundle_attach = NULL,
    };
    esp_https_ota_config_t ota_cfg = {
        .http_config = &http_cfg,
    };

    ESP_LOGI(TAG, "updating from %s", s_url);
    evlog_add(EVLOG_OTA, "update started");
    set_status(OTA_RUNNING, 0, "connecting");

    esp_https_ota_handle_t handle = NULL;
    esp_err_t err = esp_https_ota_begin(&ota_cfg, &handle);
    if (err != ESP_OK || !handle) {
        ESP_LOGE(TAG, "begin failed: %s", esp_err_to_name(err));
        set_status(OTA_FAILED, -1, esp_err_to_name(err));
        evlog_add(EVLOG_OTA, "begin failed: %s", esp_err_to_name(err));
        goto done;
    }

    int total = esp_https_ota_get_image_size(handle);
    while ((err = esp_https_ota_perform(handle)) == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
        int done_bytes = esp_https_ota_get_image_len_read(handle);
        set_status(OTA_RUNNING, total > 0 ? (done_bytes * 100) / total : -1, "downloading");
    }

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "download failed: %s", esp_err_to_name(err));
        set_status(OTA_FAILED, -1, esp_err_to_name(err));
        evlog_add(EVLOG_OTA, "download failed: %s", esp_err_to_name(err));
        esp_https_ota_abort(handle);
        goto done;
    }

    if (!esp_https_ota_is_complete_data_received(handle)) {
        /* A truncated image would fail its checksum and roll back, but there is
         * no reason to reboot to find that out. */
        ESP_LOGE(TAG, "image truncated");
        set_status(OTA_FAILED, -1, "image truncated");
        evlog_add(EVLOG_OTA, "image truncated");
        esp_https_ota_abort(handle);
        goto done;
    }

    err = esp_https_ota_finish(handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "finish failed: %s", esp_err_to_name(err));
        set_status(OTA_FAILED, -1, esp_err_to_name(err));
        evlog_add(EVLOG_OTA, "finish failed: %s", esp_err_to_name(err));
        goto done;
    }

    ESP_LOGW(TAG, "update written; restarting");
    set_status(OTA_SUCCESS, 100, "restarting");
    evlog_add(EVLOG_OTA, "written, restarting");

    vTaskDelay(pdMS_TO_TICKS(REBOOT_DELAY_MS));
    esp_restart();

done:
    s_busy = false;
    vTaskDelete(NULL);
}

esp_err_t ota_init(void) {
    if (s_lock) return ESP_ERR_INVALID_STATE;
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return ESP_ERR_NO_MEM;
    s_status.percent = -1;
    return ESP_OK;
}

esp_err_t ota_start(const char *url) {
    if (!s_lock) return ESP_ERR_INVALID_STATE;
    if (!url || !url[0] || strlen(url) >= URL_MAX) return ESP_ERR_INVALID_ARG;
    if (s_busy) return ESP_ERR_INVALID_STATE;

    strncpy(s_url, url, sizeof(s_url) - 1);
    s_url[sizeof(s_url) - 1] = '\0';
    s_busy = true;
    set_status(OTA_RUNNING, 0, "starting");

    /* 8 KB: the TLS handshake is the expensive frame here when https is used. */
    if (xTaskCreate(ota_task, "ota", 8192, NULL, 4, NULL) != pdPASS) {
        s_busy = false;
        set_status(OTA_FAILED, -1, "no memory for the update task");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void ota_get_status(ota_status_t *out_status) {
    if (!out_status) return;
    if (!s_lock) {
        memset(out_status, 0, sizeof(*out_status));
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out_status = s_status;
    xSemaphoreGive(s_lock);
}

const char *ota_running_version(void) {
    const esp_app_desc_t *app = esp_app_get_description();
    return app ? app->version : "unknown";
}
