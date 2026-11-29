# Where each manual came from

`NX-6V2-user.pdf` is the *user* manual rather than an installer one. It is here
because the installer manuals document panel programming and say almost nothing
about user codes -- the `*5` and `*6` flows, and how a code is deleted, are only
written down here.

Downloaded 2026-08-28. `SHA256SUMS` fixes the exact copies, so a replacement
downloaded later can be checked against what the tables were generated from.

| File | Source |
|---|---|
| `NX-4.pdf` | https://kmtsystems.com/wp-content/uploads/2018/06/I-NX4-IM-REV-N-Installation-Manual.pdf |
| `NX-4V2.pdf` | https://www.safe-tech.net/GE/INSTAL/NX-4v2-install.pdf |
| `NX-6.pdf` | https://www.thealarmstore.com/wp-content/uploads/2019/06/NX6-Install.pdf |
| `NX-6V2.pdf` | I-NX6V2-IM-Rev-C, supplied by the project owner |
| `NX-8.pdf` | https://www.thealarmstore.com/wp-content/uploads/2019/06/NX8-Install.pdf |
| `NX-8E.pdf` | https://www.thealarmstore.com/wp-content/uploads/2019/06/NX8e-Install.pdf |
| `NX-6V2-user.pdf` | https://support.alert360.com/wp-content/uploads/2020/08/NX6_V2_user_manual.pdf |
| `NX-8V2.pdf` | https://www.thealarmstore.com/wp-content/uploads/2019/06/NX8v2-Install.pdf |

The NX-8 table currently shipped was generated from a differently-formatted copy
of the NX-8 manual (`GEnetworks_nx8.pdf`, the Caddx-era typesetting) rather than
from `NX-8.pdf` here. Regenerating from this copy will not reproduce it exactly.

## Hills Reliance 8/12/128

Download the [Hills installer manual](https://insideoutsecurity.com.au/wp-content/uploads/2019/03/Reliance-R8-R12-R128-Installer-Manual.pdf)
as `docs/manuals/R128.pdf`. From the repository root, use Python with
`pypdf==7.2.0` installed.

```sh
printf '%s  %s\n' \
    b713bac2725ec45761c63ee2af2b5a0c45ea101cb3a3003cf3800fec97dca0cd \
    docs/manuals/R128.pdf | shasum -a 256 -c
python3 - <<'PYTHON' > docs/manuals/txt/R128.txt
from pypdf import PdfReader

for number, page in enumerate(PdfReader("docs/manuals/R128.pdf").pages, start=1):
    text = page.extract_text(extraction_mode="layout")
    print(f"\n=== PAGE {number} ===")
    print(text.replace("Á", "*"))
PYTHON
tools/regen_tables.sh
```

The `Á` glyph in the manual's symbol font represents the keypad's `*` key.
Keep the downloaded PDF and extracted text local.

## Keypad compatibility, which is what makes the family a family

The NX-148E and NX-148E-RF keypads are documented as compatible with the NX-4,
NX-6, NX-8, NX-8E, NX-4V2, NX-6V2 and NX-8V2. Every one of those panels
therefore speaks the bus this firmware implements.

- https://www.geoarm.com/nx-148e-ge-networx-192-zone-lcd-alarm-keypad.html
- https://advancedsecurityllc.com/wp-content/uploads/2018/06/Interlogix-NetworX-NX-148E-RF-Wireless-LCD-Keypad-Installation-Manual.pdf
