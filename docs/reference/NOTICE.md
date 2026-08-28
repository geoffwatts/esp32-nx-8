# Vendored reference material

These files come from HomeAccessoryKid's **NX-8-alarm**, the ESP8266 firmware
this project is a port of:

<https://github.com/HomeACcessoryKid/NX-8-alarm>

Copyright HomeAccessoryKid, licensed under the Apache License 2.0. They are
copied here so a clone of this repository is self-contained — the wiring
schematic and the enrolment procedure are both things you need in front of you
while working on hardware, and referring to a directory that may not exist is
no use to anyone.

| File | Why it is kept |
|---|---|
| `NX8-to-ESP8266-schema.png` | The bus interface schematic: the 4512 driver, the NPN, and the 33k/10k divider. Still the reference for how the electricals work, even though this project defaults to a MOSFET level shifter instead. |
| `NX6v2_Compatibility_and_Lessons_Learned.md` | TJ Patel's write-up, and the source of the enrolment procedure: program-mode entry and exit, the ~12 second probe, and the keypad address survey. Also contains the bus capture that this project's checksum tests are built from. |

The photographs from the upstream repository (`board.jpg`, `bus_wiring.jpg`,
`panel_layout.jpg`) are not copied: they total about 15 MB and are illustrative
rather than needed. Fetch them from upstream if you want them.

The upstream firmware source is not copied either. What this project learned
from it is written up in [`../PROTOCOL.md`](../PROTOCOL.md), which is the
document to read now.
