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
| `0x70` | 10 | PIN echo | from upstream |

**`0x70` carries user code material** — for codes typed on the physical keypads
as well as this device's stored one. This firmware redacts its payload from
traces by default, because those lines reach a log ring that can be read over
the network.

## Messages a keypad sends

| Message | Meaning | Status |
|---|---|---|
| `08 44 00` | Poll reply | verified |
| `08 40 00` | PIN echo acknowledgement | from upstream |
| `08 96 08 02 00 01 …` | Unknown; a real keypad emits one every ~1.45 s | observed, unexplained |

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

`0xd1` looks like "keypad button pressed", with byte 3 the button index — `0x00`
Stay, `0x02` Away. Other indices plausibly reach Chime, Bypass and the panic
buttons, but nobody has mapped them. That is the obvious next piece of protocol
work, and it wants doing one index at a time with a trace running.

Code digits are packed two per byte, first digit in the low nibble. A six-digit
code presumably fills the trailing byte the same way; that is an inference from
the spare byte, not something a six-digit panel has confirmed.

**The disarm message is "code + off".** Sending it to a panel that is already
disarmed *arms* it. This is the single most dangerous property of the protocol,
and the reason `nx8_decide_send()` is a pure function with host tests.
