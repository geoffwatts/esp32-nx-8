#!/usr/bin/env python3
"""
Pull the programming location tables out of the NetworX installation manuals.

The two panels do not share a location map -- the NX-8 puts partition features
at locations 26 to 36 where the NX-6V2 puts them at 23 and 24 -- so writing to a
location decoded against the wrong manual writes to the wrong setting. Each
table is therefore extracted from its own manual and tagged with which.

Both manuals state the segment count and data type in prose, in slightly
different shapes:

    NX-8      LOCATION 4 - EVENTS REPORTED TO PHONE # 1 (2 segments, feature
              selection data)
    NX-6V2    Location 4 - Phone 1 events reported
              Location 4 has two segments of feature selection data.

Emitted as C so the firmware carries no parsing and no manual text.
"""

import re
import sys

WORDS = {"one": 1, "two": 2, "three": 3, "four": 4, "five": 5, "six": 6,
         "seven": 7, "eight": 8, "nine": 9, "ten": 10, "eleven": 11,
         "twelve": 12, "thirteen": 13, "fourteen": 14, "fifteen": 15,
         "sixteen": 16, "twenty": 20}


def count(word):
    word = word.strip().lower()
    if word.isdigit():
        return int(word)
    return WORDS.get(word)


def kind(text):
    """0 = feature-selection bitmap, 2 = numerical, matching the wire."""
    t = text.lower()
    if "feature" in t:
        return 0
    if "numeric" in t:
        return 2
    return None


def clean(name):
    name = re.sub(r"\s+", " ", name).strip(" .-")
    # Manual headings are shouty in one book and sentence case in the other.
    if name.isupper():
        name = name.title()
    return name.replace("#", "").replace("  ", " ").strip()


def parse_nx8(text):
    out = {}
    pat = re.compile(
        r"^\s*LOCATION\s+(\d+)\s*[-–]\s*(.+?)\s*\((\d+|\w+)\s+segments?"
        r"(?:,| of)\s*([^)]*?)\s*data\)", re.M | re.I)
    for m in pat.finditer(text):
        loc, name, n, dtype = int(m.group(1)), m.group(2), m.group(3), m.group(4)
        n, k = count(n), kind(dtype)
        if n is None or k is None:
            continue
        out.setdefault(loc, (clean(name), n, k))
    return out


def parse_nx6(text):
    names, shapes = {}, {}
    # Most headings are "Location 4 - Phone 1 events reported"; a few omit the
    # dash ("Location 1 Phone 1 account code"), which otherwise left the entry
    # named after its own number.
    for m in re.finditer(r"^Location (\d+)\s*(?:-\s*)?(\S.*)$", text, re.M):
        names.setdefault(int(m.group(1)), clean(m.group(2)))
    pat = re.compile(r"^Location (\d+) has (\d+|\w+) segments? of ([^.]*?) data",
                     re.M | re.I)
    for m in pat.finditer(text):
        n, k = count(m.group(2)), kind(m.group(3))
        if n is not None and k is not None:
            shapes.setdefault(int(m.group(1)), (n, k))
    return {loc: (names.get(loc, "location %d" % loc), n, k)
            for loc, (n, k) in shapes.items()}


def guard(name):
    """Which Kconfig option compiles this table in."""
    return ("CONFIG_NX8_TABLE_NX8" if name.endswith("nx8")
            else "CONFIG_NX8_TABLE_NX6V2")

def emit(name, table):
    print("#if %s" % guard(name))
    print("static const nx8_prog_desc_t %s[] = {" % name)
    for loc in sorted(table):
        nm, n, k = table[loc]
        nm = nm[:38]
        print('    {%3d, %2d, %d, "%s"},' % (loc, n, k, nm.replace('"', "'")))
    print("};")
    print("#endif")


def parse_bits(text, heading_re):
    """Both manuals, both bit-numbering styles.

    Each numbers its bits under a Segment heading, but one writes
    "1. On enables quick arm." and the other "1 = Alarms and Alarm Restores."
    -- and the NX-6V2 uses both, the second in multi-column tables where one
    line carries several bits ("1 = Sunday   2 = Monday   3 = Tuesday").

    Split on singular "Location 24" only. Splitting on the plural as well takes
    range headings such as "Locations 0 to 18 - Reporting" for a block belonging
    to location 0, and everything under them is then filed against the wrong
    location -- which reads as a successful extraction and is not.
    """
    out = {}
    for block in re.split(heading_re, text):
        m = re.match(r"\s*Location (\d+)(?!\d)(?!\s+to\b)", block, re.I)
        if not m:
            continue
        loc = int(m.group(1))

        # The last location in a manual has no following heading to stop at, so
        # its block runs to end of file and swallows every appendix table after
        # it. No location description is anywhere near this long.
        block = block[:2500]

        # Single-segment locations often list their bits with no "Segment 1"
        # heading at all -- location 206's days of the week among them -- so
        # start in segment 1 rather than discarding anything before a heading.
        seg = 1
        for line in block.splitlines():
            sm = re.match(r"\s*Segment (\d+)\s*:?\s*(.*)$", line, re.I)
            if sm:
                seg = int(sm.group(1))
                line = sm.group(2)
            if seg is None:
                continue
            dm = re.match(r"\s*(\d+)[.,]\s*(.+?)\s*$", line)
            if dm and 1 <= int(dm.group(1)) <= 8:
                out.setdefault((loc, seg, int(dm.group(1))), bit_text(dm.group(2)))
                continue
            for em in re.finditer(r"(?<![\d.])([1-8])\s*=\s*([^=]+?)(?=\s{2,}[1-8]\s*=|$)",
                                  line):
                txt = em.group(2).strip()
                if txt and not txt[0].isdigit():
                    out.setdefault((loc, seg, int(em.group(1))), bit_text(txt))
    return out


def parse_bits_nx6(text):
    """NX-6V2: a "Segment N" heading, then "1. On enables quick arm." lines."""
    out = {}
    loc = None
    for block in re.split(r"(?m)^(?=Location \d+)", text):
        m = re.match(r"Location (\d+)", block)
        if not m:
            continue
        loc = int(m.group(1))
        for sm in re.finditer(r"^\s*Segment (\d+)[^\n]*\n((?:\s*\d+[.,][^\n]*\n)+)",
                              block, re.M):
            seg = int(sm.group(1))
            for bm in re.finditer(r"^\s*(\d+)[.,]\s*(.+?)\s*$", sm.group(2), re.M):
                bit = int(bm.group(1))
                if 1 <= bit <= 8:
                    out.setdefault((loc, seg, bit), bit_text(bm.group(2)))
    return out


def parse_bits_nx8(text):
    """NX-8: a "Segment N:" heading, then "1 = Alarms and Alarm Restores." lines."""
    out = {}
    for block in re.split(r"(?mi)^(?=\s*LOCATION \d+)", text):
        m = re.match(r"\s*LOCATION (\d+)", block, re.I)
        if not m:
            continue
        loc = int(m.group(1))

        # The last location in a manual has no following heading to stop at, so
        # its block runs to end of file and swallows every appendix table after
        # it. No location description is anywhere near this long.
        block = block[:2500]

        # Single-segment locations often list their bits with no "Segment 1"
        # heading at all -- location 206's days of the week among them -- so
        # start in segment 1 rather than discarding anything before a heading.
        seg = 1
        for line in block.splitlines():
            sm = re.match(r"\s*Segment (\d+)\s*:?(.*)$", line)
            if sm:
                seg = int(sm.group(1))
                line = sm.group(2)
            if seg is None:
                continue
            bm = re.match(r"\s*(\d+)\s*=\s*(.+?)\s*$", line)
            if bm:
                bit = int(bm.group(1))
                if 1 <= bit <= 8:
                    out.setdefault((loc, seg, bit), bit_text(bm.group(2)))
    return out


def bit_text(t):
    t = re.sub(r"\s+", " ", t).strip().rstrip(".")
    # The NX-6V2 phrases every bit as "On enables X" / "On if X"; the prefix is
    # the same for all of them and costs flash on a device with 345 KB spare.
    t = re.sub(r"^On (?:enables|if|requires|disables)\s+", "", t, flags=re.I)
    return t[:46]


def emit_bits(name, bits):
    print("#if %s" % guard(name))
    print("static const nx8_prog_bit_t %s[] = {" % name)
    for (loc, seg, bit) in sorted(bits):
        txt = bits[(loc, seg, bit)].replace('\\', '').replace('"', "'")
        print('    {%3d, %d, %d, "%s"},' % (loc, seg, bit, txt))
    print("};")
    print("#endif")


def parse_categories(text):
    """Group locations the way the manual's own contents page does.

    Headings such as "Locations 0 to 18 - Reporting" give the grouping
    directly. Locations no range covers become a category of their own, named
    after themselves -- which reads better than a catch-all, because the ones
    that fall through are the individually-named options like "System timers"
    and "Keypad sounder control".
    """
    ranges = []
    seen = set()
    pat = re.compile(r"^Locations (\d+) (?:to|and) (\d+)\s*[-–]\s*([A-Za-z][^.\n0-9]{2,46})",
                     re.M)
    for m in pat.finditer(text):
        lo, hi = int(m.group(1)), int(m.group(2))
        name = re.sub(r"\s+", " ", m.group(3)).strip(" .-")
        if lo > hi or (lo, hi) in seen or not name:
            continue
        seen.add((lo, hi))
        ranges.append((lo, hi, name))
    # A few contents-page headings wrap mid-phrase, so the parsed name stops at
    # a conjunction, and one loses its name entirely. Corrected by location
    # range rather than by string, so a reflow of the PDF cannot silently
    # reintroduce them.
    FIXUPS = {
        (42, 43): "Go to program code and authorization",
        (88, 91): "Partition account codes and features",
        (56, 83): "4+2 format communicator codes",
    }
    have = {(lo, hi) for lo, hi, _ in ranges}
    ranges = [(lo, hi, FIXUPS.get((lo, hi), n)) for lo, hi, n in ranges]
    for (lo, hi), n in FIXUPS.items():
        if (lo, hi) not in have:
            ranges.append((lo, hi, n))

    ranges.sort()
    return ranges


def categorise(location, name, ranges):
    for lo, hi, cat in ranges:
        if lo <= location <= hi:
            return cat
    # Its own category, named after itself.
    return re.sub(r"\s+", " ", name).strip(" .-")[:34]


# Ranges the manuals describe as a pattern rather than location by location.
# Cited so each can be checked: a wrong shape here writes to the wrong segment.
#
#   (first, last, stride, segments, type, name)
#
# stride 2 walks every other location, which is how the NX-6V2 splits 110-169:
# even locations hold one numerical alarm event code, odd ones five segments of
# zone-type attribute bits.
RANGES_NX6V2 = [
    (56, 83, 1, 8, 2, "4+2 communicator code"),        # "eight segments of numerical data for each"
    (110, 168, 2, 1, 2, "Zone type alarm event code"), # "Each even-numbered location has one segment"
    (111, 169, 2, 5, 0, "Zone type characteristics"),  # "five segments of each of the locations"
]
RANGES_NX8 = []


def expand_ranges(ranges, table):
    """Add the pattern-described locations the prose form never names."""
    for first, last, stride, segs, kind, name in ranges:
        for loc in range(first, last + 1, stride):
            table.setdefault(loc, ("%s %d" % (name, loc), segs, kind))
    return table


def shared_zone_bits(text):
    """The five segments of zone-type attributes, shared by every odd location
    in 110-169. The manual prints them once and says they apply to all."""
    i = text.find("Fire. On if this is a fire zone")
    if i < 0:
        return {}
    blk = text[max(0, i - 200):i + 2600]
    out, seg = {}, 1
    for line in blk.splitlines():
        sm = re.match(r"^Segment (\d+)\s*$", line)
        if sm:
            seg = int(sm.group(1))
            continue
        if seg > 5:
            break
        bm = re.match(r"^\s*([1-8])\.\s*(.+?)\s*$", line)
        if bm:
            out.setdefault((seg, int(bm.group(1))), bit_text(bm.group(2)))
    return out


if __name__ == "__main__":
    t6 = open("/tmp/nx6.txt", errors="replace").read()
    t8 = open("/tmp/nx8.txt", errors="replace").read()
    nx6 = expand_ranges(RANGES_NX6V2, parse_nx6(t6))
    nx8 = expand_ranges(RANGES_NX8, parse_nx8(t8))

    if "--stats" in sys.argv:
        print("NX-6V2: %d locations" % len(nx6), file=sys.stderr)
        print("NX-8  : %d locations" % len(nx8), file=sys.stderr)
        both = set(nx6) & set(nx8)
        differ = [l for l in sorted(both) if nx6[l][0].lower() != nx8[l][0].lower()]
        print("shared: %d, of which %d have different names" % (len(both), len(differ)),
              file=sys.stderr)
        for l in differ[:12]:
            print("   %3d  NX-6V2 %-34s | NX-8 %s" % (l, nx6[l][0][:34], nx8[l][0][:34]),
                  file=sys.stderr)
        sys.exit(0)

    emit("s_desc_nx6v2", nx6)
    print()
    emit("s_desc_nx8", nx8)
    print()
    emit_bits("s_bits_nx6v2", parse_bits(t6, r"(?m)^(?=Location \d+)"))
    print()
    emit_bits("s_bits_nx8", parse_bits(t8, r"(?mi)^(?=\s*LOCATION \d+)"))
    print()
    # One copy, shared by every odd location in 110-169. Expanding it per
    # location would be thirty copies of the same forty strings.
    z = shared_zone_bits(t6)
    print("#if CONFIG_NX8_TABLE_NX6V2")
    print("static const nx8_prog_bit_t s_bits_zone_type[] = {")
    for (seg, bit) in sorted(z):
        print('    {  0, %d, %d, "%s"},' % (seg, bit, z[(seg, bit)].replace('"', "'")))
    print("};")
    print("#endif")
