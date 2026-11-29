# esp32-nx-8

Turns an ESP32 touchscreen into a keypad for a NetworX (Caddx / Interlogix)
NX-4 / NX-6 / NX-8 alarm panel, and exports the panel to Home Assistant over
MQTT.

The device enrols on the panel's keypad bus as an ordinary keypad, so it sees
arming state and zone trips the same way a wall keypad does, and can arm and
disarm by emulating button presses. Nothing is required on the panel beyond
enrolling the new keypad.

This is an ESP-IDF port of HomeAccessoryKid's
[NX-8-alarm](https://github.com/HomeACcessoryKid/NX-8-alarm) firmware, which
runs on an ESP8266 and exports over HomeKit. The bus protocol handling started
as a direct port; the transport and the UI are new.

You do not need that repository to work on this one. What the port learned from
it is written up in **[docs/PROTOCOL.md](docs/PROTOCOL.md)**, which also records
which parts have been confirmed against a live panel and which are still
inference — a distinction the original never made. The schematic and enrolment
notes are vendored under [`docs/reference/`](docs/reference/NOTICE.md).

## Hardware

Two boards are supported. `hosyond_esp32_s3_2_8` is the primary target.

| | ESP32-S3 2.8" | ESP32 2.8" ("CYD", ESP32-2432S028R) |
|---|---|---|
| env | `hosyond_esp32_s3_2_8` | `hosyond_esp32_2_8` |
| bus RX | GPIO3 | GPIO35 (input only, header P3) |
| bus TX | GPIO2 | GPIO22 (header CN1) |

Pins are defined in `components/hal_board_*/include/hardware.h` alongside the
keypad address and zone count.

### Bus interface

The data line is open collector: it idles at the bus rail (~13.6 V) through a
pull-up in the panel, and whichever device is talking pulls it low. Anything
that can sink the line and otherwise leave it alone will do.

**BSS138 level shifter (default).** One channel of the usual bidirectional
MOSFET shifter is already an open-drain buffer in both directions, which is
exactly what the bus wants:

```
LV  side                          HV side
  GND -> ESP32 GND                  GND -> panel COM
  LV  -> ESP32 3.3V                 HV  -> panel POS  (~13.6 V)
  LV1 -> NX8_BUS_RX *and*           HV1 -> panel DATA
         NX8_BUS_TX
```

The two GND pins are one net on every BSS138 breakout I know of, which is what
bonds the ESP32's ground to the panel's. Check continuity between them before
relying on it — without that bond nothing on the bus is referenced correctly.
Leave the unused HV2-HV4 / LV2-LV4 channels unconnected.

Releasing LV lets the panel's pull-up take the line high; pulling LV low sinks
it. One channel therefore handles transmit and receive, and both ESP pins go to
the same LV node. The TX pin is configured **open drain** — driving it high
would forward-bias the MOSFET's body diode straight into the bus.

Notes for this wiring:

- LV must be tied to 3.3 V. It is the gate reference, not just a pull-up rail.
- The module's 10k HV pull-up ends up across the data line. That is an extra
  1.4 mA for whoever is pulling low — fine on a normal bus, but lift that
  resistor if you are already loading a long run with several keypads.
- A 1k resistor in series with each ESP pin is cheap insurance: if the MOSFET
  ever fails drain-to-source, it limits the bus rail into the pin's clamp diode
  to something survivable. At 4000 baud it costs nothing.

**4512 bus driver.** HomeAccessoryKid's original schematic
(`docs/reference/NX8-to-ESP8266-schema.png`): a 4512 at a fixed address with its
address pin grounded, inhibit (15) driven from the TX pin through a 180k base
resistor into an NPN with a 10k collector to the 12 V bus, and Z-output (14) on
the data line — so a **high** on the TX pin pulls the bus low. RX comes from a
33k/10k divider. To use it, set in `hardware.h`:

```c
#define NX8_BUS_TX_OPEN_DRAIN (false)
#define NX8_BUS_TX_INVERTED   (true)
```

**Receive only** works with just the 33k/10k divider: you get state and zones,
but arming and disarming are unavailable, and the panel will flag a missing
module once enrolled.

### Enrolling on the panel

The firmware is completely passive until it is enrolled: the send task has
nothing to ask for at boot, and it only answers messages addressed to
`NX8_KEYPAD_ADDR`, which the panel will not send until enrolment. So it is safe
to wire it in and watch first.

1. Turn on **Settings -> Diagnostics & log -> Trace bus traffic**, or call
   `nx8_panel_set_trace(true)`. Every message on the bus is then logged at INFO
   in the reference firmware's format:

   ```
      49      7637: 1c0 10 d0 91  (keypad c0)
      12      7649: 108 44 00 4c a0
      52     11989: 1c8 10 d8 a1  (keypad c8)
      33     12022: 100 18 00 ...  partition
   ```

   Columns are the gap since the previous message in ms, uptime in ms, then the
   symbols. The first prints as three hex digits because its ninth bit marks the
   start of a message; its low byte is the destination address.

   The device does this survey itself on a fresh install, so step 2 is only
   needed if you want to check its reasoning. It listens silently for 60 s,
   works out which addresses are in use, picks a free one, and stores it. The
   console's `status` shows the chosen address.

2. **Note which addresses the panel polls.** Above, `c0` and `c8` are taken, so
   the next free slot is `d0`. Addresses go up in steps of 8. Set
   `NX8_KEYPAD_ADDR` in `hardware.h` to a free one — the default is `0xd8`.
   An address collision produces no error of any kind; two keypads simply answer
   the same poll. This log is the only way to check.

3. Enter and exit the panel's program mode. Enrolment takes about 12 seconds,
   during which the panel pings every address and records what answers. You
   should then see `POLL for us` lines with an `acked in N ms` annotation.

4. **Check that acknowledgement time.** It is the number that decides whether
   enrolment holds — see "Receive latency" below. If the Service LED lights or
   the keypads sound, that is the panel deciding this keypad is missing.

### How the address is chosen

Three states are distinguishable from the traffic alone:

| Seen on the bus | Meaning |
|---|---|
| polled, and something answers | a live keypad — **taken** |
| polled, never answered | enrolled but missing — **orphaned** |
| never polled | **free** |

A single poll never counts as occupancy, because during enrolment the panel
probes every address in turn and that would make the whole bus look full.

An orphaned address matching our own is reclaimed: after a settings wipe that
is us, and drifting elsewhere would leave a phantom keypad in permanent trouble.
Somebody else's orphaned address is left alone — claiming it would answer the
panel's supervision and hide a real fault.

The address is stored in NVS, so a rebuild cannot silently move it. If the
panel stops polling us for ten minutes *while still polling other keypads*, the
device re-surveys; a silent bus is treated as the panel being off, which must
never cause a move. At most one automatic re-survey per hour.

**The device cannot enrol itself.** Enrolment is a panel-side action: the
program-mode exit makes the panel probe every address and record who answers.
The device can only be sitting at its chosen address, answering, when you do
that — so let the survey finish before you enrol.

If the device is later unplugged, the panel reports "expander troubled" and may
sound the keypads. Program location 39, option 8 disables that sounder; the
service LED still lights.

### Receive latency

Reception is driven by the RMT peripheral, which only hands decoded symbols up
when the line has been idle for `NX8_RX_IDLE_NS` (4 ms) or its buffer fills. A
supervision poll therefore reaches the parser some milliseconds after its last
stop bit, where the ESP8266 reference decoded byte-by-byte in a GPIO interrupt
and replied in about 1 ms.

Whether that matters depends on how long your panel waits, which is why the
trace reports `acked in N ms`. If those numbers are comfortably inside the gap
between polls, nothing needs doing. If the panel starts reporting the keypad
missing, the fix is to move reception onto the hardware UART, which can deliver
a byte at a time — see the notes in `components/nx8_bus/nx8_bus.c`.

### Diagnostics

**Settings -> Diagnostics & log** shows live counters without a serial cable:

| Counter | What a rising number means |
|---|---|
| CRC failures | Bit time or RX polarity is wrong — the bus is being *heard* but misread |
| Truncated / Resyncs | Messages cut short; framing or timing trouble |
| Polls missed | Supervision polls we failed to answer — the panel will flag the keypad |
| Framing errors, Queue overruns | Low-level decode trouble in `nx8_bus` |
| TX timeouts, RX restarts | The transmit path stalled, or reception had to be recovered |

A quiet bus and a misread bus look identical without these: both simply produce
no state changes.

Recent log output is kept in a RAM ring (`CONFIG_NX8_LOG_RING_BYTES`, 8 KB by
default), readable from **Log** on the same screen.

The bus trace redacts the pin-return message (type `0x70`), which carries user
code material for codes entered on the physical keypads as well as this one.
`nx8_panel_set_trace_secrets(true)` shows it in the clear -- only worth doing
for protocol work on a bus you are watching directly, never with the console
reachable.

**Events** is the other half: arming, alarms, bus silence, network changes,
restarts and crashes go to the `evlog` flash partition and survive a power cut.
That split is deliberate — tracing is a few KB per second and would wear the
flash out in about a year, whereas a few events a day will outlive the
hardware.

## Build and flash

```
pio run -e hosyond_esp32_s3_2_8            # compile
pio run -t upload -e hosyond_esp32_s3_2_8  # flash
pio device monitor -b 115200               # serial console
```

The first flash after the OTA layout landed needs a full erase, because the
partition table moved and NVS with it:

```
pio run -t erase -e hosyond_esp32_s3_2_8
pio run -t upload -e hosyond_esp32_s3_2_8
```

Wi-Fi, broker and alarm code all have to be entered again afterwards.

### Partitions

Two tables, because the boards differ:

| | ESP32 (4 MB) | ESP32-S3 (16 MB) |
|---|---|---|
| table | `partitions_ota_4mb.csv` | `partitions_ota_16mb.csv` |
| app slots | 2 x 1728 KB | 2 x 3 MB |
| core dump | 64 KB | 128 KB |
| event log | 128 KB | 256 KB |

The S3 leaves ~9.5 MB unallocated on purpose, so anything added later does not
move what already exists and force another erase.

### Updating over the air

Publish a firmware URL to the update topic:

```
mosquitto_pub -t 'nx8/<node>/ota/set' -m 'http://192.168.1.5:8000/firmware.bin'
```

Progress appears on `nx8/<node>/ota/state` and as an *Update* sensor in Home
Assistant. Plain `http://` is allowed because the realistic source is a file
server on the same LAN.

The image is written to the inactive slot and the device restarts into it. If
the new firmware fails to reach the point in `app_main` where it marks itself
valid, the bootloader falls back to the previous one on the next boot, so a bad
build cannot strand a wall-mounted device.

### Remote console

The device listens on TCP `CONFIG_NX8_CONSOLE_PORT` (2323 by default) once the
network is up, which is the point of a box that lives in another room:

```
nc nx8-ip-address 2323
```

Diagnostics need no password: `status`, `stats`, `log [n]`, `events [n]` and
`trace on|off`. Changing configuration -- `wifi`, `mqtt`, `update`, `reboot` --
needs `login <password>` first, and that password is set on the touchscreen
under **Settings -> Remote console**. It cannot be set over the network.

**Arming, disarming and the alarm code are not reachable from this interface at
any privilege level, by design.** The link is plaintext on the local network,
and a second remote way to disarm -- weaker than the broker-authenticated MQTT
path that already exists -- is not a good trade. Use Home Assistant for control.

The password gate exists because rewriting the broker address would redirect
the alarm's whole Home Assistant integration. Treat it as a barrier against
casual access and mistakes, not against someone who can sniff your LAN.

### After a crash

`esp_reset_reason()` and any core dump are recorded at start-up: on screen under
Diagnostics, in the event log, and in the serial log. To decode a dump against
the build that produced it:

```
espcoredump.py -p /dev/ttyUSB0 info_corefile .pio/build/<env>/firmware.elf
```

Keep the matching `firmware.elf` -- a dump is not much use without it.

## First run

The touchscreen walks through setup:

1. **Wi-Fi** — pick a network and enter the password.
2. **Broker** — the MQTT broker URI (`mqtt://host:1883`) and optional
   credentials.
3. **Alarm code** — a four or six digit NetworX user code.

The keypad bus starts before the network, so the panel keeps working — and
keeps answering supervision polls — with no Wi-Fi and no broker configured.

### Hills Reliance programming

Enable `CONFIG_NX8_TABLE_R128` in the **NX-8 panel** menu and select
`model r128` in the authenticated console. Use this model with the Hills
Reliance 8/12/128, sold as `NX-8-v2-HILLS`. The programming browser and
console then use the Hills Feature numbers and setting names. Features 1
and 2 hold the installer code and its authorisation and are write-protected.

### R128 panel history

With the R128 model selected, log in to the console and run
`panel-events [n]`. It requests the newest records from the panel, up to
30 at a time with a default of 10. Dates and times come from the panel.
The `events` command shows this keypad's own flash log.

The history request and reply were captured on a TouchNav. Acceptance
from this firmware's enrolled keypad address still needs a live panel
check. See [the bus protocol](docs/PROTOCOL.md#r128-panel-history) for
the capture details.

### Hills Reliance arming

On the tested Reliance 128, the legacy Stay button armed Away. The
`r128` model disables that path and omits Home Assistant's Stay control by
default. The Away button still works without a PIN. A `DISARM` command
carries no PIN over MQTT and uses the stored PIN on the keypad bus.

Build with `CONFIG_NX8_R128_EXPERIMENTAL_STAY` only to evaluate the
Area 1 Partial command on an enrolled keypad. Check the final panel state
after the exit delay. The event log distinguishes a Stay result, Away
result, cancellation and timeout. See [the keypad bus notes](docs/PROTOCOL.md#hills-reliance-128-arming).

### About the stored code

The NetworX bus requires the user code inside the disarm message, so a code has
to be stored for either the touchscreen or Home Assistant to disarm. It lives in
plain NVS: anyone who can read the flash can read it. **Give this device its own
low-privilege user code on the panel rather than the master code**, so it can be
changed or revoked without touching anything else. Arming needs no code.

Settings → Alarm code → Forget clears it. Arming still works; disarming then has
to happen at a physical keypad.

## Home Assistant

Entities are created automatically through MQTT discovery — no YAML. Under one
device named *NX-8 Alarm*:

| Entity | Notes |
|---|---|
| `alarm_control_panel` | `armed_home`, `armed_away`, `arming`, `pending`, `triggered`, `disarmed`. Accepts `ARM_HOME`, `ARM_AWAY`, `DISARM`. Raw panel flags are exposed as attributes. |
| `binary_sensor` × zones | One per zone, device class `motion` |
| `binary_sensor` Ready to Arm | |
| `binary_sensor` Fire | device class `smoke` |
| `binary_sensor` Tamper | device class `tamper` |
| `binary_sensor` Keypad Bus | device class `connectivity`; off when the panel goes quiet |
| `sensor` Last User | user number of the last person to operate the panel |

Topics live under `nx8/<node_id>/`, where `node_id` defaults to `nx8_<last 3
MAC bytes>`. A retained last will on `nx8/<node_id>/status` marks everything
unavailable if the device drops off the network.

### Checking it is getting through

Settings shows an **MQTT msgs** row: messages the client accepted, and messages
it refused. A refusal is not retried -- only changed values are published, so a
dropped message leaves that entity stale until it next changes -- and each one
also logs a warning naming the topic.

For a topic-by-topic trace, raise this one component at runtime:

```c
esp_log_level_set("ha_mqtt", ESP_LOG_DEBUG);
```

The debug lines are compiled into `ha_mqtt.c` alone (via `LOG_LOCAL_LEVEL`), so
this needs no change to `CONFIG_LOG_MAXIMUM_LEVEL` and costs nothing when off.

State reaches the broker through the client's outbox rather than a blocking
publish, which keeps network I/O off the tasks that answer the panel's
supervision polls. The outbox drains one message per iteration of the MQTT
client loop, so a burst -- a state change plus its attribute blob -- can trail
the on-screen update by a moment.

The panel reports a zone *trip*, not how long the zone stayed open, so a
triggered zone is held on for `zone_hold_ms` (60 s by default) and each fresh
report extends it. Change it via `NX8_PANEL_DEFAULT_CONFIG` in
`components/nx8_panel/include/nx8_panel/nx8_panel.h`.

## Tests

```
pio test -e native
```

Runs on your machine: no panel, no bus, no ESP32, and nothing downloaded (it
uses the Unity that ships with ESP-IDF). Covers the parts of the protocol that
are pure logic:

- `nx8_crc.c` — the checksum, against frames from the capture in the NX6v2 notes
- `nx8_decode.c` — the frame decoder, fed synthetic runs: merged bits, inverted
  wiring, skewed timing, framing errors, resynchronisation
- `nx8_logic.c` — the partition byte layout, and the arming decision

That last one is why this exists. The disarm message is "code + off", so
sending it to a panel that is *already* disarmed arms it instead. There is a
test asserting a disarm can never be emitted in that state, and it stays
asserted no matter how the surrounding task is rewritten.

These three files are deliberately free of ESP-IDF headers so they can be built
for a host. Keep protocol logic in them and hardware concerns out.

## Documentation

| | |
|---|---|
| [`docs/PROTOCOL.md`](docs/PROTOCOL.md) | The keypad bus: framing, addresses, message shapes, byte layouts, and what is verified versus inferred |
| [`docs/reference/`](docs/reference/NOTICE.md) | Vendored schematic and enrolment notes from the upstream ESP8266 project |

## Layout

| Component | |
|---|---|
| `nx8_bus` | RMT-based 9-bit half-duplex bus driver, 4000 baud |
| `nx8_bus/nx8_decode.c`, `nx8_crc.c` | Frame decoder and checksum; host-testable |
| `nx8_panel` | Message parsing, arming handshake, status model |
| `nx8_panel/nx8_logic.c` | Byte layouts and the arming decision; host-testable |
| `diag`, `evlog`, `ota`, `netcli` | Log ring, event log, updates, remote console |
| `ha_mqtt` | MQTT discovery, state publishing, command handling |
| `ui` | LVGL screens and the screen router |
| `wifi`, `storage` | Association and NVS-backed settings |
| `hal_api`, `hal_common`, `hal_board_*` | Display and touch bring-up |

## Deviations from the reference firmware

- **Timing.** The ESP8266 original bit-bangs the bus from a GPIO interrupt.
  Here the RMT peripheral generates and captures the waveform, so Wi-Fi and
  LVGL interrupt load cannot skew it.
- **Disarming while not ready.** The original only transmits while the panel
  reports "ready to arm", which also blocks disarming whenever a zone is open —
  including during the entry delay, when a remote disarm is most useful.
  Arming still requires it. Set `NX8_REQUIRE_READY_TO_DISARM` to 1 in
  `components/nx8_panel/nx8_panel.c` to restore the original behaviour.
- **Resynchronisation.** A message that ends early no longer eats into the next
  one; a symbol with the ninth bit set always restarts the parser.
- **Six-digit codes.** Packed into the spare trailing byte of the disarm
  message. This is inferred from the message layout and has not been verified
  against a panel configured for six-digit codes. Four-digit codes are what the
  original supported and what is known to work.
- **Zones beyond the first eight.** The status message carries six payload
  bytes, and zones are read as a bitmap across them. Only the first byte is
  confirmed against hardware; raise `NX8_ZONE_COUNT` at your own risk.
