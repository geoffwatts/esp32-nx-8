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
| Hills Reliance 128 | Hills | Feature 23: 1 segment | 24: 1 | 37: 6 | 40: 6 |

The NX-4 and the NX-6V2 disagree about the shape of every one of those. Reading
an NX-4 with the NX-6V2 table would mislabel the settings, and writing to it
would land in a segment the location does not have. That is the whole reason
the tables are per-panel and the panel family is a stored setting rather than a
guess, and why `prog read` cross-checks the panel's own descriptor byte against
the table and complains when they disagree.

## Extraction status

Every panel has a table. `tools/regen_tables.sh` rebuilds them from the
extracted text in `txt/`, which is vendored alongside the PDFs because
`pdftotext` output shifts between versions, and a table you cannot reproduce is
not generated -- it is hand-written with extra steps. The Hills Reliance manual
is not vendored here; when `txt/R128.txt` is absent the script preserves the
checked-in Reliance block (see `SOURCES.md` to regenerate it locally).

| Panel | Locations | Settings | Groups | Table |
|---|---|---|---|---|
| NX-4 | 65 | 173 | 16 | its own |
| NX-6 | 77 | 305 | 16 | its own |
| NX-8 | 105 | 386 | 11 | its own |
| NX-8E | 161 | 645 | 18 | its own |
| **NX-6V2** | **142** | **666** | **19** | its own, verified against hardware |
| NX-4V2 | — | — | — | uses the NX-6V2 table |
| NX-8V2 | — | — | — | uses the NX-6V2 table |
| **Reliance 128** | **129** | **1133** | **17** | its own, spot-checked against hardware |

Four typesettings, one per era: the NX-6V2 states each location's shape in
prose, the NX-8/NX-8E/NX-4 put it in parentheses on the heading, the NX-6 uses a
column table, and the V2 manuals a dot-leader index.

**Only the NX-6V2 table has been checked against a real panel**, by comparing
every location this firmware read back against the descriptor byte the panel
itself reports -- all ten agreed. The others are their manuals' word alone.
Every read cross-checks the panel's descriptor against the table at runtime and
says so when they disagree, which is the same check, applied continuously.

Four Hills Reliance 128 descriptors (Features 25, 26, 32 and 42) have also been
spot-checked against a live panel and agreed with the generated table.

### Why the V2 panels share a table

Every location the NX-4V2 and NX-8V2 manuals document agrees with the NX-6V2 --
22 and 21 of them respectively, none differing. Their manuals document far
fewer locations than the NX-6V2's, so the NX-6V2 is the better source for all
three.

The caveat: that agreement rests on the locations their manuals happen to list.
Locations sized per zone could still differ between a four-zone and an
eight-zone panel, the way they demonstrably do in the original family.

### Why the original family does not

An NX-8 and an NX-8E disagree about **34** locations, an NX-6 about 13, an NX-4
about 12 -- almost all sized per zone or per partition, which is exactly what
differs between a four-zone panel and a sixteen-zone one. There is no shared
table to be had.

### Grouping

Only the NX-6V2 manual has a contents page that names location ranges. Without a
fallback the others turn into one group per location -- 134 of them for the
NX-8E, a list nobody can use -- so they inherit the NX-6V2's grouping. The
numbering is broadly parallel across the line, and those manuals' own prose
points at location 23 for features, 37 for siren and 40 for timers, the same
places the NX-6V2 puts them.

That inheritance only decides which heading a setting appears under. The
location, segment, data type and range each setting carries all come from that
panel's own manual.

### The Hills Reliance

The Reliance 8/12/128 (sold as `NX-8-v2-HILLS`) uses the same programming
read/write protocol as NetworX, but Hills renumbered every location — the
manual calls them *Features* and partitions *Areas*. Feature 25 holds the
system timers, Feature 61 holds the configuration groups for zones 25–32, and
Features 1 and 2 hold the installer code and its authorisation.

`tools/r128_manual.py` derives segment counts and types from the manual's
defaults rows, bit lists, area tables and cross-references, and aborts if any
feature remains unresolved.

Features 25 (14 numerical segments), 26 (4 bitmask segments), 32 (4 numerical
segments) and 42 (bitmasks) agreed with reads from a live R128. The table
describes the full manual; the firmware reads up to two windows (16 segments)
and edits within the first window (8 segments).

Repeated zone area selections and configuration group features share bit labels
from Features 19 and 68. The console exposes names such as `zone-27-areas` for
the area bitmask and `zone-27-type` for the configuration group (0–31, with 0
disabling the zone).

## Provenance and licence

These are the manufacturer's own installer documentation, published by
Caddx / GE Security / Interlogix, and redistributed here unmodified. They are
not covered by this project's licence and no claim is made over them; see
`NOTICE.md`. Sources are recorded in `SOURCES.md`.
