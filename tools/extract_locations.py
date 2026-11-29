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

from pathlib import Path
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


# Every panel that speaks this bus, and how its manual is typeset.
#
# The maps are not interchangeable. Within the original family an NX-8 and an
# NX-8E disagree about 34 locations, and an NX-4 about 12 -- almost all of them
# sized per zone or per partition, which is exactly what differs between a
# four-zone panel and a sixteen-zone one. The V2 manuals that document a shared
# location agree with the NX-6V2 on every one of them, but they document far
# fewer, so the NX-6V2's own manual is the better source for that family.
#
#   (key, display name, text file, parser, family)
R128_TEXT = "docs/manuals/txt/R128.txt"
PROG_TABLE = "components/nx8_panel/nx8_prog_table.c"
PANELS = [
    ("nx4",   "NX-4",   "docs/manuals/txt/NX-4.txt",   "nx8",    "original"),
    ("nx6",   "NX-6",   "docs/manuals/txt/NX-6.txt",   "column", "original"),
    ("nx8",   "NX-8",   "docs/manuals/txt/NX-8.txt",   "nx8",    "original"),
    ("nx8e",  "NX-8E",  "docs/manuals/txt/NX-8E.txt",  "nx8",    "original"),
    ("nx6v2", "NX-6V2", "docs/manuals/txt/NX-6V2.txt", "nx6",    "v2"),
    # An NX-8 V2 underneath, but Hills renumbered every location ("Feature")
    # for the Reliance, so it shares no table with anything else.
    ("r128",  "Reliance 128", R128_TEXT, "r128", "hills"),
]
NX6V2_TEXT = "docs/manuals/txt/NX-6V2.txt"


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


def parse_column(text):
    """NX-6: a column table.

        LOCATION 4   EVENTS REPORTED TO PHONE # 1   2 segments, feature selection
    """
    out = {}
    pat = re.compile(r"^\s*LOCATION\s+(\d+)\s{2,}(\S.*?)\s{2,}(\d+)\s+segments?,\s*(\w+)",
                     re.M | re.I)
    for m in pat.finditer(text):
        n, k = int(m.group(3)), kind(m.group(4))
        if k is None:
            continue
        out.setdefault(int(m.group(1)), (clean(m.group(2)), n, k))
    return out


def parse_leader(text):
    """NX-4V2 and NX-8V2: a dot-leader index.

        L  23  PARTITION 1, FEATURE & REPORT SELECTIONS  5......... feature select

    Their worksheet pages use the same "L <n>" opener for a table of defaults,
    which has no leader dots and is skipped by requiring them.
    """
    out = {}
    pat = re.compile(r"^\s*L\s+(\d+)\s{2,}([A-Z][^.]*?)\s{2,}(\d+)\s*\.{2,}\s*(\w+)", re.M)
    for m in pat.finditer(text):
        n, k = int(m.group(3)), kind(m.group(4))
        if k is None:
            continue
        out.setdefault(int(m.group(1)), (clean(m.group(2)), n, k))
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


PARSERS = {}


# Only the NX-6V2 manual has a contents page that groups locations into named
# ranges. The rest name every location individually, which without a fallback
# turns into 134 groups of one for the NX-8E -- a list nobody can use.
#
# The numbering is broadly parallel across the whole line: the NX-8 manual's own
# prose points at location 23 for features, 37 for siren and 40 for timers, the
# same places the NX-6V2 puts them. So the NX-6V2's grouping is inherited where
# a manual supplies none. It is an approximation, and it only decides which
# heading a setting appears under -- the location, segment, type and range each
# setting carries all come from that panel's own manual.
def categories_for(text, fallback):
    own = parse_categories(text)
    return own if len(own) > 6 else fallback


# Reliance features whose bits are named by another feature's table.
R128_ALIASES = {}
# ...and those whose bits are names for the others, not settings themselves.
R128_NAMES_ONLY = set()


def load_r128(text):
    """The Reliance manual, through its own parser: see tools/r128_manual.py."""
    import importlib.util
    spec = importlib.util.spec_from_file_location("r128", "tools/r128_manual.py")
    r128 = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(r128)

    feats = r128.parse(text)
    bad = r128.problems(feats)
    if bad:
        # A guessed shape is a write to the wrong segment on a live panel.
        sys.exit("R128 manual: unresolved features:\n  " + "\n  ".join(bad))
    descs = {n: (f.name, f.segments, f.type) for n, f in feats.items()}
    R128_ALIASES.clear()
    R128_ALIASES.update({n: f.alias for n, f in feats.items() if f.alias})
    R128_NAMES_ONLY.clear()
    R128_NAMES_ONLY.update(r128.names_only(feats))
    bits = {(n, s, b): t for n, f in feats.items() for (s, b), t in f.bits.items()}
    values = {(n, s): v for n, f in feats.items() for s, v in f.values.items()}
    return descs, bits, list(r128.categories()), values


def load(panel):
    """(descriptors, bits, categories) for one panel."""
    key, name, path, parser, family = panel
    text = open(path, errors="replace").read()
    if parser == "r128":
        descs, bits, cats, _ = load_r128(text)
        return text, descs, bits, cats
    descs = PARSERS[parser](text)
    if key == "nx6v2":
        descs = expand_ranges(RANGES_NX6V2, descs)
    cats = categories_for(text, _NX6V2_CATEGORIES)
    return text, descs, parse_bits(text, BIT_SPLIT[parser]), cats


_NX6V2_CATEGORIES = []


BIT_SPLIT = {
    "nx6": r"(?m)^(?=Location \d+)",
    "nx8": r"(?mi)^(?=\s*LOCATION \d+)",
    "column": r"(?mi)^(?=\s*LOCATION \d+)",
    "leader": r"(?mi)^(?=\s*LOCATION \d+)",
}


def guard_for(key):
    return "CONFIG_NX8_TABLE_%s" % key.upper()


def emit_saved_r128_block(declaration):
    """Reuse one generated data block when the local Hills manual is absent."""
    if Path(R128_TEXT).exists():
        return False

    start = "#if CONFIG_NX8_TABLE_R128\n" + declaration + "\n"
    _, found, rest = Path(PROG_TABLE).read_text().partition(start)
    block, end, _ = rest.partition("\n#endif\n")
    if not found or not end:
        sys.exit(f"Missing generated Hills data for {declaration}. See docs/manuals/SOURCES.md.")
    print(found + block + end, end="")
    return True


if __name__ == "__main__":
    _NX6V2_CATEGORIES.extend(
        parse_categories(open(NX6V2_TEXT, errors="replace").read()))
    PARSERS.update({"nx6": parse_nx6, "nx8": parse_nx8,
                    "column": parse_column, "leader": parse_leader})

    for panel in PANELS:
        key, name, path, parser, family = panel
        if key == "r128" and emit_saved_r128_block("static const nx8_prog_desc_t s_desc_r128[] = {"):
            print()
            continue
        text, descs, bits, cats = load(panel)

        print("#if %s" % guard_for(key))
        print("static const nx8_prog_desc_t s_desc_%s[] = {" % key)
        for loc in sorted(descs):
            nm, n, k = descs[loc]
            print('    {%3d, %2d, %d, "%s"},' % (loc, n, k, nm[:38].replace('"', "'")))
        print("};")

        print("static const nx8_prog_bit_t s_bits_%s[] = {" % key)
        for (loc, seg, bit) in sorted(bits):
            print('    {%3d, %d, %d, "%s"},'
                  % (loc, seg, bit, bits[(loc, seg, bit)].replace('"', "'")))
        print("};")
        print("#endif")
        print()

    # The five segments of zone-type attributes, printed once by the NX-6V2
    # manual and applied by it to every odd location in 110-169.
    z = shared_zone_bits(open(NX6V2_TEXT, errors="replace").read())
    print("#if CONFIG_NX8_TABLE_NX6V2")
    print("static const nx8_prog_bit_t s_bits_zone_type[] = {")
    for (seg, bit) in sorted(z):
        print('    {  0, %d, %d, "%s"},' % (seg, bit, z[(seg, bit)].replace('"', "'")))
    print("};")
    print("#endif")

    # Reliance features that repeat another's bit layout, looked up there.
    alias_declaration = "static const struct { uint8_t location, source; } s_alias_r128[] = {"
    if not emit_saved_r128_block(alias_declaration):
        print("#if CONFIG_NX8_TABLE_R128")
        print(alias_declaration)
        for loc in sorted(R128_ALIASES):
            print("    {%3d, %3d}," % (loc, R128_ALIASES[loc]))
        print("};")
        print("#endif")

    # Accessors, generated so they cannot drift from the panel list above.
    print()
    print("/* Which table each model uses. The V2 panels share the NX-6V2's. */")
    print("static const char *const s_model_names[NX8_MODEL_COUNT] = {")
    for label in ("NX-6V2", "NX-8", "NX-4", "NX-6", "NX-8E", "NX-4V2", "NX-8V2",
                  "Hills Reliance R128"):
        print('    "%s",' % label)
    print("};")
    print()
    print("const char *nx8_model_name(nx8_model_t model) {")
    print("    if (model < 0 || model >= NX8_MODEL_COUNT) return \"?\";")
    print("    return s_model_names[model];")
    print("}")

    # model -> table key. NX-4V2 and NX-8V2 fall through to the NX-6V2 tables.
    MAP = [("NX8_MODEL_NX6V2", "nx6v2"), ("NX8_MODEL_NX8", "nx8"),
           ("NX8_MODEL_NX4", "nx4"), ("NX8_MODEL_NX6", "nx6"),
           ("NX8_MODEL_NX8E", "nx8e"), ("NX8_MODEL_NX4V2", "nx6v2"),
           ("NX8_MODEL_NX8V2", "nx6v2"), ("NX8_MODEL_R128", "r128")]

    for fn, ret, arr, extra in (
            ("nx8_prog_table", "const nx8_prog_desc_t *", "s_desc", "int *count"),
            ("nx8_settings", "const nx8_setting_t *", "s_set", "int *count")):
        print()
        print("%s%s(nx8_model_t model, %s) {" % (ret, fn, extra))
        for enum, key in MAP:
            print("#if %s" % guard_for(key))
            print("    if (model == %s) {" % enum)
            print("        *count = (int)(sizeof(%s_%s) / sizeof(%s_%s[0]));"
                  % (arr, key, arr, key))
            print("        return %s_%s;" % (arr, key))
            print("    }")
            print("#endif")
        print("    (void)model;")
        print("    *count = 0;")
        print("    return NULL;")
        print("}")

    print()
    print("int nx8_category_count(nx8_model_t model) {")
    for enum, key in MAP:
        print("#if %s" % guard_for(key))
        print("    if (model == %s) return (int)(sizeof(s_cat_%s) / sizeof(s_cat_%s[0]));"
              % (enum, key, key))
        print("#endif")
    print("    (void)model;")
    print("    return 0;")
    print("}")

    print()
    print("const char *nx8_category(nx8_model_t model, int index) {")
    print("    if (index < 0 || index >= nx8_category_count(model)) return NULL;")
    for enum, key in MAP:
        print("#if %s" % guard_for(key))
        print("    if (model == %s) return s_cat_%s[index];" % (enum, key))
        print("#endif")
    print("    return NULL;")
    print("}")

    print()
    print("const char *nx8_prog_bit_name(nx8_model_t model, uint8_t location, int segment,")
    print("                              int bit) {")
    print("    const nx8_prog_bit_t *t = NULL;")
    print("    int n = 0;")
    print("#if CONFIG_NX8_TABLE_R128")
    print("    /* Zone area selects and configuration groups share one table each. */")
    print("    if (model == NX8_MODEL_R128) {")
    print("        int an = (int)(sizeof(s_alias_r128) / sizeof(s_alias_r128[0]));")
    print("        for (int i = 0; i < an; i++) {")
    print("            if (s_alias_r128[i].location == location) {")
    print("                location = s_alias_r128[i].source;")
    print("                break;")
    print("            }")
    print("        }")
    print("    }")
    print("#endif")
    for enum, key in MAP:
        print("#if %s" % guard_for(key))
        print("    if (model == %s) {" % enum)
        print("        t = s_bits_%s;" % key)
        print("        n = (int)(sizeof(s_bits_%s) / sizeof(s_bits_%s[0]));" % (key, key))
        print("    }")
        print("#endif")
    print("    for (int i = 0; i < n; i++) {")
    print("        if (t[i].location == location && t[i].segment == segment &&")
    print("            t[i].bit == bit) {")
    print("            return t[i].name;")
    print("        }")
    print("    }")
    print("#if CONFIG_NX8_TABLE_NX6V2")
    print("    /* Zone type characteristics: five segments the NX-6V2 manual prints")
    print("     * once and applies to every odd location in 110-169. */")
    print("    if ((model == NX8_MODEL_NX6V2 || model == NX8_MODEL_NX4V2 ||")
    print("         model == NX8_MODEL_NX8V2) &&")
    print("        location >= 111 && location <= 169 && (location & 1)) {")
    print("        int zn = (int)(sizeof(s_bits_zone_type) / sizeof(s_bits_zone_type[0]));")
    print("        for (int i = 0; i < zn; i++) {")
    print("            if (s_bits_zone_type[i].segment == segment &&")
    print("                s_bits_zone_type[i].bit == bit) {")
    print("                return s_bits_zone_type[i].name;")
    print("            }")
    print("        }")
    print("    }")
    print("#endif")
    print("    return NULL;")
    print("}")
