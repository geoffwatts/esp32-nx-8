# NetworX installation manuals

Installer manuals for the NetworX control panels this firmware can talk to.
They are here because the programming location tables in
`components/nx8_panel/nx8_prog_table.c` are **generated from them** — see
`tools/extract_locations.py` and `tools/extract_settings.py` — so regenerating
those tables needs the exact documents they were built from, not merely a
manual for the same panel.

`SHA256SUMS` records which copies those were.

## Which panels, and why they are all here

Every panel below takes the same keypads — an NX-148E works on all of them —
which is what makes them all reachable over the same bus. The **protocol** is
shared: arming, disarming, zone status and programming location read/write
behave the same way on each.

What is **not** shared is what the locations mean.

| Panel | Family | Location 23 | Location 24 | Location 37 | Location 40 |
|---|---|---|---|---|---|
| NX-4 | original | 3 segments | 4 | 5 | 10 |
| NX-6 | original | — | — | — | — |
| NX-8 | original | — | — | — | — |
| NX-8E | original | — | — | — | — |
| NX-4V2 | V2 | — | — | — | — |
| **NX-6V2** | V2 | **5 segments** | **6** | **7** | **14** |
| NX-8V2 | V2 | — | — | — | — |

The NX-4 and the NX-6V2 disagree about the shape of every one of those. Reading
an NX-4 with the NX-6V2 table would mislabel the settings, and writing to it
would land in a segment the location does not have. That is the whole reason
the tables are per-panel and the panel family is a stored setting rather than a
guess, and why `prog read` cross-checks the panel's own descriptor byte against
the table and complains when they disagree.

## Extraction status

| Manual | Locations extracted | Notes |
|---|---|---|
| NX-6V2 | 142 | shipped; verified against hardware |
| NX-8 | 105 | shipped |
| NX-8E | 161 | extractable, not yet built into a table |
| NX-4 | 65 | extractable, not yet built into a table |
| NX-6 | 0 | column layout; needs a parser variant |
| NX-4V2, NX-8V2 | 0 | table layout that `pdftotext` scrambles |

Only the NX-6V2 table has been checked against a real panel, by comparing every
location this firmware read back against the descriptor byte the panel itself
reports. The others are the manuals' word alone.

## Provenance and licence

These are the manufacturer's own installer documentation, published by
Caddx / GE Security / Interlogix, and redistributed here unmodified. They are
not covered by this project's licence and no claim is made over them; see
`NOTICE.md`. Sources are recorded in `SOURCES.md`.
