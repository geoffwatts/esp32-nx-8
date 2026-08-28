#pragma once
/**
 * Over-the-air updates.
 *
 * Downloads an image to the inactive OTA slot and reboots into it. The
 * bootloader rolls back automatically if the new image fails to reach
 * app_main and mark itself valid (CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE),
 * which main does once start-up has got far enough to be worth keeping.
 *
 * Plain http:// is permitted, because the realistic source is a file server on
 * the same LAN; https:// works if the server presents a certificate the device
 * can verify.
 */

#include <stdbool.h>

#include "esp_err.h"

typedef enum {
    OTA_IDLE = 0,
    OTA_RUNNING,
    OTA_SUCCESS, /*!< image written; a reboot is imminent */
    OTA_FAILED,
} ota_state_t;

typedef struct {
    ota_state_t state;
    int percent;    /*!< -1 when the server did not give a length */
    char detail[64];
} ota_status_t;

esp_err_t ota_init(void);

/**
 * @brief Start an update from @p url. Returns as soon as it is accepted.
 *
 * The download runs on its own task; poll ota_get_status(). Refuses to start a
 * second update while one is running.
 */
esp_err_t ota_start(const char *url);

void ota_get_status(ota_status_t *out_status);

/** @brief Version string of the running image. */
const char *ota_running_version(void);
