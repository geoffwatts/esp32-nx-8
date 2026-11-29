# Repository Guidelines

## Project Structure & Modules
- `main/`: entrypoint (`app_main`) wires HAL bring-up, LVGL registration, the keypad bus, navigation, and service startup.
- `components/hal_common` provides shared HAL glue; board-specific hal lives in `components/hal_board_*` alongside `sdkconfig.defaults` used by PlatformIO `board_build.cmake_extra_args`. NX-8 bus pins and the keypad address live in each board's `include/hardware.h`. Set the zone count with `CONFIG_NX8_ZONE_COUNT`.
- Alarm modules: `components/nx8_bus` (RMT 9-bit bus driver), `components/nx8_panel` (protocol, arming handshake, status model), `components/ha_mqtt` (Home Assistant discovery over MQTT).
- Remote access: `components/netcli` (TCP maintenance console). It must never expose arming, disarming, or the alarm code -- control belongs on the broker-authenticated MQTT path. Settings commands require a password that is only settable from the touchscreen.
- Diagnostics: `components/diag` (in-RAM log ring, high rate), `components/evlog` (flash event log, low rate), `components/ota` (updates). Bus traffic goes to RAM and events go to flash -- never the other way round, or the flash wears out in about a year.
- Partition tables are per-board (`partitions_ota_4mb.csv`, `partitions_ota_16mb.csv`); changing them means a full erase, so batch any such change.
- Application modules: `components/ui` (LVGL screens + `ui_nav` router), `components/wifi`, `components/storage`; public headers sit in each module's `include/` subdir.
- `docs/PROTOCOL.md` is the bus reference: message shapes, byte layouts, and crucially which parts are verified against real hardware versus inferred from the NX-584 serial spec. Update it when a capture confirms or disproves something.
- `docs/reference/` holds the vendored schematic and enrolment notes from the upstream ESP8266 project (Apache 2.0). The upstream repository is no longer needed to work on this one.
- `include/` for project-wide headers, `lib/` or `managed_components/` for vendor deps, and `test/` for PlatformIO-based tests.

## Build, Flash, Monitor
- `pio run -e hosyond_esp32_2_8` (or `hosyond_esp32_s3_2_8`): compile for the selected board.
- `pio run -t upload -e <env>`: flash the built firmware.
- `pio device monitor -b 115200`: attach to the serial console; match `monitor_speed` if changed.
- `pio run -t clean`: clear build outputs when switching boards or troubleshooting cache issues.

## Coding Style & Naming
- C with ESP-IDF/LVGL: 4-space indent, braces on the same line, prefer `static` for internal helpers.
- Use snake_case for functions/vars (`wifi_manager_connect_saved`), MACRO_UPPER for constants, and stable log tags (e.g., `static const char *TAG`).
- Prefix public APIs with the module (`hal_`, `ui_`, `wifi_`, `settings_`, `nx8_`, `ha_`) and place headers in `components/<module>/include`.
- Favor `ESP_ERROR_CHECK`, return `esp_err_t` for failures, and keep LVGL calls on the LVGL task/port where applicable. `ui_nav` takes `lvgl_port_lock()` for you; anything else touching widgets from another task must take it too.
- Never block the `nx8_rx`/`nx8_tx` tasks on the network or the LVGL lock: an unanswered supervision poll trips the panel's service LED. Status observers run on `nx8_notify` for exactly this reason.
- Screens are plain `ui_screen_t` structs: `create`/`destroy`, optional `on_status` (panel state changed) and `on_tick` (~1 Hz, for anything that changes without the panel changing -- link state, counters, timeouts). `ui_nav` owns the single tick timer; never create a per-screen one.
- Navigation keeps a shallow history: use `ui_nav_back()` for Back rather than naming a destination, mark flow steps `transient` so Back never lands on them, and use `ui_nav_restart_wifi_setup()` for a flow restart rather than a drill-down.
- Every screen needs a way out. A spinner with no cancel and no timeout is indistinguishable from a hang.
- LVGL is built with `CONFIG_LV_OS_NONE`, so it does no locking of its own. Anything touching LVGL from another task must hold `lvgl_port_lock()` -- including `lv_async_call`, which allocates. Use `ui_nav_post()` rather than calling it directly.
- When adding a bus behaviour, add a counter to `nx8_panel_diag_t` or `nx8_bus_stats_t` and a trace annotation. A failure that only shows up as "nothing happened" costs hours on real hardware.

## Testing Guidelines
- `pio test -e native` runs the host tests. No panel, no bus, no ESP32, no downloads -- it uses the Unity that ships with ESP-IDF. Run it before and after touching anything in `nx8_logic.c`, `nx8_decode.c` or `nx8_crc.c`.
- Those three files are deliberately free of ESP-IDF headers. Keep them that way: pure protocol logic belongs there, and anything needing FreeRTOS, the RMT driver or logging belongs in `nx8_panel.c` / `nx8_bus.c`.
- **`nx8_decide_send()` is safety-critical.** The disarm message is "code + off", so emitting one to an already-disarmed panel *arms* it. Never change that function without a test covering the case.
- New protocol behaviour should arrive as a pure function plus a test, not as another branch inside a task that only runs on hardware.

## Commit & Pull Request Guidelines
- Commits: short, imperative subjects with optional scope (`HAL:`, `Components:`) as seen in history.
- PRs: include the target board/env, summary of changes, reproduction/flash steps, and links to issues. Attach serial logs or UI screenshots for user-facing changes and note which tests ran.

## Configuration & Security Notes
- Board defaults live in `components/hal_board_*/sdkconfig.defaults`; avoid cross-polluting settings between boards. The two boards do not share warning flags -- build both before pushing.
- NVS stores Wi-Fi credentials, the MQTT broker settings and the NetworX user code via `storage/settings`; never hardcode secrets and document any new stored keys in the settings API and UI flows.
- Anything that can leave the device -- logs, traces, MQTT payloads, console output -- must not carry user code material. The pin-return message (`0x70`) is redacted in traces for this reason.
- The alarm code is stored unencrypted. Treat it as low-privilege by convention (see README) and never log it.
