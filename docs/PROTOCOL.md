# The NetworX keypad bus

What this project knows about the bus a NetworX NX-4/NX-6/NX-8 panel uses to
talk to its keypads. It supersedes reading the upstream ESP8266 firmware, and
adds something upstream never had: a note on **which parts have actually been
confirmed against a live panel** and which are inference.

Everything marked *verified* was observed on a real NX-6v2 with one physical
keypad, using this firmware's own bus trace.

---

## Electrical

A single bidirectional data line, idling at the bus rail (~13.6 V) through a
pull-up in the panel. Devices pull it low; nobody drives it high. Any interface
that can sink the line and otherwise leave it alone works — this project
defaults to one channel of a BSS138 level shifter, upstream used a 4512 driver
with an NPN (schematic in `reference/NX8-to-ESP8266-schema.png`).

## Framing — verified

4000 baud, 250 µs per bit. Each symbol is:

```
start bit (low) │ 9 data bits, least significant first │ stop bit (high)
```

Nine data bits, not eight. **The ninth bit marks the first symbol of a
message**; every following symbol in that message has it clear. That is how a
receiver finds message boundaries — there is no inter-message framing beyond it.

The first symbol's low eight bits are the **destination address**.

### Bit 7 of the type byte — verified

The second symbol is the message type. **Bit 7 set means one extra header byte
follows before the payload**, so one logical message has two encodings on the
wire:

| Form | Bytes | Fletcher-16 |
|---|---|---|
| Long | `08 d1 c0 04 01` | valid |
| Short | `08 51 04 01` | valid |

Both were captured from the same keypad pressing the same key (Cancel) four
seconds apart, and both check out. A third case confirms it: the `0x96`
heartbeat below validates only when read as type `0x16` with one extra header
byte.

A receiver must mask bit 7 before dispatching on the type, and shift the payload
along by one when it was set. Dispatching on the raw byte silently drops every
long-form message — which stays invisible until the panel polls *this* device
that way and gets no answer, lighting its service LED for no discoverable
reason.

In keypress messages that extra byte is the sending keypad's address. In the
`0x96` heartbeat it is `0x08`, the panel's own. So "source address" is the
likely reading but not a confirmed one; it does not affect decoding, because the
byte is skipped either way.

## Addresses — verified

| Address | Meaning |
|---|---|
| `0x00`–`0x07` | The panel broadcasting status. It cycles through all eight. |
| `0x08` | The panel itself, as a destination. Keypads send here. |
| `0xc0`–`0xf8`, step 8 | Keypads. Eight slots. |

## Checksum — verified

Fletcher-16 over the message bytes excluding the checksum, appended **low byte
first**. Confirmed against captured traffic:

```
c0 10        -> d0 91
08 44 00     -> 4c a0
```

Position-dependent, so it catches transposed bytes — which a plain sum would
not. Covered by host tests in `test/test_protocol/test_crc.c`.

## Supervision — verified

The panel polls each enrolled keypad in turn:

```
1c0 10 d0 91          panel -> keypad c0: "are you there?"
108 44 00 4c a0       keypad -> panel: "yes"
```

Observed cadence on an NX-6v2 is **one poll per keypad roughly every 1.45
seconds**. A keypad that stops answering is reported as *expander troubled* and
lights the Service LED.

Note what this makes visible: an address that is **polled and answered** holds a
live keypad; **polled and never answered** is enrolled but missing; **never
polled** is free. That is the whole basis of this firmware's address survey.

## Enrolment

Panel-side, and it cannot be initiated by a keypad. Enter and exit the panel's
Program Mode; on exit the panel spends about 12 seconds probing **every**
address and recording who answers. See
`reference/NX6v2_Compatibility_and_Lessons_Learned.md`.

Consequence for anything that surveys the bus: during that window every address
is polled once, so a single poll must never be read as "occupied".

## Messages from the panel

Addressed to `0x00`–`0x07`. Total length includes the two checksum bytes.

| Type | Length | Meaning | Status |
|---|---|---|---|
| `0x18` | 12 | Partition status | verified |
| `0x04` | 8 | Zone status — which zones are tripped | verified (first byte) |
| `0x07` | 8 | Bypassed zones | verified (first byte) |
| `0x01` | 14 | Unknown | length verified |
| `0x00`, `0x02`, `0x03`, `0x05`, `0x06`, `0x08`–`0x0d` | 8 | Unknown | length verified |

`0x0d` is absent from the upstream firmware but appears on a live NX-6v2 with
the same 8-byte shape.

### Partition status (`0x18`)

```
byte 0  destination address
byte 1  0x18
byte 2  partition number, 0-7
byte 3  flags 1
byte 4  flags 2
byte 5  flags 3
byte 6  flags 4
byte 7  last user number
byte 8  flags 5
byte 9  flags 6
byte 10-11  checksum
```

The panel emits one of these per partition, cycling. On a single-partition
system only partition 0 carries meaningful data.

| Field | Bit | Meaning | Status |
|---|---|---|---|
| flags 1 | 6 | Armed | **verified** |
| flags 2 | 0 | Alarm | **verified** |
| flags 3 | 2 | Stay / entryguard | **verified** |
| flags 5 | 2 | Ready to arm | **verified** |
| flags 5 | 4, 7 | Code accepted / tone — panel mid-transition | **verified** |
| byte 7 | — | Last user number | **verified** — matched a disarm by user 2 at a physical keypad |
| flags 1 | 1, 7 | Fire, instant | inferred from NX-584 |
| flags 2 | 1, 3, 4 | Siren, alarm memory, tamper | inferred |
| flags 3 | 3, 4, 6, 7 | Chime, entry delay, exit delay ×2 | inferred |
| flags 5 | 0 | Zone bypassed | inferred |

The inferred rows come from the NX-584 *serial* protocol specification, mapped
onto the *keypad bus*. The two are related but not identical, so treat anything
in that group as a hypothesis until a capture confirms it.

**Why the transition bits matter.** While flags 5 bits 4 or 7 are set the panel
is mid-change and its armed bit cannot be trusted. Acting on it during that
window makes a command bounce back to the state it just left.

### Zone status (`0x04`) and bypass (`0x07`)

Six payload bytes, read as a bitmap: byte 2 bit 0 is zone 1.

Only bits 0–5 of byte 2 are confirmed — that is all the upstream firmware ever
read. Bytes 3 onward are assumed to continue the bitmap, which would give 48
zones, but nothing has verified it. Raise `NX8_ZONE_COUNT` accordingly.

The panel reports a zone *trip*, not how long a zone stayed open, so a reader
has to hold the state itself.

## Messages to a keypad

| Type | Length | Meaning | Status |
|---|---|---|---|
| `0x10` | 4 | Supervision poll | verified |
| `0x40` | 4 | Command acknowledged | from upstream |
| `0x70` | 10 | PIN echo | verified |

### `0x70` — PIN echo, verified

Six payload bytes: `00 <code_1_2> <code_3_4> <code_5_6> 00 00`. The panel
**echoes the code a keypad has just submitted straight back to it**. That is what
makes this the most sensitive message on the bus, and why its payload is redacted
from traces by default.

Captured on a live NX-6v2, where `91 65 00` is the code 195600:

```
08 d0 c0 | 01 01 91 65 00      keypad → panel, go to program, code 195600
c0 70    | 00 91 65 00 00 00   panel → keypad, echoing it back
08 40                          keypad → panel, acknowledged
```

The echo is byte-identical whether the code is accepted or refused: three refused
codes produced three echoes of exactly this shape. It says nothing about the
outcome, only about what was submitted.

**Three message types carry code material: `0x70`, `0xd0` and `0x60`.** `0x70` travels panel →
keypad and `0xd0` keypad → panel, and it is the second that carries the code a
human just typed. This firmware redacts both from traces by default, because
those lines reach a log ring readable over the network console; for `0xd0` it
blanks only the two packed code bytes, leaving the function byte visible, since
that byte distinguishes a disarm from a request to enter programming and is not
a secret. `0x60` carries a window into the panel's configuration memory, and
location 42 in that memory is the go-to-program code, so its eight data bytes are
blanked while the flags, location number and size byte stay readable.
`secrets on` at the console lifts all of it for one session.

## Messages a keypad sends

| Message | Meaning | Status |
|---|---|---|
| `08 44 00` | Poll reply | verified |
| `08 40` | PIN echo acknowledgement | verified (two bytes, not three) |
| `08 96 08 02 00 01 7f` | Heartbeat; long form of type `0x16`, payload `02 00 01 7f`. A real keypad emits one every ~3 s | verified framing, unknown meaning |

### Commands

**A panel accepts these from an address it has never enrolled.** Confirmed on an
NX-6v2: this firmware armed and disarmed a panel while unenrolled, before it had
ever been polled. Enrolment is for *supervision*, as the manual says — it is not
an authorisation step, and nothing about being enrolled gates the command path.

That is worth stating plainly because it is a property of the bus, not of this
firmware: anything that can pull the data line low can arm or disarm the panel,
without registering itself first. Physical access to the bus is equivalent to
knowing a code.

What enrolment *does* change is the reply. The panel acknowledges a command with
`0x40` addressed to a keypad, so an unenrolled device transmits blind: it never
hears the ack, retries, and stops only when the panel's own status shows the
state it asked for. Expect two or three transmissions per command unenrolled,
one when enrolled.

`<addr>` is the sending keypad's own address.

| Action | Bytes |
|---|---|
| Arm away | `08 d1 <addr> 02 01` |
| Arm stay | `08 d1 <addr> 00 01` |
| Disarm | `08 d0 <addr> 00 01 <code_1_2> <code_3_4> 00` |
| Enter programming | `08 d0 <addr> 01 01 <code_1_2> <code_3_4> 00` |

### Digits never appear on the bus — verified

A keypad buffers keystrokes locally and transmits nothing until it has a
complete instruction. Pressing `1 2 3 4 5 6 7 8 9 0` produced exactly seven
messages — `1234`, `2345`, `3456`, `4567`, `5678`, `6789`, `7890` — a sliding
four-digit window, one message per complete code. `*` and `#` produced nothing
at all.

So there is no per-key protocol to emulate and no digit index to discover. A
device drives the panel by sending the same completed instructions a keypad
sends, which this firmware already does.

### `0xd1` — button pressed

Byte 3 is the button index, byte 4 the partition mask.

| Index | Button | Status |
|---|---|---|
| `0x00` | Stay | verified |
| `0x01` | Chime | verified |
| `0x02` | Away / Exit | verified |
| `0x03` | *unknown* | — |
| `0x04` | Cancel | verified |

Away and Exit are one physical key on a NetworX keypad: it arms Away when the
panel is disarmed and leaves programming when the panel is in program mode.
Bypass sends nothing on its own — like the digits, it waits for the zone number
that follows.

The panic buttons were deliberately not mapped. They are two-key holds that fire
the siren immediately, and there is no safe way to probe them on a live panel.

### Hills Reliance 128 arming

On the tested panel, the Freenove received an acknowledgement for the
legacy `0xd1` Stay button at both its original address and `d8`, but the
panel reported Armed Away after the exit delay. Away uses the existing
PIN-free `0xd1` button. Disarm uses the existing `0xd0` PIN submission.

On 2026-11-27 an Area 1 TouchNav sent two `0xd0` Quick Arm requests about
550 ms apart for Partial. The panel entered exit delay after the first,
reported Stay after the second, and settled in Armed Stay as user 98
(Quick Arm). The TouchNav Away test used the initial arm request on its own.
The second request carries the Partial selection. Its frame is:

```
08 d0 c0 02 01 12 82 62 93 26
```

The first three bytes address the panel and identify the TouchNav at
`c0`. Its command uses function `02` and the Area 1 mask `01`, with the
three observed arguments `12 82 62`. The last two bytes are the checksum.
The capture confirms that frame in a TouchNav sequence. Replays from
the ESP32's own address went unacknowledged in earlier experiments,
and no capture shows a standalone Partial request from the ESP32
settling in Stay. The effect of keypad enrolment on this request is open.

For that reason the selected Reliance model disables Stay by default.
The opt-in `CONFIG_NX8_R128_EXPERIMENTAL_STAY` sends only the Partial
selection once, from the configured Area 1 keypad address. It waits six
seconds for arming to start, then allows for the full exit delay after
seeing Arming. Panel status establishes the outcome. An acknowledgement
confirms receipt. A firmware test must show the panel settling in Armed Stay
after exit delay from the enrolled ESP32 and report whether supervision
continues. PIN-free disarm on the Reliance 128 remains unverified.

### `0xd0` — code plus function

Byte 3 is the function, byte 4 the partition mask, bytes 5–6 the packed code.

| Function | Meaning | Status |
|---|---|---|
| `0x00` | Disarm | verified |
| `0x01` | Enter installer programming | verified |

Code digits are packed two per byte, first digit in the low nibble — `91 65`
decodes to `1956`. A six-digit code presumably fills the trailing byte the same
way; that is an inference from the spare byte, not something a six-digit panel
has confirmed.

### Installer programming — verified

`*8` followed by the go-to-program code arrives as the ordinary `0xd0` message
with function `0x01`. There is no separate programming protocol: the manual is
explicit that *"all modules connected to the NX-6V2 are programmed through the
keypad"*, and the bus bears that out.

**The code field is six digits, zero padded.** Three bytes, two digits per byte,
low nibble first, so typing four digits transmits them followed by `00` — a
four-digit entry already covers the six-digit form of the same code. A keypad in
four-digit mode windows the digits four at a time exactly as it does for a user
code, so typing five digits sends two separate attempts rather than one. That is
easy to mistake for a rejected code: an extra keystroke after a correct code
sends a second, wrong one and drops you straight back out.

#### Accepted or refused

The panel answers with `0x70`, and its **first byte is the verdict**:

```
08 d0 c0 | 01 01 91 65 00       keypad → panel, go to program, code 195600
c0 70    | 00 91 65 00 00 00    REFUSED: 0x00, then the code as submitted

08 d0 c0 | 01 01 05 60 00       keypad → panel, go to program, code 500600
c0 70    | ff 05 60 00 08 ff    ACCEPTED: 0xff, then the *stored* record
```

On the tested NX-6V2, an accepted reply contains the stored installer code
and its authorisation from locations 42 and 43. A refusal returns what you
sent with zero authority.

The selected model controls which two locations the firmware protects from
programming writes. On the Hills Reliance these are Features 1 and 2.

### Programming mode is not required — verified

**Location reads and writes need no credential and no mode.** A panel that has
just refused a go-to-program code still serves reads and accepts writes from the
same address, immediately afterwards:

```
08 d0 c8 | 01 01 99 99 00      go to program, code 999900
c0 70    | 00 99 99 00 00 00   REFUSED
08 a0 c8 | 00 27               read location 39
c0 e0 08 | 00 27 00 23 …       answered anyway
```

Writing works the same way. Location 38 was taken 3 → 4 → 3 and read back at
each step, with the panel having refused the code moments before.

This is the sharpest form of the property already recorded for arming: **physical
access to the bus is equivalent to full installer access.** Anything that can
pull the data line low can read and rewrite every setting on the panel —
reporting destinations, zone types, user code locations — without knowing any
code.

Including the go-to-program code itself. Location 42 holds it in the clear, and
reads of it are answered like any other:

```
08 a0 c8 | 00 2a               read location 42
c0 e0 08 | 00 2a 00 05 60 00 … 500600
```

So the installer code is not a secret from anything already on the wire; it only
gates the *keypad*. A device on the bus never needs it.

Practically, that means this firmware sends no "enter programming mode" message
at all. It gained nothing, and inferring programming mode from a read succeeding
— which proves nothing, as the capture above shows — is what led to the exit key
being sent when the panel was not in programming mode. That key is the Away key.

### What a device on this bus can learn about codes — verified

Worth stating precisely, because "can it read the codes" has two answers and the
reassuring one is the less important.

**The go-to-program code: yes, at rest, with no credential.** It lives in
location 42 and reads like any other location, from any address, whether or not
the panel has accepted a code:

```
08 a0 c8 | 00 2a               read location 42
c0 e0 08 | 00 2a 00 05 60 00 … 500600
```

**User codes: not through this protocol.** They are not in the programming
location space at all. The manual programs them through a separate keypad flow
(`*5`, master code, user number, new code), and a read-only sweep of the
undocumented range above the documented locations found nothing code-shaped —
the panel answers valid locations only, and the one undocumented location that
did answer (213) holds bytes whose nibbles exceed 9 and therefore cannot be a
BCD-packed code.

**But every code typed anywhere on the system crosses the bus in clear.** A
keypad sends what was entered as a `0xd0`, and the panel echoes it back as a
`0x70`:

```
08 d0 c0 | 00 01 21 19 00      a user code entered at a keypad: 1291
c0 70    | ff …                the panel's reply
```

So a device on this wire does not need to read codes at rest. It waits. Every
disarm, every arming with a code, every attempt to enter programming hands it
another one, and it never has to transmit anything to collect them.

That is the practical form of the property recorded above. Physical access to
the bus is equivalent to installer access **and** to eventually knowing every
code in use, without a credential and without being enrolled.

It is also why this firmware redacts `0xd0`, `0x70` and `0x60` payloads from
traces by default, and why lifting that (`secrets on`) is scoped to a single
console session.

### Reading and writing a location — verified

One message type carries all of it, `0x60`, with the address deciding direction
and a flags byte deciding intent. `0x20` requests a read.

```
08 a0 c0 | 00 26                                 read location 38 of module 0
c0 e0 08 | 00 26 20 03 23 1e 05 3c 08 00 05      the answer
08 e0 c0 | 20 26 20 04 23 1e 05 3c 08 00 05      write it back as 04
c0 40    | 01                                    accepted
```

| Flags | Meaning |
|---|---|
| `0x00` | read request, and the reply to one |
| `0x20` | write |
| `0x40` | continuation, for locations longer than eight segments |

**Byte three describes the location.** Low nibble is the segment count minus
one; high nibble is the data type, `0` for a feature-selection bitmap and `2`
for numerical. Checked against the manual's own wording for every location read
so far: location 23 returns `0x04` and the manual calls it "five segments of
feature selection data".

Feature-selection segments are a straight bitmap — bit 1 is the feature the
manual numbers 1, and it lights zone LED 1. Confirmed by reading all five
segments of location 23 off the keypad LEDs and matching them byte for byte
against the same location fetched over the bus.

#### The reply is a window, not a location

The panel always returns **eight bytes starting at the location's own data**, so
the tail spills into whatever follows it in memory. Location 38 holds a single
segment, and its reply carries that byte followed by locations 39 and 40:

```
c0 e0 08 | 00 26 20 | 03 | 23 1e 05 3c 08 00 05
                      38   39 ── 40 ───────────
```

That is useful reading — location 24's entry and exit times arrived this way,
in the tail of location 23, without ever being asked for.

It is a hazard when writing. **A write carries the whole window**, so storing
one location rewrites its neighbours with whatever bytes the writer happened to
be holding. Anything that writes must re-read immediately beforehand and send
back the window it just received, modified in place. Writing from a stale copy
silently corrupts adjacent locations — and location 42, four bytes past location
41, is the go-to-program code itself.

#### Verified round trip

Reading back an unchanged write proves nothing: it looks identical to the panel
ignoring the write. Confirmed instead by changing a value and changing it back,
on location 38 (swinger shutdown count, one numerical segment):

```
read → 03     write → 04     read → 04     write → 03     read → 03
```


## R128 panel history

The TouchNav history capture on December 1, 2026 showed 16 indexed reads.
For the newest entry, the panel's periodic `108 96 08 02 00 01 99 43 8b`
reported index `99`, which the TouchNav requested first. These frames
include their checksums.

```text
108 a3 c0 01 99 07 94               request index 99 from keypad C0
1c0 63 01 99 a8 00 88 03 22 15 8f   history reply
108 40 48 50                        keypad acknowledges the reply
```

The reply body contains selector, index, event byte, subject, and three date
bytes. For `88 03 22`, the low five bits of the first date byte give hour 8.
Its high three bits and bit 0 of the second byte form month 12. Bits 1–5 of
the second byte give day 1, and the low six bits of the third give minute 34.
The TouchNav displayed **Open, Area 1, user 1**. Also matched against the
display were First to Open (type 120), Last to Close (type 121), and Clock
Change (type 119). Index `9a` returned the oldest entry displayed, November 10
at 11:30, even though `99` was the newest index. The exact area-bit mapping
and the zero-index rollover are unverified.
The request carries no PIN. An authentication exchange preceded the
TouchNav reads. The firmware uses its configured keypad address and sends
only the indexed read. Acceptance from that address still needs a live
check.

This keypad accepts a checksum-valid reply addressed to it for the
pending index. It reads descending indexes to zero or the requested count.
The console displays the panel's month, day, hour and minute. History replies
are masked in bus traces and decoded records require an authenticated console
session.
