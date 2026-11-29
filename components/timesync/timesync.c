#include "timesync/timesync.h"

#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "storage/settings.h"

static const char *TAG = "timesync";

/* Anything before this cannot be a real clock reading, so it means "never
 * synced" no matter what the RTC contains after a brownout. */
#define PLAUSIBLE_EPOCH 1700000000 /* Nov 2023 */

static bool s_started;
static atomic_bool s_sntp_received;
static char s_tz[SETTINGS_TZ_LEN];

static void apply_tz(void) {
    setenv("TZ", s_tz, 1);
    tzset();
}

static void on_sync(struct timeval *tv) {
    char now[48];

    timesync_now_string(now, sizeof(now));
    ESP_LOGI(TAG, "clock set: %s", now);
    atomic_store(&s_sntp_received, true);
}

esp_err_t timesync_start(void) {
    if (s_started) return ESP_ERR_INVALID_STATE;

    if (!settings_load_tz(s_tz) || !s_tz[0]) {
        snprintf(s_tz, sizeof(s_tz), "%s", CONFIG_NX8_DEFAULT_TIMEZONE);
    }
    apply_tz();

    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG(CONFIG_NX8_SNTP_SERVER);
    cfg.start = true;
    cfg.server_from_dhcp = true; /* prefer whatever the LAN offers */
    cfg.renew_servers_after_new_IP = true;
    cfg.sync_cb = on_sync;

    esp_err_t err = esp_netif_sntp_init(&cfg);
    if (err != ESP_OK) {
        /* Asking for the DHCP-provided server needs CONFIG_LWIP_DHCP_GET_NTP_SRV,
         * and without it init fails outright rather than degrading -- which is
         * how this shipped once with no clock at all. Fall back to the
         * configured server so a missing option costs accuracy, not the
         * feature. */
        ESP_LOGW(TAG, "sntp init with DHCP servers failed (%s); using %s only",
                 esp_err_to_name(err), CONFIG_NX8_SNTP_SERVER);
        cfg.server_from_dhcp = false;
        cfg.renew_servers_after_new_IP = false;
        err = esp_netif_sntp_init(&cfg);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sntp init failed: %s", esp_err_to_name(err));
        return err;
    }

    s_started = true;
    ESP_LOGI(TAG, "sntp started (%s), timezone %s", CONFIG_NX8_SNTP_SERVER, s_tz);
    return ESP_OK;
}

bool timesync_valid(void) {
    time_t now = time(NULL);
    return now > PLAUSIBLE_EPOCH;
}

bool timesync_received(void) { return atomic_load(&s_sntp_received) && timesync_valid(); }

esp_err_t timesync_set_timezone(const char *posix_tz) {
    if (!posix_tz || !posix_tz[0] || strlen(posix_tz) >= SETTINGS_TZ_LEN) {
        return ESP_ERR_INVALID_ARG;
    }
    snprintf(s_tz, sizeof(s_tz), "%s", posix_tz);
    apply_tz();

    if (!settings_save_tz(s_tz)) return ESP_FAIL;
    ESP_LOGI(TAG, "timezone set to %s", s_tz);
    return ESP_OK;
}

const char *timesync_timezone(void) { return s_tz[0] ? s_tz : CONFIG_NX8_DEFAULT_TIMEZONE; }

void timesync_format(time_t unix_time, uint32_t uptime_s, char *out, size_t len) {
    if (!out || !len) return;

    if (unix_time > PLAUSIBLE_EPOCH) {
        struct tm tm;
        localtime_r(&unix_time, &tm);
        strftime(out, len, "%m-%d %H:%M:%S", &tm);
        return;
    }

    /* Recorded before the clock was known. Show it as an offset rather than
     * inventing a date that would look authoritative and be wrong. */
    snprintf(out, len, "+%" PRIu32 "s", uptime_s);
}

void timesync_now_string(char *out, size_t len) {
    if (!out || !len) return;

    if (!timesync_valid()) {
        snprintf(out, len, "not set (uptime only)");
        return;
    }
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(out, len, "%Y-%m-%d %H:%M:%S %Z", &tm);
}
