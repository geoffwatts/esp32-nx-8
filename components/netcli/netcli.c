#include "netcli/netcli.h"

#include <errno.h>
#include <stdlib.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>

#include "diag/diag.h"
#include "esp_log.h"
#include "esp_system.h"
#include "evlog/evlog.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ha_mqtt/ha_mqtt.h"
#include "nx8_bus/nx8_bus.h"
#include "nx8_panel/nx8_panel.h"
#include "nx8_panel/nx8_survey.h"
#include "ota/ota.h"
#include "nx8_panel/nx8_logic.h"
#include "nx8_panel/nx8_prog_table.h"
#include "storage/settings.h"
#include "timesync/timesync.h"
#include "wifi/wifi.h"

static const char *TAG = "netcli";

#define NETCLI_LINE_MAX 192
#define OUT_MAX 512
#define MAX_ARGS 8

/* One client at a time: this is a maintenance port, and refusing a second
 * connection is better than letting anyone exhaust the device's sockets. */
#define BACKLOG 1

/* Drop an idle session rather than holding the single slot forever. */
#define IDLE_TIMEOUT_S 600

/* A wrong password costs a whole reconnect, which makes guessing over the
 * network tedious without needing any state to track attempts. */
#define MAX_AUTH_FAILURES 3

static int s_listen_fd = -1;
static int s_client_fd = -1;
static uint16_t s_port;
static volatile bool s_running;

static void out(const char *fmt, ...) {
    char buf[OUT_MAX];
    va_list ap;

    if (s_client_fd < 0) return;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if (n >= (int)sizeof(buf)) n = sizeof(buf) - 1;
    send(s_client_fd, buf, n, 0);
}

/** Send a large blob in pieces; the socket buffer is far smaller than a log. */
static void out_blob(const char *text, size_t len) {
    size_t sent = 0;

    while (sent < len && s_client_fd >= 0) {
        int n = send(s_client_fd, text + sent, len - sent > 512 ? 512 : len - sent, 0);
        if (n <= 0) return;
        sent += (size_t)n;
    }
}

/* ------------------------------------------------------------- commands */

/* The Kconfig option that compiles a model's table in. The V2 panels share the
 * NX-6V2's. */
static const char *model_option(nx8_model_t model) {
    switch (model) {
    case NX8_MODEL_NX8: return "NX8";
    case NX8_MODEL_NX8E: return "NX8E";
    case NX8_MODEL_NX6: return "NX6";
    case NX8_MODEL_NX4: return "NX4";
    case NX8_MODEL_R128: return "R128";
    default: return "NX6V2";
    }
}

static void cmd_help(bool authed) {
    out("\r\nNX-8 alarm panel console\r\n\r\n");
    out("Diagnostics (no login needed)\r\n");
    out("  status              panel, network and broker state\r\n");
    out("  stats               bus, protocol and MQTT counters\r\n");
    out("  addresses           every address seen on the bus, with counts\r\n");
    out("  log [n]             recent log output, newest last\r\n");
    out("  events [n]          events kept in flash, survives reboots\r\n");
    out("  trace off|keys|all  log bus traffic; 'keys' filters out the\r\n");
    out("                      constant panel status broadcasts\r\n");
    out("  time                current time and timezone\r\n");
    out("\r\nConfiguration (needs login)\r\n");
    out("  login <password>    password is set on the touchscreen\r\n");
    out("  wifi <ssid> <pass>  store credentials and reconnect\r\n");
    out("  mqtt <uri> [u] [p]  store broker settings and reconnect\r\n");
    out("  update <url>        install firmware from a URL\r\n");
    out("  tz <posix>          set timezone, e.g. EST5EDT,M3.2.0,M11.1.0\r\n");
    out("  secrets on|off      show user codes in the bus trace, in clear;\r\n");
    out("                      resets to off when you disconnect\r\n");
    out("  unlock / lock       allow or forbid writes in this session\r\n");
    out("  model [name]        which panel the location table describes\r\n");
    out("                      e.g. nx-6v2, nx-8 or r128 (Hills Reliance)\r\n");
    out("  locations [text]    list documented locations, optionally filtered\r\n");
    out("  en                  configuration mode, grouped as the manual groups it\r\n");
    out("  bypass <zone> / unbypass <zone>\r\n");
    out("  user list|get|set|delete    read and change user codes\r\n");
    out("  config [text]       search settings by name\r\n");
    out("  config get <name>   read one setting\r\n");
    out("  config set <name> <on|off|number>\r\n");
    out("  panel-events [n]    read R128 panel history (default 10, limit 30)\r\n");
    out("  prog read <loc>     show a programming location\r\n");
    out("  prog set <loc> <seg> <val>   change one segment, then verify it\r\n");
    out("  prog bit <loc> <seg> <bit> on|off   change one bit\r\n");
    out("  reboot\r\n");
    out("  quit\r\n");
    out("\r\nArming, disarming and the alarm code are deliberately not available\r\n");
    out("here. Use Home Assistant, which your broker authenticates.\r\n\r\n");
    if (!authed && !settings_have_console_pass()) {
        out("No console password is set, so configuration is locked. Set one\r\n");
        out("under Settings -> Remote console on the touchscreen.\r\n\r\n");
    }
}

/*
 * Every destination address seen on the bus, with a count.
 *
 * Legal slots are 0x00-0x08 (the panel's own broadcast and reply addresses) and
 * 0xc0-0xf8 in steps of 8 (keypads). Anything else is flagged: it is either a
 * module type nobody here has identified, or the receiver losing sync, and the
 * counts tell those apart -- a real device climbs steadily.
 */
static void cmd_addresses(void) {
    static uint32_t census[256];
    nx8_panel_addr_census(census);

    out("addr   messages  what\r\n");
    for (int a = 0; a < 256; a++) {
        if (!census[a]) continue;

        const char *what;
        if (a <= 0x07)                              what = "panel status broadcast";
        else if (a == 0x08)                         what = "panel (as destination)";
        else if (a >= 0xc0 && ((a - 0xc0) % 8) == 0) what = "keypad slot";
        else                                        what = "NOT A LEGAL ADDRESS";

        out("0x%02x  %9" PRIu32 "  %s%s\r\n", a, census[a], what,
            (a == nx8_panel_keypad_addr()) ? "  <- us" : "");
    }
}

static void cmd_status(void) {
    nx8_panel_status_t st;
    char ip[16];

    nx8_panel_get_status(&st);

    out("alarm     %s%s\r\n", nx8_arm_state_name(st.state),
        st.ready_to_arm ? " (ready)" : " (not ready)");
    out("zones     open 0x%llx  bypassed 0x%llx\r\n",
        (unsigned long long)st.zones_open, (unsigned long long)st.zones_bypassed);
    out("bus       %s\r\n", st.bus_ok ? "active" : "SILENT");
    out("address   0x%02x%s\r\n", nx8_panel_keypad_addr(),
        nx8_panel_surveying() ? "  (surveying, not answering yet)" : "");
    out("code      %s\r\n", st.code_set ? "stored" : "not set");
    out("wifi      %s %s\r\n", wifi_is_connected() ? wifi_get_ssid() : "(offline)",
        wifi_get_ip(ip, sizeof(ip)) ? ip : "");
    out("broker    %s\r\n", ha_mqtt_state_text(ha_mqtt_get_state()));
    out("trace     %s%s\r\n", nx8_trace_mode_name(nx8_panel_trace_mode()),
        nx8_panel_trace_secrets() ? "  (SHOWING CODES IN CLEAR)" : "");
    out("firmware  %s\r\n", ota_running_version());
    char now[48];
    timesync_now_string(now, sizeof(now));
    out("time      %s\r\n", now);
}

static void cmd_stats(void) {
    nx8_panel_diag_t panel;
    nx8_bus_stats_t bus;
    ha_mqtt_stats_t mqtt;
    uint32_t stored = 0, dropped = 0;

    nx8_panel_get_diag(&panel);
    nx8_bus_get_stats(&bus);
    ha_mqtt_get_stats(&mqtt);
    evlog_get_stats(&stored, &dropped);

    out("messages %" PRIu32 "  crc_fail %" PRIu32 "  resync %" PRIu32 "  truncated %" PRIu32 "\r\n",
        panel.messages, panel.crc_failures, panel.resyncs, panel.timeouts);
    out("         long-form %" PRIu32 " (carried a source address)\r\n", panel.long_form);
    out("         send windows skipped %" PRIu32 " (bus not known idle)\r\n",
        panel.send_windows_skipped);
    out("polls    answered %" PRIu32 "  missed %" PRIu32 "\r\n",
        panel.poll_acks, panel.poll_ack_failures);
    out("commands sent %" PRIu32 "  given up %" PRIu32 "\r\n",
        panel.commands_sent, panel.commands_abandoned);
    out("bus      symbols %" PRIu32 "  framing %" PRIu32 "  overrun %" PRIu32 "\r\n",
        bus.symbols_received, bus.framing_errors, bus.queue_overruns);
    out("bus tx   sent %" PRIu32 "  timeouts %" PRIu32 "  rx restarts %" PRIu32 "/%" PRIu32 "\r\n",
        bus.messages_sent, bus.tx_timeouts, bus.rx_restarts, bus.rx_restart_needed);
    out("panel events %" PRIu32 " replies received\r\n", panel.panel_event_replies);
    out("mqtt     published %" PRIu32 "  dropped %" PRIu32 "  connects %" PRIu32 "\r\n",
        mqtt.published, mqtt.dropped, mqtt.connects);
    out("events   stored %" PRIu32 "  lost %" PRIu32 "\r\n", stored, dropped);
    out("heap     %u free\r\n", (unsigned)esp_get_free_heap_size());
#if CONFIG_NX8_R128_EXPERIMENTAL_STAY
    out("Reliance Stay frames %" PRIu32 "\r\n", panel.r128_stay_sent);
#endif
}

static void cmd_log(int lines) {
    size_t cap = 4096;
    char *text = malloc(cap);

    if (!text) {
        out("out of memory\r\n");
        return;
    }
    size_t n = diag_log_read(text, cap);
    if (!n) {
        out("(log is empty)\r\n");
    } else if (lines > 0) {
        /* Walk back from the end so "log 20" is the newest twenty. */
        size_t start = n;
        int seen = 0;
        while (start > 0 && seen < lines) {
            start--;
            if (text[start] == '\n' && start != n - 1) seen++;
        }
        if (start > 0) start++;
        out_blob(text + start, n - start);
    } else {
        out_blob(text, n);
    }
    free(text);
}

static void cmd_panel_events(int count) {
    static const char *const labels[128] = {
        [0] = "Alarm", [1] = "Alarm restore",
        [2] = "Bypass", [3] = "Bypass restore",
        [4] = "Tamper", [5] = "Tamper restore",
        [36] = "Expander trouble", [37] = "Expander trouble restore",
        [40] = "Open", [41] = "Close", [42] = "Exit error",
        [119] = "Clock change", [120] = "First to open", [121] = "Last to close",
    };
    uint8_t latest;
    esp_err_t err = nx8_panel_latest_event(&latest);
    if (err != ESP_OK) {
        if (err == ESP_ERR_NOT_SUPPORTED) out("Panel history is available in model r128\r\n");
        else if (err == ESP_ERR_NOT_FOUND) out("Waiting for the panel history cursor\r\n");
        else out("Panel history unavailable: %s\r\n", esp_err_to_name(err));
        return;
    }

    int index = latest;
    for (int i = 0; i < count && index >= 0; i++, index--) {
        nx8_panel_event_t event;
        err = nx8_panel_read_event((uint8_t)index, &event);
        if (err != ESP_OK) {
            out("Event %d read failed: %s\r\n", index, esp_err_to_name(err));
            break;
        }
        unsigned type = event.type & 0x7f;
        out("%3d  %02u-%02u %02u:%02u  %s (type %u)", index,
            event.month, event.day, event.hour, event.minute,
            labels[type] ? labels[type] : "Unknown event", type);
        if (type == 40 || type == 41 || type == 42 || type == 120 || type == 121) {
            out("  user %u", (unsigned)event.subject + 1);
        } else if (type <= 5) {
            out("  zone %u", (unsigned)event.subject + 1);
        } else {
            out("  data 0x%02x", event.subject);
        }
        out("\r\n");
    }
}

static void cmd_events(int count) {
    if (count <= 0 || count > 60) count = 30;

    evlog_record_t *records = malloc(sizeof(evlog_record_t) * count);
    if (!records) {
        out("out of memory\r\n");
        return;
    }

    int n = evlog_read(records, count);
    if (!n) out("(no events recorded)\r\n");
    for (int i = 0; i < n; i++) {
        char when[24];
        timesync_format(records[i].unix_time, records[i].uptime_s, when, sizeof(when));
        out("%-15s %-6s %s\r\n", when,
            evlog_type_name((evlog_type_t)records[i].type), records[i].text);
    }
    free(records);
}

static bool check_password(const char *given) {
    char stored[SETTINGS_CONSOLE_PASS_LEN] = "";

    if (!settings_have_console_pass() || !settings_load_console_pass(stored)) return false;
    if (!stored[0]) return false;
    return strcmp(stored, given) == 0;
}

/* ---------------------------------------------------------------- session */

/*
 * Everything one console session remembers. Was a growing list of by-reference
 * parameters; the configuration mode needs two more, and the next feature would
 * need another.
 */
typedef struct {
    bool authed;
    bool quit;
    bool writes;      /*!< 'unlock' has been given */
    bool config;      /*!< inside configuration mode */
    int category;     /*!< which group, or -1 at the top of it */
    int auth_failures;
} session_t;

/** Where you are, in the prompt, the way a network device does it. */
static void prompt(const session_t *ses) {
    if (!ses->config) {
        out("> ");
    } else if (ses->category < 0) {
        out("# ");
    } else {
        nx8_model_t model = (nx8_model_t)settings_load_model();
        const char *c = nx8_category(model, ses->category);
        out("%s # ", c ? c : "?");
    }
}

/** List the setting groups this panel's table defines. */
static void cmd_categories(nx8_model_t model) {
    int nc = nx8_category_count(model);
    int ns;
    const nx8_setting_t *t = nx8_settings(model, &ns);

    if (!nc) {
        out("no tables compiled in for %s\r\n", nx8_model_name(model));
        return;
    }
    for (int c = 0; c < nc; c++) {
        int n = 0;
        for (int i = 0; i < ns; i++) {
            if (t[i].category == c) n++;
        }
        out("  %-38s %3d setting%s\r\n", nx8_category(model, c), n, n == 1 ? "" : "s");
    }
    out("\r\nType a group name to enter it. '..' goes back, 'end' leaves.\r\n");
}

/**
 * Match a group by name, accepting any unambiguous prefix.
 *
 * @return the index, -1 for no match, -2 when several matched.
 */
static int find_category(nx8_model_t model, const char *name) {
    int nc = nx8_category_count(model);
    int hit = -1;

    for (int c = 0; c < nc; c++) {
        const char *cn = nx8_category(model, c);
        if (!strcasecmp(cn, name)) return c;
        if (!strncasecmp(cn, name, strlen(name))) hit = (hit >= 0) ? -2 : c;
    }
    return hit;
}

/** Read one setting's current value into `out`, which must hold 12 bytes. */
static esp_err_t setting_value(const nx8_setting_t *set, char *outbuf) {
    nx8_prog_location_t loc;
    esp_err_t err = nx8_prog_read(0, set->location, &loc);

    if (err != ESP_OK) return err;
    if (set->segment < 1 || set->segment > loc.segments) return ESP_ERR_INVALID_SIZE;
    /* A long location whose continuation did not arrive: better to say so than
     * to read past what was fetched and print it as a value. */
    if (set->segment > loc.have) return ESP_ERR_NOT_FINISHED;

    uint8_t cur = loc.data[set->segment - 1];
    if (set->bit) {
        snprintf(outbuf, 12, "%s", (cur & (1 << (set->bit - 1))) ? "on" : "off");
    } else {
        snprintf(outbuf, 12, "%u", cur);
    }
    return ESP_OK;
}

/** Every setting in a group, with what the panel currently holds. */
static void cmd_print_category(nx8_model_t model, int category) {
    int ns;
    const nx8_setting_t *t = nx8_settings(model, &ns);
    uint8_t last = 0xff;

    for (int i = 0; i < ns; i++) {
        if (t[i].category != category) continue;

        /* One read per location, not per setting: a group can hold sixty. */
        char v[12] = "?";
        if (setting_value(&t[i], v) != ESP_OK) snprintf(v, sizeof(v), "unreadable");
        if (t[i].location != last) {
            out("  [location %u]\r\n", t[i].location);
            last = t[i].location;
        }
        out("    %-44s %s\r\n", t[i].text, v);
    }
}

/** Set a setting by the name the manual gives it. */
static void cmd_set_named(nx8_model_t model, session_t *ses, const char *name,
                          const char *value) {
    int ns;
    const nx8_setting_t *t = nx8_settings(model, &ns);
    const nx8_setting_t *found = NULL;

    if (!name || !value) {
        out("usage: set \"<name>\" <on|off|number>\r\n");
        return;
    }
    for (int i = 0; i < ns && !found; i++) {
        if (t[i].category != ses->category) continue;
        if (!strcasecmp(t[i].text, name) || !strcasecmp(t[i].name, name)) found = &t[i];
    }
    if (!found) {
        out("nothing called '%s' in this group -- 'print' lists them\r\n", name);
        return;
    }
    if (!ses->writes) {
        out("writes are locked -- 'unlock' first\r\n");
        return;
    }
    if (nx8_prog_location_locked(model, found->location)) {
        out("'%s' is in location %u, which holds the go-to-program code or its\r\n"
            "authorisation. This device will not write those.\r\n",
            found->text, found->location);
        return;
    }

    nx8_prog_location_t loc;
    if (nx8_prog_read(0, found->location, &loc) != ESP_OK) {
        out("could not read location %u\r\n", found->location);
        return;
    }
    uint8_t cur = loc.data[found->segment - 1];
    uint8_t want;

    if (found->bit) {
        bool on = !strcasecmp(value, "on") || !strcmp(value, "1");
        want = on ? (uint8_t)(cur | (1 << (found->bit - 1)))
                  : (uint8_t)(cur & ~(1 << (found->bit - 1)));
    } else {
        int v = atoi(value);
        if (v < found->min || v > found->max) {
            out("'%s' takes %u to %u; %d is outside that\r\n",
                found->text, found->min, found->max, v);
            return;
        }
        want = (uint8_t)v;
    }

    esp_err_t err = nx8_prog_set(0, found->location, found->segment - 1, want);
    if (err == ESP_OK) out("Set \"%s\" to %s\r\n", found->text, value);
    else out("failed: %s\r\n", esp_err_to_name(err));
}

static void handle_line(char *line, session_t *ses) {
    char *argv[MAX_ARGS] = {0};
    int argc = 0;

    /*
     * Split on whitespace, but keep "quoted phrases" whole: settings are named
     * the way the manual names them, and most of those names contain spaces.
     */
    for (char *p = line; *p && argc < MAX_ARGS;) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        if (*p == '"') {
            argv[argc++] = ++p;
            while (*p && *p != '"') p++;
        } else {
            argv[argc++] = p;
            while (*p && *p != ' ' && *p != '\t') p++;
        }
        if (*p) *p++ = '\0';
    }
    if (!argc) return;

    /* ---- configuration mode ---------------------------------------- */
    if (ses->config) {
        nx8_model_t model = (nx8_model_t)settings_load_model();
        const char *cmd0 = argv[0];

        if (!strcmp(cmd0, "?") || !strcmp(cmd0, "help")) {
            if (ses->category < 0) {
                cmd_categories(model);
            } else {
                out("  print                 every setting here, with its value\r\n");
                out("  set \"<name>\" <value>  on/off, or a number\r\n");
                out("  ..                    back to the group list\r\n");
                out("  end                   leave configuration mode\r\n");
            }
            return;
        }
        if (!strcmp(cmd0, "..")) {
            if (ses->category < 0) ses->config = false;
            else ses->category = -1;
            return;
        }
        if (!strcmp(cmd0, "end") || !strcmp(cmd0, "exit")) {
            ses->config = false;
            ses->category = -1;
            return;
        }
        if (ses->category >= 0 && (!strcmp(cmd0, "print") || !strcmp(cmd0, "show"))) {
            cmd_print_category(model, ses->category);
            return;
        }
        if (ses->category >= 0 && !strcmp(cmd0, "set")) {
            cmd_set_named(model, ses, argc > 1 ? argv[1] : NULL, argc > 2 ? argv[2] : NULL);
            return;
        }
        if (ses->category < 0) {
            /* Anything else at the top of configuration mode is a group name. */
            int c = find_category(model, cmd0);
            if (c == -2) {
                out("'%s' matches more than one group\r\n", cmd0);
            } else if (c < 0) {
                out("no group called '%s' -- '?' lists them\r\n", cmd0);
            } else {
                ses->category = c;
            }
            return;
        }
        out("not understood here -- '?' for what this group accepts\r\n");
        return;
    }

    const char *cmd = argv[0];

    if (!strcmp(cmd, "help") || !strcmp(cmd, "?")) {
        cmd_help(ses->authed);
    } else if (!strcmp(cmd, "status")) {
        cmd_status();
    } else if (!strcmp(cmd, "stats")) {
        cmd_stats();
    } else if (!strcmp(cmd, "log")) {
        cmd_log(argc > 1 ? atoi(argv[1]) : 0);
    } else if (!strcmp(cmd, "events")) {
        cmd_events(argc > 1 ? atoi(argv[1]) : 0);
    } else if (!strcmp(cmd, "trace")) {
        if (argc < 2) {
            out("trace: %s\r\n", nx8_trace_mode_name(nx8_panel_trace_mode()));
        } else {
            nx8_trace_mode_t mode = NX8_TRACE_OFF;
            if (!strcmp(argv[1], "all") || !strcmp(argv[1], "on")) mode = NX8_TRACE_ALL;
            else if (!strcmp(argv[1], "keys")) mode = NX8_TRACE_KEYPADS;
            nx8_panel_set_trace(mode);
            out("trace: %s\r\n", nx8_trace_mode_name(mode));
        }
    } else if (!strcmp(cmd, "addresses")) {
        cmd_addresses();
    } else if (!strcmp(cmd, "time")) {
        char now[48];
        timesync_now_string(now, sizeof(now));
        out("time      %s\r\n", now);
        out("timezone  %s\r\n", timesync_timezone());
    } else if (!strcmp(cmd, "login")) {
        if (!settings_have_console_pass()) {
            out("No console password is set. Set one under Settings -> Remote\r\n"
                "console on the touchscreen; it cannot be set over the network.\r\n");
        } else if (argc > 1 && check_password(argv[1])) {
            ses->authed = true;
            out("authenticated\r\n");
            evlog_add(EVLOG_NET, "console login");
        } else {
            out("wrong password\r\n");
            if (++ses->auth_failures >= MAX_AUTH_FAILURES) {
                out("too many attempts, closing\r\n");
                evlog_add(EVLOG_NET, "console auth failures");
                ses->quit = true;
            }
        }
    } else if (!strcmp(cmd, "quit") || !strcmp(cmd, "exit")) {
        ses->quit = true;
    } else if (!ses->authed) {
        /* Commands below require login. */
        out("'%s' needs a login first\r\n", cmd);
    } else if (!strcmp(cmd, "panel-events")) {
        char *end;
        long count = argc == 2 ? strtol(argv[1], &end, 10) : 10;
        if (argc > 2 || (argc == 2 && (*end || count < 1 || count > 30))) {
            out("usage: panel-events [1-30]\r\n");
        } else {
            cmd_panel_events((int)count);
        }
    } else if (!strcmp(cmd, "config")) {
        nx8_model_t model = (nx8_model_t)settings_load_model();

        if (argc < 2 || (strcmp(argv[1], "get") && strcmp(argv[1], "set"))) {
            /* No subcommand: treat the argument as a search over the names. */
            const char *filter = argc > 1 ? argv[1] : NULL;
            int n, shown = 0;
            const nx8_setting_t *t = nx8_settings(model, &n);

            out("%s settings", nx8_model_name(model));
            if (filter) out(" matching \"%s\"", filter);
            out("\r\n");
            for (int i = 0; i < n; i++) {
                if (filter && !strcasestr(t[i].name, filter) &&
                    !strcasestr(t[i].text, filter)) {
                    continue;
                }
                if (t[i].bit) {
                    out("  %-28s on/off    %s\r\n", t[i].name, t[i].text);
                } else {
                    out("  %-28s %3u-%-3u  %s\r\n", t[i].name, t[i].min, t[i].max,
                        t[i].text);
                }
                shown++;
            }
            out("%d of %d%s\r\n", shown, n,
                filter ? "" : "   (config <text> to narrow this down)");
        } else {
            const nx8_setting_t *set = argc > 2 ? nx8_setting_find(model, argv[2]) : NULL;
            nx8_prog_location_t loc;

            if (!set) {
                out("no setting called '%s' -- 'config <text>' searches\r\n",
                    argc > 2 ? argv[2] : "");
            } else if (!strcmp(argv[1], "set") && !ses->writes) {
                out("writes are locked -- 'unlock' first\r\n");
            } else if (!strcmp(argv[1], "set") && nx8_prog_location_locked(model, set->location)) {
                out("'%s' lives in location %u, which holds the go-to-program\r\n"
                    "code or its authorisation. Losing those locks you out of\r\n"
                    "keypad programming with no recovery from the keypad, so this\r\n"
                    "device will not write them. Change it at the panel.\r\n",
                    set->name, set->location);
            } else if (nx8_prog_read(0, set->location, &loc) != ESP_OK) {
                out("could not read location %u\r\n", set->location);
            } else if (set->segment < 1 || set->segment > loc.segments) {
                /* The manual and the panel disagree about this location's
                 * shape; writing into it would land somewhere unintended. */
                out("the panel says location %u has %d segment%s, the manual\r\n"
                    "expects segment %u. Refusing -- check 'model'.\r\n",
                    set->location, loc.segments, loc.segments == 1 ? "" : "s",
                    set->segment);
            } else {
                uint8_t cur = loc.data[set->segment - 1];

                if (!strcmp(argv[1], "get")) {
                    if (set->bit) {
                        out("%s = %s   (%s)\r\n", set->name,
                            (cur & (1 << (set->bit - 1))) ? "on" : "off", set->text);
                    } else {
                        out("%s = %u   (%s, %u-%u)\r\n", set->name, cur, set->text,
                            set->min, set->max);
                    }
                } else if (argc < 4) {
                    out("usage: config set %s %s\r\n", set->name,
                        set->bit ? "on|off" : "<number>");
                } else if (set->bit) {
                    bool on = !strcasecmp(argv[3], "on") || !strcmp(argv[3], "1");
                    uint8_t want = on ? (uint8_t)(cur | (1 << (set->bit - 1)))
                                      : (uint8_t)(cur & ~(1 << (set->bit - 1)));
                    esp_err_t err = nx8_prog_set(0, set->location, set->segment - 1, want);
                    out(err == ESP_OK ? "%s = %s\r\n" : "failed to set %s (%s)\r\n",
                        set->name, err == ESP_OK ? (on ? "on" : "off")
                                                 : esp_err_to_name(err));
                } else {
                    int v = atoi(argv[3]);
                    if (v < set->min || v > set->max) {
                        out("%s takes %u to %u; %d is outside that\r\n",
                            set->name, set->min, set->max, v);
                    } else {
                        esp_err_t err =
                            nx8_prog_set(0, set->location, set->segment - 1, (uint8_t)v);
                        out(err == ESP_OK ? "%s = %d\r\n" : "failed to set %s (%s)\r\n",
                            set->name, err == ESP_OK ? v : 0);
                        if (err != ESP_OK) out("  %s\r\n", esp_err_to_name(err));
                    }
                }
            }
        }
    } else if (!strcmp(cmd, "user")) {
        if (argc < 2) {
            out("usage: user list\r\n"
                "       user get <n>\r\n"
                "       user set <n> <4 or 6 digits>\r\n"
                "       user delete <n>\r\n");
        } else if (!strcmp(argv[1], "list")) {
            int last = argc > 2 ? atoi(argv[2]) : 40;
            int used = 0;
            if (last < 1 || last > 99) last = 40;
            out("user  code   authority\r\n");
            for (int u = 1; u <= last; u++) {
                nx8_user_t rec;
                if (nx8_user_read((uint8_t)u, &rec) != ESP_OK) continue;
                if (!rec.present) continue;
                out("%4d  %-6s 0x%02x\r\n", u, rec.code, rec.authority);
                used++;
            }
            out("%d slot%s in use of %d checked\r\n", used, used == 1 ? "" : "s", last);
        } else if (!strcmp(argv[1], "get") && argc > 2) {
            nx8_user_t rec;
            esp_err_t err = nx8_user_read((uint8_t)atoi(argv[2]), &rec);
            if (err != ESP_OK) {
                out("read failed: %s\r\n", esp_err_to_name(err));
            } else if (!rec.present) {
                out("user %d has no code\r\n", rec.user);
            } else {
                out("user %d = %s   authority 0x%02x  partitions 0x%02x\r\n",
                    rec.user, rec.code, rec.authority, rec.partitions);
            }
        } else if ((!strcmp(argv[1], "set") || !strcmp(argv[1], "delete")) && argc > 2) {
            bool del = !strcmp(argv[1], "delete");
            int u = atoi(argv[2]);

            if (!ses->writes) {
                out("writes are locked -- 'unlock' first\r\n");
            } else if (!del && argc < 4) {
                out("usage: user set <n> <4 or 6 digits>\r\n");
            } else if (nx8_user_locked((uint8_t)u)) {
                out("refusing: user 1 is normally the master code. Change it at\r\n"
                    "the keypad, where a mistake is visible immediately.\r\n");
            } else {
                esp_err_t err = nx8_user_write((uint8_t)u, del ? NULL : argv[3]);
                if (err == ESP_OK) {
                    out("user %d %s, verified\r\n", u, del ? "deleted" : "set");
                } else {
                    out("failed: %s\r\n", esp_err_to_name(err));
                }
            }
        } else {
            out("usage: user list | get <n> | set <n> <code> | delete <n>\r\n");
        }
    } else if (!strcmp(cmd, "en") || !strcmp(cmd, "configure")) {
        nx8_model_t model = (nx8_model_t)settings_load_model();
        if (!nx8_category_count(model)) {
            out("this build carries no tables for %s, so there is nothing to\r\n"
                "navigate. Locations still read and write by number.\r\n",
                nx8_model_name(model));
        } else {
            ses->config = true;
            ses->category = -1;
            out("%s configuration. '?' lists the groups.\r\n", nx8_model_name(model));
        }
    } else if (!strcmp(cmd, "bypass") || !strcmp(cmd, "unbypass")) {
        bool want = !strcmp(cmd, "bypass");
        if (argc < 2) {
            out("usage: %s <zone>\r\n", cmd);
        } else {
            int z = atoi(argv[1]);
            esp_err_t err = nx8_zone_bypass((uint8_t)z, want);
            if (err == ESP_OK) {
                out("zone %d %s\r\n", z, want ? "bypassed" : "not bypassed");
            } else {
                out("failed: %s\r\n", esp_err_to_name(err));
            }
        }
    } else if (!strcmp(cmd, "unlock")) {
        /*
         * A local interlock, and honest about being one. The panel does not
         * require anything to read or write its configuration -- it serves both
         * to any address, in any mode, with no credential -- so this exists
         * only so that rewriting an alarm panel's settings takes a deliberate
         * second step rather than a single mistyped command.
         */
        ses->writes = true;
        out("Writes unlocked for this session.\r\n"
            "\r\n"
            "This is a guard in this device, not in the panel. The panel serves\r\n"
            "and accepts configuration from anything on the bus without asking\r\n"
            "for a code -- including the go-to-program code itself, in location\r\n"
            "42. Nothing here is protecting the panel; it protects you from a\r\n"
            "typo.\r\n");
    } else if (!strcmp(cmd, "lock")) {
        ses->writes = false;
        out("writes locked\r\n");
    } else if (!strcmp(cmd, "prog")) {
        if (argc < 3 || (strcmp(argv[1], "read") && strcmp(argv[1], "set") &&
                         strcmp(argv[1], "bit"))) {
            out("usage: prog read <location>\r\n"
                "       prog set <location> <segment> <value>\r\n"
                "       prog bit <location> <segment> <bit> on|off\r\n"
                "Segments and bits are 1-based, as the manual numbers them.\r\n");
        } else if (!ses->writes && !strcmp(argv[1], "set")) {
            out("writes are locked -- 'unlock' first\r\n");
        } else if (!strcmp(argv[1], "bit")) {
            /*
             * Bit-level editing for anything the named settings do not reach --
             * the pattern-described ranges above all, where storing every bit
             * of every location would be thousands of identical strings.
             */
            int n = atoi(argv[2]);
            int seg = argc > 3 ? atoi(argv[3]) : 0;
            int bit = argc > 4 ? atoi(argv[4]) : 0;
            bool on = argc > 5 && (!strcasecmp(argv[5], "on") || !strcmp(argv[5], "1"));
            nx8_prog_location_t loc;

            if (argc < 6 || seg < 1 || bit < 1 || bit > 8) {
                out("usage: prog bit <location> <segment> <bit 1-8> on|off\r\n");
            } else if (!ses->writes) {
                out("writes are locked -- 'unlock' first\r\n");
            } else if (n < 0 || n > UINT8_MAX) {
                out("location must be 0-255\r\n");
            } else if (nx8_prog_location_locked((nx8_model_t)settings_load_model(), (uint8_t)n)) {
                out("refusing: location %d holds the installer code or its authorisation.\r\n", n);
            } else if (nx8_prog_read(0, (uint8_t)n, &loc) != ESP_OK) {
                out("could not read location %d\r\n", n);
            } else if (seg > loc.segments) {
                out("the panel says location %d has %d segment%s\r\n", n, loc.segments,
                    loc.segments == 1 ? "" : "s");
            } else {
                uint8_t cur = loc.data[seg - 1];
                uint8_t want = on ? (uint8_t)(cur | (1 << (bit - 1)))
                                  : (uint8_t)(cur & ~(1 << (bit - 1)));
                esp_err_t err = nx8_prog_set(0, (uint8_t)n, seg - 1, want);
                if (err == ESP_OK) {
                    out("location %d segment %d bit %d = %s  (0x%02x -> 0x%02x)\r\n",
                        n, seg, bit, on ? "on" : "off", cur, want);
                } else {
                    out("failed: %s\r\n", esp_err_to_name(err));
                }
            }
        } else if (!strcmp(argv[1], "read")) {
            nx8_prog_location_t loc;
            int n = atoi(argv[2]);
            esp_err_t err = nx8_prog_read(0, (uint8_t)n, &loc);
            if (err != ESP_OK) {
                out("read failed: %s\r\n", esp_err_to_name(err));
                if (err == ESP_ERR_TIMEOUT) {
                    out("The panel did not answer. It only replies to a keypad it\r\n"
                        "polls, so this needs us enrolled -- 'status' shows whether\r\n"
                        "we are being polled.\r\n");
                }
            } else {
                nx8_model_t model = (nx8_model_t)settings_load_model();
                const nx8_prog_desc_t *d = nx8_prog_describe(model, loc.location);

                out("location %u  %s\r\n", loc.location, d ? d->name : "(not in the manual)");
                out("  %s, %d segment%s\r\n",
                    loc.type == NX8_PROG_NUMERIC ? "numerical" : "feature bits",
                    loc.segments, loc.segments == 1 ? "" : "s");

                /*
                 * The panel states each location's shape in its descriptor
                 * byte, so the table can be checked against the panel rather
                 * than trusted. A disagreement almost always means the wrong
                 * panel family is selected, which would mislabel every location
                 * and misdirect every write.
                 */
                if (d && (d->segments != loc.segments || d->type != loc.type)) {
                    out("  WARNING: the %s manual says %d segment%s of %s.\r\n",
                        nx8_model_name(model), d->segments, d->segments == 1 ? "" : "s",
                        d->type == 2 ? "numerical data" : "feature bits");
                    out("  The panel disagrees. Usually that means the wrong panel\r\n"
                        "  family is selected -- check 'model' -- but the manuals are\r\n"
                        "  not always right either: this panel reports location 42 as\r\n"
                        "  feature bits where its manual calls it numerical.\r\n");
                }

                for (int i = 0; i < loc.segments; i++) {
                    if (loc.type == NX8_PROG_NUMERIC) {
                        out("  segment %-2d = %3u\r\n", i + 1, loc.data[i]);
                    } else {
                        out("  segment %d = 0x%02x\r\n", i + 1, loc.data[i]);
                        for (int b = 0; b < 8; b++) {
                            const char *what =
                                nx8_prog_bit_name(model, loc.location, i + 1, b + 1);
                            bool on = (loc.data[i] & (1 << b)) != 0;
                            /* Undocumented bits are still worth showing when
                             * set: an unexpected one is a finding, not noise. */
                            if (!what && !on) continue;
                            out("      %d %-3s %s\r\n", b + 1, on ? "ON" : "off",
                                what ? what : "(not in the manual)");
                        }
                    }
                }
                out("  tail (locations after this one):");
                for (int i = loc.segments; i < NX8_PROG_WINDOW; i++) out(" %02x", loc.data[i]);
                out("\r\n");
            }
        } else {
            int n = atoi(argv[2]);
            int seg = argc > 3 ? atoi(argv[3]) : 0;
            int val = argc > 4 ? atoi(argv[4]) : -1;

            if (argc < 5 || val < 0 || val > 255 || seg < 1) {
                out("usage: prog set <location> <segment> <value>\r\n");
            } else if (n < 0 || n > UINT8_MAX) {
                out("location must be 0-255\r\n");
            } else if (nx8_prog_location_locked((nx8_model_t)settings_load_model(), (uint8_t)n)) {
                out("refusing: location %d holds the installer code or its authorisation.\r\n", n);
            } else {
                esp_err_t err = nx8_prog_set(0, (uint8_t)n, seg - 1, (uint8_t)val);
                out(err == ESP_OK ? "location %u segment %d = %u, verified\r\n"
                                  : "write failed: location %u segment %d (%s)\r\n",
                    n, seg, err == ESP_OK ? (unsigned)val : 0u);
                if (err != ESP_OK) out("  %s\r\n", esp_err_to_name(err));
            }
        }
    } else if (!strcmp(cmd, "model")) {
        nx8_model_t model = (nx8_model_t)settings_load_model();
        if (argc < 2) {
            int n;
            nx8_prog_table(model, &n);
            out("panel model %s  (%d documented locations)\r\n",
                nx8_model_name(model), n);
            if (!n) {
                out("This build carries no tables for that family, so locations\r\n"
                    "have no names and settings cannot be reached by name.\r\n"
                    "Reading and writing them by number still works.\r\n");
            }
            out("compiled in:");
            for (int m = 0; m < NX8_MODEL_COUNT; m++) {
                if (nx8_model_available((nx8_model_t)m)) out(" %s", nx8_model_name((nx8_model_t)m));
            }
            out("\r\n");
        } else if (!nx8_model_from_string(argv[1], &model)) {
            out("unknown model; use nx-6v2, nx-4v2, nx-8v2, nx-4, nx-6, nx-8, nx-8e\r\n"
                "or r128 (Hills Reliance)\r\n");
        } else if (!nx8_model_available(model)) {
            /* Selecting a family whose tables were left out of the build would
             * silently turn every name and range into nothing. */
            out("this build does not carry the %s tables.\r\n"
                "Enable CONFIG_NX8_TABLE_%s and reflash.\r\n",
                nx8_model_name(model), model_option(model));
        } else if (!settings_save_model((int)model)) {
            out("could not store the panel model\r\n");
        } else {
            out("panel model is now %s\r\n", nx8_model_name(model));
            evlog_add(EVLOG_NET, "panel model set to %s", nx8_model_name(model));
        }
    } else if (!strcmp(cmd, "locations")) {
        nx8_model_t model = (nx8_model_t)settings_load_model();
        int n;
        const nx8_prog_desc_t *t = nx8_prog_table(model, &n);
        const char *filter = argc > 1 ? argv[1] : NULL;
        int shown = 0;

        out("%s programming locations", nx8_model_name(model));
        if (filter) out(" matching \"%s\"", filter);
        out("\r\n");
        for (int i = 0; i < n; i++) {
            if (filter && !strcasestr(t[i].name, filter)) continue;
            out("  %3u  %-2d %-8s %s\r\n", t[i].location, t[i].segments,
                t[i].type == 2 ? "numeric" : "bits", t[i].name);
            shown++;
        }
        out("%d of %d\r\n", shown, n);
    } else if (!strcmp(cmd, "secrets")) {
        if (argc < 2) {
            out("secrets are %s\r\n", nx8_panel_trace_secrets() ? "SHOWN" : "hidden");
        } else {
            bool on = !strcmp(argv[1], "on");
            nx8_panel_set_trace_secrets(on);
            out("bus trace now %s user codes\r\n", on ? "SHOWS" : "hides");
            if (on) evlog_add(EVLOG_NET, "trace secrets revealed from console");
        }
    } else if (!strcmp(cmd, "wifi")) {
        if (argc < 2) {
            out("usage: wifi <ssid> <password>\r\n");
        } else if (!settings_save_wifi(argv[1], argc > 2 ? argv[2] : "")) {
            out("could not store credentials\r\n");
        } else {
            out("stored; reconnecting to %s\r\n", argv[1]);
            evlog_add(EVLOG_NET, "wifi set from console");
            wifi_connect(NULL);
        }
    } else if (!strcmp(cmd, "mqtt")) {
        if (argc < 2) {
            out("usage: mqtt <uri> [user] [password]\r\n");
        } else if (!settings_save_mqtt(argv[1], argc > 2 ? argv[2] : "", argc > 3 ? argv[3] : "")) {
            out("could not store broker settings\r\n");
        } else {
            ha_mqtt_config_t cfg;
            ha_mqtt_default_config(&cfg);
            settings_load_mqtt(cfg.uri, cfg.username, cfg.password);
            out("stored; reconnecting to %s\r\n", cfg.uri);
            evlog_add(EVLOG_NET, "broker set from console");
            ha_mqtt_apply_config(&cfg);
        }
    } else if (!strcmp(cmd, "tz")) {
        if (argc < 2) {
            out("usage: tz <posix string>, e.g. EST5EDT,M3.2.0,M11.1.0\r\n");
        } else if (timesync_set_timezone(argv[1]) != ESP_OK) {
            out("could not set timezone\r\n");
        } else {
            char now[48];
            timesync_now_string(now, sizeof(now));
            out("timezone %s -> %s\r\n", timesync_timezone(), now);
        }
    } else if (!strcmp(cmd, "update")) {
        if (argc < 2) {
            out("usage: update <url>\r\n");
        } else {
            esp_err_t err = ota_start(argv[1]);
            out("update %s\r\n", err == ESP_OK ? "started" : esp_err_to_name(err));
        }
    } else if (!strcmp(cmd, "reboot")) {
        out("restarting\r\n");
        evlog_add(EVLOG_NET, "reboot from console");
        vTaskDelay(pdMS_TO_TICKS(200));
        esp_restart();
    } else {
        out("unknown command '%s'; try help\r\n", cmd);
    }
}

static void serve_client(void) {
    char line[NETCLI_LINE_MAX];
    size_t len = 0;
    session_t ses = {.category = -1};

    cmd_help(false);
    prompt(&ses);

    while (!ses.quit && s_running) {
        char buf[64];
        int n = recv(s_client_fd, buf, sizeof(buf), 0);

        if (n == 0) break; /* client hung up */
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break; /* idle timeout */
            break;
        }

        for (int i = 0; i < n && !ses.quit; i++) {
            char c = buf[i];
            if (c == '\r') continue;
            if (c == '\n') {
                line[len] = '\0';
                handle_line(line, &ses);
                len = 0;
                if (!ses.quit) prompt(&ses);
            } else if (len < sizeof(line) - 1) {
                line[len++] = c;
            }
        }
    }
}

static void netcli_task(void *arg) {
    while (s_running) {
        struct sockaddr_in peer;
        socklen_t peer_len = sizeof(peer);

        int fd = accept(s_listen_fd, (struct sockaddr *)&peer, &peer_len);
        if (fd < 0) {
            if (!s_running) break;
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }

        struct timeval timeout = {.tv_sec = IDLE_TIMEOUT_S};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));

        char addr[16];
        inet_ntoa_r(peer.sin_addr, addr, sizeof(addr));
        ESP_LOGI(TAG, "console session from %s", addr);

        s_client_fd = fd;
        serve_client();
        s_client_fd = -1;

        /* Revealing codes is a deliberate, supervised act. It does not outlive
         * the session that asked for it. */
        nx8_panel_set_trace_secrets(false);

        shutdown(fd, SHUT_RDWR);
        close(fd);
        ESP_LOGI(TAG, "console session ended");
    }

    if (s_listen_fd >= 0) {
        close(s_listen_fd);
        s_listen_fd = -1;
    }
    vTaskDelete(NULL);
}

esp_err_t netcli_start(uint16_t port) {
    if (s_running) return ESP_ERR_INVALID_STATE;

    s_listen_fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s_listen_fd < 0) return ESP_FAIL;

    int reuse = 1;
    setsockopt(s_listen_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port = htons(port),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(s_listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 ||
        listen(s_listen_fd, BACKLOG) < 0) {
        ESP_LOGE(TAG, "could not listen on %u: errno %d", port, errno);
        close(s_listen_fd);
        s_listen_fd = -1;
        return ESP_FAIL;
    }

    s_port = port;
    s_running = true;
    if (xTaskCreate(netcli_task, "netcli", 5120, NULL, 3, NULL) != pdPASS) {
        s_running = false;
        close(s_listen_fd);
        s_listen_fd = -1;
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "console listening on port %u", port);
    return ESP_OK;
}

esp_err_t netcli_stop(void) {
    s_running = false;
    if (s_client_fd >= 0) shutdown(s_client_fd, SHUT_RDWR);
    if (s_listen_fd >= 0) shutdown(s_listen_fd, SHUT_RDWR);
    return ESP_OK;
}

bool netcli_client_connected(void) { return s_client_fd >= 0; }

uint16_t netcli_port(void) { return s_running ? s_port : 0; }
