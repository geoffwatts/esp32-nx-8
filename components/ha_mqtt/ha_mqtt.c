/*
 * Compile the per-publish trace into this translation unit even though the
 * project builds at CONFIG_LOG_MAXIMUM_LEVEL=INFO -- raising that globally
 * would pull debug strings from all of ESP-IDF into a flash budget that is
 * already tight. The lines stay silent at runtime until someone calls
 * esp_log_level_set("ha_mqtt", ESP_LOG_DEBUG).
 */
#define LOG_LOCAL_LEVEL ESP_LOG_DEBUG

#include "ha_mqtt/ha_mqtt.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_check.h"
#include "esp_log.h"
#include "diag/diag.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "wifi/wifi.h"
#include "nx8_panel/nx8_prog_table.h"
#include "storage/settings.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mqtt_client.h"
#include "nx8_panel/nx8_panel.h"
#include "ota/ota.h"
#include "sdkconfig.h"

static const char *TAG = "ha_mqtt";

#define TOPIC_MAX 160

/* The part after <prefix>/<node_id>/, e.g. "alarm/state" or "zone/12". Bounded
 * so the assembled topic provably fits in TOPIC_MAX. */
#define TOPIC_TAIL_MAX 48

/* Longest object_id we build, e.g. "last_user" or "zone_128". */
#define OBJECT_ID_MAX 24

static ha_mqtt_config_t s_cfg;
static esp_mqtt_client_handle_t s_client;
static TaskHandle_t s_pub_task;
static SemaphoreHandle_t s_lock;

static volatile bool s_connected;
static bool s_initialised; /*!< lock, publisher task and observer are one-time */
static volatile ha_mqtt_state_t s_state = HA_MQTT_IDLE;

/* Set by ha_mqtt_apply_config(), acted on by the publisher task. */
static ha_mqtt_config_t s_pending_cfg;
static volatile bool s_reconfigure;
static ha_mqtt_stats_t s_stats;
static ota_status_t s_last_ota;

/* Set by the panel observer, drained by the publisher task. */
static nx8_panel_status_t s_pending;
static nx8_panel_status_t s_published;
static bool s_have_published;

/* Scratch buffers, only ever touched by the publisher task. */
static char s_topic[TOPIC_MAX];
static char s_topic2[TOPIC_MAX];

/* Our command topics, kept so inbound messages can be matched against them. */
static char s_cmd_topic[TOPIC_MAX];
static char s_ota_topic[TOPIC_MAX];

/* ------------------------------------------------------------------ utils */

static void topic(char *out, size_t len, const char *fmt, ...) {
    char tail[TOPIC_TAIL_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tail, sizeof(tail), fmt, ap);
    va_end(ap);
    snprintf(out, len, "%s/%s/%s", s_cfg.prefix, s_cfg.node_id, tail);
}

static bool pub(const char *t, const char *payload, bool retain) {
    if (!s_client) return false;

    /*
     * Publish synchronously rather than enqueueing.
     *
     * esp_mqtt_client_enqueue() looks attractive from a task-timing point of
     * view, but the client drains its outbox at roughly ONE MESSAGE PER SECOND:
     * the client loop dequeues a single QUEUED item per iteration
     * (mqtt_client.c, MQTT_STATE_CONNECTED) and then blocks for up to
     * MQTT_POLL_READ_TIMEOUT_MS (1000 ms) in esp_transport_poll_read(). A full
     * republish is ~28 topics, so an alarm going off during one could be held
     * back nearly half a minute -- and outbox entries older than
     * OUTBOX_EXPIRED_TIMEOUT_MS (30 s) are deleted outright, silently.
     *
     * This runs on the ha_pub task, which exists precisely so that blocking
     * here costs nothing that matters. The bus tasks are never in this path.
     */
    int msg_id = esp_mqtt_client_publish(s_client, t, payload, 0, 0, retain);
    if (msg_id < 0) {
        /* Nothing retries this: publish_state() only sends what changed since
         * the last snapshot, so a dropped message leaves that entity stale in
         * Home Assistant until its value happens to change again. */
        s_stats.dropped++;
        ESP_LOGW(TAG, "dropped %s (%s)", t, msg_id == -2 ? "outbox full" : "publish failed");
        return false;
    }
    s_stats.published++;
    ESP_LOGD(TAG, "-> %s = %s", t, payload);
    return true;
}

static void pub_bool(const char *t, bool value) { pub(t, value ? "ON" : "OFF", true); }

static cJSON *device_json(void) {
    const esp_app_desc_t *app = esp_app_get_description();
    static char s_model[32];

    snprintf(s_model, sizeof(s_model), "NetworX %s",
             nx8_model_name((nx8_model_t)settings_load_model()));
    cJSON *dev = cJSON_CreateObject();
    cJSON *ids = cJSON_CreateArray();

    cJSON_AddItemToArray(ids, cJSON_CreateString(s_cfg.node_id));
    cJSON_AddItemToObject(dev, "ids", ids);
    cJSON_AddStringToObject(dev, "name", s_cfg.device_name);
    cJSON_AddStringToObject(dev, "mf", "Caddx / Interlogix");
    cJSON_AddStringToObject(dev, "mdl", s_model);
    cJSON_AddStringToObject(dev, "sw", app ? app->version : "unknown");
    return dev;
}

/** Fields every entity shares: availability, device, and a stable unique id. */
static cJSON *entity_json(const char *object_id, const char *name, const char *state_topic) {
    char uniq[sizeof(s_cfg.node_id) + OBJECT_ID_MAX + 1];
    char avail[TOPIC_MAX];

    cJSON *root = cJSON_CreateObject();
    snprintf(uniq, sizeof(uniq), "%s_%s", s_cfg.node_id, object_id);
    topic(avail, sizeof(avail), "status");

    if (name) {
        cJSON_AddStringToObject(root, "name", name);
    } else {
        /* A null name makes this the device's primary entity in HA. */
        cJSON_AddNullToObject(root, "name");
    }
    cJSON_AddStringToObject(root, "uniq_id", uniq);
    cJSON_AddStringToObject(root, "stat_t", state_topic);
    cJSON_AddStringToObject(root, "avty_t", avail);
    cJSON_AddItemToObject(root, "dev", device_json());
    return root;
}

static void discovery_topic(char *out, size_t len, const char *component, const char *object_id) {
    snprintf(out, len, "%s/%s/%s/%s/config",
             s_cfg.discovery, component, s_cfg.node_id, object_id);
}

static void publish_discovery_doc(const char *component, const char *object_id, cJSON *doc) {
    char disc[TOPIC_MAX];
    char *payload = cJSON_PrintUnformatted(doc);

    discovery_topic(disc, sizeof(disc), component, object_id);
    if (payload) {
        pub(disc, payload, true);
        cJSON_free(payload);
    }
    cJSON_Delete(doc);
}

static void publish_binary_sensor(const char *object_id, const char *name,
                                  const char *state_topic, const char *device_class) {
    cJSON *doc = entity_json(object_id, name, state_topic);
    if (device_class) cJSON_AddStringToObject(doc, "dev_cla", device_class);
    publish_discovery_doc("binary_sensor", object_id, doc);
}

/* -------------------------------------------------------------- discovery */

static int mqtt_zone_count(void) {
    int panel_zones = nx8_panel_zone_count();
    return panel_zones < CONFIG_NX8_MQTT_MAX_ZONE ? panel_zones : CONFIG_NX8_MQTT_MAX_ZONE;
}

/* Empty retained publishes remove records left by a build with a higher limit. */
static bool clear_excluded_zones(void) {
    if (CONFIG_NX8_MQTT_MAX_ZONE >= NX8_MAX_ZONES) return true;

    int last_zone = mqtt_zone_count();
    char object_id[OBJECT_ID_MAX];
    for (int zone = last_zone + 1; zone <= NX8_MAX_ZONES; zone++) {
        snprintf(object_id, sizeof(object_id), "zone_%d", zone);
        discovery_topic(s_topic, sizeof(s_topic), "binary_sensor", object_id);
        if (!pub(s_topic, "", true)) return false;

        topic(s_topic, sizeof(s_topic), "zone/%d", zone);
        if (!pub(s_topic, "", true)) return false;
    }

    for (int zone = NX8_LEGACY_ZONE_COUNT + 1; zone <= NX8_MAX_ZONES; zone += NX8_ZONES_PER_BANK) {
        if (zone <= last_zone) continue;
        topic(s_topic, sizeof(s_topic), "zone-bank/%d/available", (zone - 1) / NX8_ZONES_PER_BANK);
        if (!pub(s_topic, "", true)) return false;
    }
    return true;
}

static void publish_discovery(void) {
    char state[TOPIC_MAX], cmd[TOPIC_MAX], attr[TOPIC_MAX];
    char object_id[OBJECT_ID_MAX], name[32];

    /* The alarm panel itself. */
    topic(state, sizeof(state), "alarm/state");
    topic(cmd, sizeof(cmd), "alarm/set");
    topic(attr, sizeof(attr), "alarm/attributes");

    cJSON *doc = entity_json("alarm", NULL, state);
    cJSON_AddStringToObject(doc, "cmd_t", cmd);
    cJSON_AddStringToObject(doc, "json_attr_t", attr);
    cJSON_AddBoolToObject(doc, "code_arm_required", false);
    cJSON_AddBoolToObject(doc, "code_disarm_required", false);
    cJSON *features = cJSON_CreateArray();
    cJSON_AddItemToArray(features, cJSON_CreateString("arm_home"));
    cJSON_AddItemToArray(features, cJSON_CreateString("arm_away"));
    cJSON_AddItemToObject(doc, "supported_features", features);
    publish_discovery_doc("alarm_control_panel", "alarm", doc);

    /* Preserve motion sensor discovery for the legacy zones and use
     * bank availability for the upper zones. */
    int zone_count = mqtt_zone_count();
    for (int z = 1; z <= zone_count; z++) {
        snprintf(object_id, sizeof(object_id), "zone_%d", z);
        snprintf(name, sizeof(name), "Zone %d", z);
        topic(state, sizeof(state), "zone/%d", z);
        cJSON *zone = entity_json(object_id, name, state);
        cJSON_AddStringToObject(zone, "dev_cla", "motion");
        if (z > NX8_LEGACY_ZONE_COUNT) {
            cJSON_DeleteItemFromObjectCaseSensitive(zone, "avty_t");
            cJSON *availability = cJSON_AddArrayToObject(zone, "availability");
            cJSON *device_online = cJSON_CreateObject();
            cJSON *bank_seen = cJSON_CreateObject();
            topic(attr, sizeof(attr), "status");
            cJSON_AddStringToObject(device_online, "topic", attr);
            topic(attr, sizeof(attr), "zone-bank/%d/available", (z - 1) / NX8_ZONES_PER_BANK);
            cJSON_AddStringToObject(bank_seen, "topic", attr);
            cJSON_AddItemToArray(availability, device_online);
            cJSON_AddItemToArray(availability, bank_seen);
            cJSON_AddStringToObject(zone, "availability_mode", "all");
        }
        publish_discovery_doc("binary_sensor", object_id, zone);
    }

    topic(state, sizeof(state), "ready");
    publish_binary_sensor("ready", "Ready to Arm", state, NULL);

    topic(state, sizeof(state), "fire");
    publish_binary_sensor("fire", "Fire", state, "smoke");

    topic(state, sizeof(state), "tamper");
    publish_binary_sensor("tamper", "Tamper", state, "tamper");

    topic(state, sizeof(state), "bus");
    publish_binary_sensor("bus", "Keypad Bus", state, "connectivity");

    topic(state, sizeof(state), "last_user");
    doc = entity_json("last_user", "Last User", state);
    cJSON_AddStringToObject(doc, "ic", "mdi:account");
    publish_discovery_doc("sensor", "last_user", doc);

    /*
     * Firmware version as an `update` entity rather than a sensor.
     *
     * A plain string sensor is rendered through Home Assistant's state display,
     * which capitalises the first character -- so a commit hash beginning with
     * a letter came out as "E84d326". The version was never wrong on the wire;
     * it is the presentation of a bare string that mangles it. An update entity
     * is the type meant for this, shows the value verbatim, and says something
     * true about a device that installs its own firmware.
     *
     * Diagnostics: firmware version and the update channel. Marked as
     * diagnostic entities so they sit apart from the alarm controls in HA. */
    topic(state, sizeof(state), "version");
    doc = entity_json("version", "Firmware", state);
    cJSON_AddStringToObject(doc, "ent_cat", "diagnostic");
    cJSON_AddStringToObject(doc, "dev_cla", "firmware");
    publish_discovery_doc("update", "version", doc);

    /*
     * Retract the sensor this used to be. Discovery payloads are retained, so
     * without an empty payload on the old topic the broker keeps handing Home
     * Assistant a sensor nobody publishes to any more, and it sits there
     * unavailable forever.
     */
    {
        char disc[TOPIC_MAX];
        snprintf(disc, sizeof(disc), "%s/sensor/%s/version/config", s_cfg.discovery,
                 s_cfg.node_id);
        pub(disc, "", true);
    }

    /* Health. Diagnostic so they sit apart from the alarm controls. */
    struct {
        const char *id, *name, *tail, *unit, *dev_cla, *icon;
    } health[] = {
        {"uptime", "Uptime", "health/uptime", "s", "duration", NULL},
        {"heap", "Free memory", "health/heap", "B", "data_size", NULL},
        {"rssi", "Signal", "health/rssi", "dBm", "signal_strength", NULL},
        {"restart", "Last restart", "health/restart", NULL, NULL, "mdi:restart"},
    };
    for (unsigned i = 0; i < sizeof(health) / sizeof(health[0]); i++) {
        topic(state, sizeof(state), health[i].tail);
        doc = entity_json(health[i].id, health[i].name, state);
        cJSON_AddStringToObject(doc, "ent_cat", "diagnostic");
        if (health[i].unit) cJSON_AddStringToObject(doc, "unit_of_meas", health[i].unit);
        if (health[i].dev_cla) cJSON_AddStringToObject(doc, "dev_cla", health[i].dev_cla);
        if (health[i].icon) cJSON_AddStringToObject(doc, "ic", health[i].icon);
        /* Measurements, so Home Assistant keeps a graph rather than a
         * long-term-statistics-free string. */
        if (health[i].unit) cJSON_AddStringToObject(doc, "stat_cla", "measurement");
        publish_discovery_doc("sensor", health[i].id, doc);
    }

    topic(state, sizeof(state), "ota/state");
    doc = entity_json("ota", "Update", state);
    cJSON_AddStringToObject(doc, "ic", "mdi:cloud-download");
    cJSON_AddStringToObject(doc, "ent_cat", "diagnostic");
    publish_discovery_doc("sensor", "ota", doc);
}

/* ------------------------------------------------------------ state topics */

/*
 * Health, for a device nobody looks at.
 *
 * This lives in a box on a wall and is expected to run for years. The questions
 * worth answering from Home Assistant are whether it is still alive, whether it
 * restarted, and why -- which is exactly what is impossible to find out once it
 * has already rebooted and cleared its RAM log.
 */
static void publish_health(void) {
    char buf[48];
    int rssi = 0;

    topic(s_topic, sizeof(s_topic), "health/uptime");
    snprintf(buf, sizeof(buf), "%lld", (long long)(esp_timer_get_time() / 1000000));
    pub(s_topic, buf, true);

    topic(s_topic, sizeof(s_topic), "health/heap");
    snprintf(buf, sizeof(buf), "%" PRIu32, esp_get_free_heap_size());
    pub(s_topic, buf, true);

    if (wifi_get_rssi(&rssi)) {
        topic(s_topic, sizeof(s_topic), "health/rssi");
        snprintf(buf, sizeof(buf), "%d", rssi);
        pub(s_topic, buf, true);
    }

    topic(s_topic, sizeof(s_topic), "health/restart");
    pub(s_topic, diag_reset_reason_name(esp_reset_reason()), true);
}

static void publish_attributes(const nx8_panel_status_t *st) {
    cJSON *doc = cJSON_CreateObject();

    cJSON_AddBoolToObject(doc, "armed", st->armed);
    cJSON_AddBoolToObject(doc, "stay", st->stay);
    cJSON_AddBoolToObject(doc, "alarm", st->alarm);
    cJSON_AddBoolToObject(doc, "siren", st->siren);
    cJSON_AddBoolToObject(doc, "alarm_memory", st->alarm_memory);
    cJSON_AddBoolToObject(doc, "tamper", st->tamper);
    cJSON_AddBoolToObject(doc, "fire", st->fire);
    cJSON_AddBoolToObject(doc, "instant", st->instant);
    cJSON_AddBoolToObject(doc, "chime", st->chime);
    cJSON_AddBoolToObject(doc, "entry_delay", st->entry_delay);
    cJSON_AddBoolToObject(doc, "exit_delay", st->exit_delay);
    cJSON_AddBoolToObject(doc, "ready_to_arm", st->ready_to_arm);
    cJSON_AddBoolToObject(doc, "bypass_active", st->bypass_active);
    cJSON_AddNumberToObject(doc, "last_user", st->last_user);

    cJSON *bypassed = cJSON_CreateArray();
    for (int z = 1; z <= nx8_panel_zone_count(); z++) {
        if (nx8_panel_zone_bypassed(st, z)) {
            cJSON_AddItemToArray(bypassed, cJSON_CreateNumber(z));
        }
    }
    cJSON_AddItemToObject(doc, "bypassed_zones", bypassed);

    char *payload = cJSON_PrintUnformatted(doc);
    if (payload) {
        topic(s_topic, sizeof(s_topic), "alarm/attributes");
        pub(s_topic, payload, true);
        cJSON_free(payload);
    }
    cJSON_Delete(doc);
}

/** Publish whatever differs from the last published snapshot. */
static void publish_state(const nx8_panel_status_t *st, bool force) {
    char buf[16];

    if (force || st->state != s_published.state) {
        topic(s_topic, sizeof(s_topic), "alarm/state");
        pub(s_topic, nx8_arm_state_ha(st->state), true);
    }

    int zone_count = mqtt_zone_count();
    for (int z = 1; z <= zone_count; z++) {
        if (!nx8_panel_zone_known(st, z)) continue;
        bool open = nx8_panel_zone_open(st, z);
        if (force || !nx8_panel_zone_known(&s_published, z) ||
            open != nx8_panel_zone_open(&s_published, z)) {
            topic(s_topic2, sizeof(s_topic2), "zone/%d", z);
            pub_bool(s_topic2, open);
        }
    }
    for (int z = NX8_LEGACY_ZONE_COUNT + 1; z <= zone_count; z += NX8_ZONES_PER_BANK) {
        bool known = nx8_panel_zone_known(st, z);
        if (force || known != nx8_panel_zone_known(&s_published, z)) {
            topic(s_topic2, sizeof(s_topic2), "zone-bank/%d/available", (z - 1) / NX8_ZONES_PER_BANK);
            pub(s_topic2, known ? "online" : "offline", true);
        }
    }

    if (force || st->ready_to_arm != s_published.ready_to_arm) {
        topic(s_topic, sizeof(s_topic), "ready");
        pub_bool(s_topic, st->ready_to_arm);
    }
    if (force || st->fire != s_published.fire) {
        topic(s_topic, sizeof(s_topic), "fire");
        pub_bool(s_topic, st->fire);
    }
    if (force || st->tamper != s_published.tamper) {
        topic(s_topic, sizeof(s_topic), "tamper");
        pub_bool(s_topic, st->tamper);
    }
    if (force || st->bus_ok != s_published.bus_ok) {
        topic(s_topic, sizeof(s_topic), "bus");
        pub_bool(s_topic, st->bus_ok);
    }
    if (force || st->last_user != s_published.last_user) {
        topic(s_topic, sizeof(s_topic), "last_user");
        snprintf(buf, sizeof(buf), "%u", st->last_user);
        pub(s_topic, buf, true);
    }

    if (force) {
        topic(s_topic, sizeof(s_topic), "version");
        pub(s_topic, ota_running_version(), true);
    }

    /* The attribute blob is cheap enough to send whenever anything moved. */
    publish_attributes(st);
    if (force) publish_health();

    s_published = *st;
    s_have_published = true;
}

/* ----------------------------------------------------------------- events */

static void handle_command(const esp_mqtt_event_t *event) {
    const char *payload = event->data;
    int len = event->data_len;
    char cmd[24];
    esp_err_t err;

    /*
     * Never act on a retained command. A retained DISARM sitting on the
     * command topic would be redelivered on every reconnect and disarm the
     * panel each time, indefinitely -- so treat one as a misconfiguration,
     * say so, and clear it.
     */
    if (event->retain) {
        ESP_LOGW(TAG, "ignoring RETAINED command on the command topic; clearing it");
        esp_mqtt_client_publish(s_client, s_cmd_topic, "", 0, 1, true);
        return;
    }

    bool is_ota = event->topic && event->topic_len == (int)strlen(s_ota_topic) &&
                  strncmp(event->topic, s_ota_topic, event->topic_len) == 0;

    if (is_ota) {
        char url[256];
        if (len <= 0 || len >= (int)sizeof(url)) return;
        memcpy(url, payload, len);
        url[len] = '\0';

        esp_err_t ota_err = ota_start(url);
        ESP_LOGW(TAG, "OTA requested from %s: %s", url, esp_err_to_name(ota_err));
        return;
    }

    /* Positive match on the alarm topic. Adding the OTA branch above replaced
     * this check, which left anything that was not an OTA message falling
     * through into arm/disarm parsing. */
    if (!event->topic || event->topic_len != (int)strlen(s_cmd_topic) ||
        strncmp(event->topic, s_cmd_topic, event->topic_len) != 0) {
        return;
    }

    if (len <= 0 || len >= (int)sizeof(cmd)) return;
    memcpy(cmd, payload, len);
    cmd[len] = '\0';

    if (!strcmp(cmd, "ARM_AWAY")) {
        err = nx8_panel_arm_away(NX8_SRC_MQTT);
    } else if (!strcmp(cmd, "ARM_HOME") || !strcmp(cmd, "ARM_NIGHT")) {
        err = nx8_panel_arm_stay(NX8_SRC_MQTT);
    } else if (!strcmp(cmd, "DISARM")) {
        err = nx8_panel_disarm(NX8_SRC_MQTT);
    } else {
        ESP_LOGW(TAG, "ignoring unknown command '%s'", cmd);
        return;
    }

    if (err != ESP_OK) {
        ESP_LOGW(TAG, "%s rejected: %s", cmd, nx8_panel_error_text(err));
    }
}

static void mqtt_event_handler(void *args, esp_event_base_t base, int32_t event_id, void *event_data) {
    esp_mqtt_event_handle_t event = event_data;

    switch ((esp_mqtt_event_id_t)event_id) {
        case MQTT_EVENT_CONNECTED: {
            /* Our own buffer: s_topic belongs to the publisher task. */
            char t[TOPIC_MAX];

            ESP_LOGI(TAG, "connected to %s", s_cfg.uri);
            s_state = HA_MQTT_CONNECTED;
            s_stats.connects++;

            /* Invalidate broker-retained reports from a previous boot before
             * the device announces itself. The publisher will restore known banks. */
            int zone_count = mqtt_zone_count();
            for (int z = NX8_LEGACY_ZONE_COUNT + 1; z <= zone_count; z += NX8_ZONES_PER_BANK) {
                topic(t, sizeof(t), "zone-bank/%d/available", (z - 1) / NX8_ZONES_PER_BANK);
                esp_mqtt_client_publish(s_client, t, "offline", 0, 1, true);
            }

            topic(t, sizeof(t), "status");
            esp_mqtt_client_publish(s_client, t, "online", 0, 1, true);

            topic(s_cmd_topic, sizeof(s_cmd_topic), "alarm/set");
            esp_mqtt_client_subscribe(s_client, s_cmd_topic, 1);

            topic(s_ota_topic, sizeof(s_ota_topic), "ota/set");
            esp_mqtt_client_subscribe(s_client, s_ota_topic, 1);

            /* Republish everything: discovery may have been purged, and HA may
             * have restarted since we last spoke. */
            s_have_published = false;
            s_connected = true;
            xTaskNotifyGive(s_pub_task);
            break;
        }
        case MQTT_EVENT_DISCONNECTED:
            ESP_LOGW(TAG, "disconnected");
            s_connected = false;
            /* Never connected means the settings are probably wrong; having
             * been connected means the network dropped and it will retry. */
            s_state = (s_state == HA_MQTT_CONNECTED) ? HA_MQTT_CONNECTING : HA_MQTT_FAILED;
            break;
        case MQTT_EVENT_DATA:
            handle_command(event);
            break;
        case MQTT_EVENT_ERROR:
            ESP_LOGE(TAG, "mqtt error");
            if (s_state == HA_MQTT_CONNECTING) s_state = HA_MQTT_FAILED;
            break;
        default:
            break;
    }
}

/* ------------------------------------------------------- publisher plumbing */

static esp_err_t client_restart(void);

static void on_panel_status(const nx8_panel_status_t *status, void *ctx) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_pending = *status;
    xSemaphoreGive(s_lock);
    if (s_pub_task) xTaskNotifyGive(s_pub_task);
}

/* How often to resend everything even when nothing has changed. */
#define REPUBLISH_S 300

static int64_t s_last_full_us;

static void publisher_task(void *arg) {
    bool cleanup_pending = false;
    for (;;) {
        /* Wake on a status change, and periodically so a reconnect that raced
         * with a quiet panel still gets its full republish. */
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000));

        if (s_reconfigure) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_cfg = s_pending_cfg;
            s_reconfigure = false;
            xSemaphoreGive(s_lock);
            client_restart();
        }

        if (!s_connected) continue;

        nx8_panel_status_t st;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        st = s_pending;
        xSemaphoreGive(s_lock);

        /* Update progress moves without the panel moving, so it needs its own
         * pass rather than riding on a status change. */
        ota_status_t ota;
        ota_get_status(&ota);
        if (s_connected && (ota.state != s_last_ota.state || ota.percent != s_last_ota.percent)) {
            char text[96];
            switch (ota.state) {
                case OTA_RUNNING:
                    if (ota.percent >= 0) snprintf(text, sizeof(text), "downloading %d%%", ota.percent);
                    else snprintf(text, sizeof(text), "%s", ota.detail);
                    break;
                case OTA_SUCCESS: snprintf(text, sizeof(text), "restarting"); break;
                case OTA_FAILED:  snprintf(text, sizeof(text), "failed: %s", ota.detail); break;
                default:          snprintf(text, sizeof(text), "idle"); break;
            }
            topic(s_topic, sizeof(s_topic), "ota/state");
            pub(s_topic, text, true);
            s_last_ota = ota;
        }

        /*
         * A full republish on a timer as well as on change.
         *
         * State topics are retained, so a broker that has them is enough --
         * until one publish is lost, or the broker is restarted without
         * persistence, or Home Assistant is rebuilt. Any of those leaves an
         * alarm panel showing whatever it last happened to hear, indefinitely,
         * with nothing to correct it: a panel that does not move produces no
         * further messages. On a device meant to run untouched for years, that
         * silence is the failure mode, so it costs one sweep every few minutes
         * to remove it.
         */
        int64_t now = esp_timer_get_time();
        bool due = (now - s_last_full_us) > (int64_t)REPUBLISH_S * 1000000;

        bool force = !s_have_published;
        if (force || due) {
            uint32_t before = s_stats.published;
            if (force) {
                publish_discovery();
                cleanup_pending = true;
            }
            publish_state(&st, true);
            s_last_full_us = now;
            if (force) {
                ESP_LOGI(TAG, "announced %" PRIu32 " discovery and state topics as %s",
                         s_stats.published - before, s_cfg.node_id);
            }
        } else if (memcmp(&st, &s_published, sizeof(st)) != 0) {
            publish_state(&st, false);
        }

        if (cleanup_pending) cleanup_pending = !clear_excluded_zones();
    }
}

/* ------------------------------------------------------------- public API */

void ha_mqtt_default_config(ha_mqtt_config_t *config) {
    uint8_t mac[6] = {0};

    if (!config) return;
    memset(config, 0, sizeof(*config));

    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(config->node_id, sizeof(config->node_id), "nx8_%02x%02x%02x", mac[3], mac[4], mac[5]);
    /* Named for the panel this build was compiled to describe, rather than
     * for the repository. A user with an NX-6V2 should not have to explain to
     * themselves why Home Assistant calls it an NX-8. */
    snprintf(config->device_name, sizeof(config->device_name), "%s Alarm",
             nx8_model_name((nx8_model_t)settings_load_model()));
    snprintf(config->prefix, sizeof(config->prefix), "nx8");
    snprintf(config->discovery, sizeof(config->discovery), "homeassistant");
}

/** Tear down any existing client and bring one up from s_cfg. Publisher task only. */
static esp_err_t client_restart(void) {
    if (s_client) {
        esp_mqtt_client_stop(s_client);
        esp_mqtt_client_destroy(s_client);
        s_client = NULL;
    }
    s_connected = false;
    s_have_published = false;

    char will_topic[TOPIC_MAX];
    topic(will_topic, sizeof(will_topic), "status");

    esp_mqtt_client_config_t mqtt_cfg = {
        .broker.address.uri = s_cfg.uri,
        .credentials.username = s_cfg.username[0] ? s_cfg.username : NULL,
        .credentials.authentication.password = s_cfg.password[0] ? s_cfg.password : NULL,
        .credentials.client_id = s_cfg.node_id,
        .session.last_will = {
            .topic = will_topic,
            .msg = "offline",
            .msg_len = 7,
            .qos = 1,
            .retain = 1,
        },
        .session.keepalive = 30,
    };

    s_client = esp_mqtt_client_init(&mqtt_cfg);
    if (!s_client) {
        s_state = HA_MQTT_FAILED;
        return ESP_FAIL;
    }

    esp_err_t err = esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL);
    if (err == ESP_OK) err = esp_mqtt_client_start(s_client);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "could not start the client: %s", esp_err_to_name(err));
        esp_mqtt_client_destroy(s_client);
        s_client = NULL;
        s_state = HA_MQTT_FAILED;
        return err;
    }

    s_state = HA_MQTT_CONNECTING;
    ESP_LOGI(TAG, "publishing as %s to %s", s_cfg.node_id, s_cfg.uri);
    return ESP_OK;
}

ha_mqtt_state_t ha_mqtt_get_state(void) { return s_state; }

const char *ha_mqtt_state_text(ha_mqtt_state_t state) {
    switch (state) {
        case HA_MQTT_CONNECTING: return "connecting";
        case HA_MQTT_CONNECTED:  return "connected";
        case HA_MQTT_FAILED:     return "unreachable";
        default:                 return "not set";
    }
}

esp_err_t ha_mqtt_apply_config(const ha_mqtt_config_t *config) {
    ESP_RETURN_ON_ERROR(ha_mqtt_start(config), TAG, "apply config");
    return ESP_OK;
}

esp_err_t ha_mqtt_start(const ha_mqtt_config_t *config) {
    ESP_RETURN_ON_FALSE(config && config->uri[0], ESP_ERR_INVALID_ARG, TAG, "no broker uri");

    s_cfg = *config;
    if (!s_cfg.prefix[0]) snprintf(s_cfg.prefix, sizeof(s_cfg.prefix), "nx8");
    if (!s_cfg.discovery[0]) snprintf(s_cfg.discovery, sizeof(s_cfg.discovery), "homeassistant");
    if (!s_cfg.device_name[0]) snprintf(s_cfg.device_name, sizeof(s_cfg.device_name), "NX-8 Alarm");

    if (!s_initialised) {
        s_lock = xSemaphoreCreateMutex();
        ESP_RETURN_ON_FALSE(s_lock, ESP_ERR_NO_MEM, TAG, "no memory");

        if (xTaskCreate(publisher_task, "ha_pub", 5120, NULL, 4, &s_pub_task) != pdPASS) {
            return ESP_ERR_NO_MEM;
        }
        ESP_RETURN_ON_ERROR(nx8_panel_add_observer(on_panel_status, NULL), TAG, "add observer");
        s_initialised = true;
    }

    nx8_panel_get_status(&s_pending);
    memset(&s_published, 0, sizeof(s_published));

    /* Hand the blocking part to the publisher task: esp_mqtt_client_stop()
     * waits for the client task to exit, and callers include button handlers
     * that hold the LVGL lock. */
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_pending_cfg = s_cfg;
    s_reconfigure = true;
    xSemaphoreGive(s_lock);

    s_state = HA_MQTT_CONNECTING;
    xTaskNotifyGive(s_pub_task);
    return ESP_OK;
}

esp_err_t ha_mqtt_stop(void) {
    if (!s_client) return ESP_OK;

    /* Say goodbye explicitly. esp_mqtt_client_stop() sends a clean DISCONNECT,
     * which makes the broker discard our will -- so without this the retained
     * status stays "online" and Home Assistant shows an available alarm whose
     * state has quietly stopped moving. */
    char t[TOPIC_MAX];
    topic(t, sizeof(t), "status");
    esp_mqtt_client_publish(s_client, t, "offline", 0, 1, true);

    s_connected = false;
    s_state = HA_MQTT_IDLE;
    esp_mqtt_client_stop(s_client);
    esp_mqtt_client_destroy(s_client);
    s_client = NULL;
    return ESP_OK;
}

bool ha_mqtt_is_connected(void) { return s_connected; }

void ha_mqtt_get_stats(ha_mqtt_stats_t *out_stats) {
    if (out_stats) *out_stats = s_stats;
}

const char *ha_mqtt_uri(void) { return s_cfg.uri; }
