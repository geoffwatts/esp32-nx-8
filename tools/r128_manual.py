#!/usr/bin/env python3
"""
Read the Hills Reliance 8/12/128 installer manual (docs/manuals/txt/R128.txt).

The Reliance is an NX-8 V2 sold in Australia under Hills' name, but its manual
numbers and lays out programming completely differently from every NetworX
manual. It calls locations "Features", partitions "Areas", and states a
feature's shape in one of several places:

    Feature 25 new          System Timers
                     Seg 1  Seg 2 ...
    Segments 1-14     20      0   ...            numerical, defaults given

    Feature 6               Communicator Format
      Segment 1                         0        numerical, one segment

    Feature 16 new          Area 1 - Option and Report Selections
       Segment 1
             (1)    On enables the Quick Arm option   feature bits; "(n)" means
                                                      the bit is on by default
    Feature 19              Zone Area Select - Zones 1-8
       Segment 1 - Zone 1   (1)  2  3  4  5  6  7  8  one bit per area

    Feature 155 new         Days of the Week for Auto Disarm Areas 1 - 8
    Segments 1-8        Areas 1 - 8
        1               Auto Disarming on Sunday   one bit list, every segment

and a feature that repeats another's layout says so instead of reprinting it
("Refer to Feature 39 in this section for options table"). Those inherit.

The table this builds was checked against a live Reliance 128: features 25
(14 numerical segments), 26 (4 segments of bits), 32 (4 numerical) and 42
(bits) all read back with the shape the manual gives.
"""

import re

# The manual's typesetting, flattened to ASCII so the firmware's fonts can show
# every string. The arrow in the auto-arm flowchart extracts as "Æ".
ASCII = {"–": "-", "—": "-", "‘": "'", "’": "'", "“": '"', "”": '"',
         "Æ": "->", "∗": "*", "Á": "*", " ": " "}

HEAD = re.compile(r"^ {0,3}Feature +(\d+)(?: +new)? {2,}(\S.*?)\s*$", re.M)
FURNITURE = re.compile(r"^(?:© Hills Industries.*|=== PAGE \d+ ===)$", re.M)

# A segment heading on a line of its own, or leading an area-table row. A
# heading is followed by the end of the line, a dash, or a column gap; prose
# that happens to start a line with "Segment 8 corresponds..." is not.
SEG_HEAD = re.compile(r"^\s*Seg(?:ment)?\s+(\d+)(?:\s+new)?(?=\s*$|\s*-|\s{2,})", re.M)
SEGS_LINE = re.compile(r"^\s*Segments\s+1\s*-\s*(\d+)(.*)$", re.M)
BIT_LINE = re.compile(r"^\s*\(?([1-8])\)?(?:\s+new)?\s{2,}(\S.*?)\s*$")
AREA_ROW = re.compile(r"^\s*Segment\s+(\d+)\s*-\s*\w+\s+\d+\s+\(?1\)?\s+\(?2\)?", re.M)
# "Seg 1   5    Seg 2   2457 ..." -- a row of segment columns, several a line.
SEG_COL = re.compile(r"\bSeg\s+(\d+)\b(?:\s+new)?(?=\s{2,}|\s*$)", re.M)
# "Segments 1-4   Event A - 51 (strobe)   Event B - 53 (false) ..." -- labelled
# defaults, one per segment.
LABELLED = re.compile(r"([A-Za-z][A-Za-z ]*?)\s+-\s+(\d+)")
REFER = re.compile(r"(?:Refer\s+to|described\s+in|see)\s+Feature\s+(\d+)", re.I)

WORDS = {"one": 1, "two": 2, "three": 3, "four": 4, "five": 5, "six": 6,
         "seven": 7, "eight": 8, "nine": 9, "ten": 10}

# Groups, from the manual's own contents page. The page names sections rather
# than giving ranges for most, so the ranges are its section boundaries.
CATEGORIES = [
    (0, 3, "System codes"),
    (4, 11, "Dialer options"),
    (12, 15, "Download options"),
    (16, 17, "Area 1 options and timers"),
    (18, 21, "Zones 1-16 configuration"),
    (22, 22, "System options"),
    (23, 23, "Siren / communicator attempt counter"),
    (24, 24, "Code pad sounder control"),
    (25, 25, "System timers"),
    (26, 31, "Auxiliary outputs 1-4"),
    (32, 36, "Auto-test, opening and closing"),
    (37, 58, "Areas 1-8 accounts and options"),
    (59, 66, "Zones 17-48 configuration"),
    (67, 106, "Configuration groups 1-20"),
    (119, 138, "Zones 49-128 configuration"),
]


class Feature:
    def __init__(self, num, name, block):
        self.num, self.name, self.block = num, name, block
        self.segments = None
        self.type = None          # 0 bits, 2 numerical
        self.bits = {}            # (segment, bit) -> text
        self.values = {}          # segment -> (name, lo, hi)
        self.refer = None
        self.area_rows = False    # "Segment 1 - Zone 1  (1) 2 3 ..." tables
        # Bits described by another feature's table, which the firmware looks
        # up there rather than carrying a copy per feature: 26 zone area
        # selects and 19 configuration groups would otherwise be ~2000
        # near-identical strings.
        self.alias = None


def ascii(text):
    for a, b in ASCII.items():
        text = text.replace(a, b)
    return text


def tidy(text):
    text = re.sub(r"\bnew\b", " ", text)
    text = re.sub(r"\[\*\s+\]", "[*]", text)
    return re.sub(r"\s+", " ", text).strip(" .-")


def is_values(rest):
    """True when the rest of a "Segments 1-N" line is its default values."""
    toks = re.sub(r"Reserved(?: new)?", "", rest).split()
    if toks and all(t.isdigit() for t in toks):
        return True
    return len(LABELLED.findall(rest)) >= 2


def shape(f):
    b = f.block
    m = SEGS_LINE.search(b)
    if m:
        f.segments = int(m.group(1))
        if is_values(m.group(2)):
            f.type = 2
    else:
        pm = re.search(r"(?:has|contains)\s+(\d+|\w+)\s+segments", b)
        if pm:
            f.segments = int(pm.group(1)) if pm.group(1).isdigit() else WORDS.get(pm.group(1))
        heads = [int(x) for x in SEG_HEAD.findall(b) + SEG_COL.findall(b)]
        if heads and not f.segments:
            f.segments = max(heads)

    # One numerical segment: "Segment 1      0".
    if f.type is None and re.search(r"^\s*Segment\s+1\s{2,}\d+\s*$", b, re.M):
        f.type, f.segments = 2, f.segments or 1

    if f.type is None:
        if AREA_ROW.search(b) or any(BIT_LINE.match(l) for l in b.splitlines()):
            f.type = 0
    rm = REFER.search(b)
    if rm and int(rm.group(1)) != f.num:
        f.refer = int(rm.group(1))


def bits(f):
    """Feature-selection bits, by segment."""
    lines = f.block.splitlines()
    area_cols = any(re.search(r"Area 1\s+Area 2", l) for l in lines)
    shared = None  # "Segments 1-8  Areas 1 - 8": one list for every segment
    seg = 1
    for line in lines:
        am = AREA_ROW.match(line)
        if am and area_cols:
            f.area_rows = True
            continue
        sm = SEGS_LINE.match(line)
        if sm and "Area" in sm.group(2):
            shared = int(sm.group(1))
            continue
        hm = re.match(r"^\s*Segment\s+(\d+)(?:\s+new)?\s*$", line)
        if hm:
            seg, shared = int(hm.group(1)), None
            continue
        bm = BIT_LINE.match(line)
        if not bm:
            continue
        text = bit_text(bm.group(2))
        if not text or text.lower().startswith("reserved"):
            continue
        for s in (range(1, shared + 1) if shared else (seg,)):
            label = "Area %d %s" % (s, text) if shared else text
            f.bits.setdefault((s, int(bm.group(1))), label[:46])


def bit_text(t):
    t = tidy(t)
    # "On enables X" and "On if X" say nothing the on/off switch does not.
    # "On disables X" and "On locks out X" are kept whole: dropping the verb
    # would describe the opposite of what turning the bit on does.
    t = re.sub(r"^On (?:enables?|if|will(?: enable)?)\s+", "", t, flags=re.I)
    t = re.sub(r"^the\s+", "", t, flags=re.I)
    t = re.sub(r"^configuration group\s+", "", t, flags=re.I)  # F68's prefix
    # The manual's asides -- "(see page 28)", "- (A siren chirp when ...)" --
    # are what overflows a 46-byte label; the setting is named before them.
    short = re.sub(r"\s*(?:-\s*)?\(.*$", "", t).strip(" .-;")
    t = short if len(short) >= 4 else t
    t = re.sub(r"^'Arm only after close window' will arm/disarm on (\w+), "
               r"and Area is open on \1$", r"Open on \1", t)
    return (t[:1].upper() + t[1:])[:46]


# The canonical copies that repeating features point at.
AREA_SELECT = 19          # Zone Area Select - Zones 1-8
CHARACTERISTICS = 68      # Configuration Group 1 Characteristic Select


def area_bits(f):
    """One bit per area. Feature 19 carries the names; every other area table
    (zones 9-128, auxiliary outputs) points at it."""
    f.bits = {}
    if f.num == AREA_SELECT:
        for s in range(1, f.segments + 1):
            for b in range(1, 9):
                f.bits[(s, b)] = "Area %d" % b
    else:
        f.alias = AREA_SELECT
    m = re.search(r"Zones (\d+)-(\d+)", f.name)
    first, what = (int(m.group(1)), "Zone") if m else (1, "Output")
    for s in range(1, f.segments + 1):
        # The segment as a whole, for `config`: a bitmask of areas.
        f.values[s] = ("%s %d areas" % (what, first + s - 1), 0, 255)


def values(f):
    """Names and ranges for numerical segments."""
    lines = f.block.splitlines()
    rng_all = re.search(r"Valid entries are\s+(\d+)\s*-\s*(\d+)", f.block)
    # Areas 2-8: "If all segments in this feature are set to '0', the entry /
    # exit time for this area will follow area 1" -- so 0 is valid too.
    follows = re.search(r"set to '0'", f.block)

    # Column headings over a "Segments 1-N" row: "Entry Time 1   Exit Time 1",
    # or labels on the row itself: "Hours - 08   Minutes - 00".
    cols = []
    for i, line in enumerate(lines):
        sm = SEGS_LINE.match(line)
        if sm and len(LABELLED.findall(sm.group(2))) >= 2:
            cols = [tidy(l) for l, _ in LABELLED.findall(sm.group(2))]
            break
        if sm and i:
            prev = next((l for l in reversed(lines[:i]) if l.strip()), "")
            if not re.search(r"\bSeg \d", prev):
                cols = [tidy(c) for c in re.split(r"\s{2,}", prev.strip()) if c.strip()]
            break

    for line in lines:
        m = re.match(r"^\s*Segment\s+(\d+)(?:\s+new)?\s{2,}(\S.*?)\s*$", line)
        if not m or re.fullmatch(r"[\d\s]+", m.group(2)):
            continue
        seg, desc = int(m.group(1)), m.group(2)
        r = re.search(r"\((\d+)\s*-\s*(\d+)", desc)
        name = tidy(re.split(r"\s*\(|\.\s", desc)[0])
        lo, hi = (int(r.group(1)), int(r.group(2))) if r else (0, 255)
        if name and seg not in f.values:
            f.values[seg] = (name[:44], lo, hi)

    # "Number of Rings (Seg 1) / Number of Calls to Answer (Seg 2)"
    for nm, seg in re.findall(r"([^/()]+?)\s*\(Seg (\d+)\)", f.name):
        f.values.setdefault(int(seg), (tidy(nm)[:44], 0, 255))

    zones = re.match(r"Zones (\d+)-(\d+) Configuration Group", f.name)
    digits = re.search(r"Code$|Phone Number|Call Back Number", f.name)
    for s in range(1, (f.segments or 1) + 1):
        if s in f.values:
            continue
        if zones:
            # Data 0-31: the 32 configuration groups, 0 being "Zone Disabled".
            f.values[s] = ("Zone %d type" % (int(zones.group(1)) + s - 1), 0, 31)
            continue
        if digits:
            # One digit per segment; 10-15 are the manual's special codes.
            f.values[s] = ("%s digit %d" % (f.name, s), 0, 15)
            continue
        if len(cols) == f.segments and not cols[s - 1].lower().startswith("reserved"):
            name = "%s %s" % (f.name.split(" - ")[0], cols[s - 1]) \
                if f.name.startswith("Area") else cols[s - 1]
        elif f.segments == 1:
            name = f.name
        else:
            name = "%s segment %d" % (f.name, s)
        lo, hi = (int(rng_all.group(1)), int(rng_all.group(2))) if rng_all else (0, 255)
        if follows or name.lower().startswith("reserved") or "segment" in name:
            lo = 0
        f.values[s] = (name[:44], lo, hi)


def parse(text):
    text = FURNITURE.sub("", ascii(text))
    heads = list(HEAD.finditer(text))
    feats = {}
    for i, m in enumerate(heads):
        end = heads[i + 1].start() if i + 1 < len(heads) else len(text)
        num = int(m.group(1))
        if num in feats:
            continue
        # The last feature runs to the end of the book; nothing is this long.
        feats[num] = Feature(num, tidy(m.group(2)), text[m.end():end][:9000])

    for f in feats.values():
        shape(f)
    # Features that defer to another inherit what they did not state. Twice,
    # so a chain (62 -> 60 -> 19) resolves whatever order they come in.
    for _ in range(2):
        for f in feats.values():
            src = feats.get(f.refer)
            if not src:
                continue
            if f.type is None:
                f.type = src.type
            if f.segments is None:
                f.segments = src.segments
    for f in feats.values():
        if f.type == 0:
            bits(f)
        elif f.type == 2:
            values(f)
    for _ in range(2):
        for f in feats.values():
            src = feats.get(f.refer)
            if src and f.type == 0 and src.type == 0 and not f.bits:
                f.bits = dict(src.bits)
                f.area_rows = f.area_rows or src.area_rows
    for f in feats.values():
        if f.area_rows:
            area_bits(f)
        elif f.refer == CHARACTERISTICS and f.type == 0:
            f.alias, f.bits = CHARACTERISTICS, {}
            for s in range(1, f.segments + 1):
                f.values[s] = ("%s segment %d" % (f.name, s), 0, 255)
        # Areas 1-8 each have the same options; say which area a bit is for,
        # or `config` offers eight identical "Quick Arm option"s.
        am = re.match(r"Area (\d+) - Option and Report Selections", f.name)
        if am:
            f.bits = {k: ("Area %s %s" % (am.group(1), t))[:46] for k, t in f.bits.items()}
    return feats


def names_only(feats):
    """Features whose bits name other features' segments rather than being
    settings in their own right. Feature 19's "Area 1".."Area 8" serve every
    area table; as settings they would be 64 entries all called "area-n"."""
    return {AREA_SELECT}


def problems(feats):
    """Anything the parser could not settle. The generator refuses to emit a
    table with gaps rather than guess at a shape on a live alarm panel."""
    out = []
    for f in sorted(feats.values(), key=lambda f: f.num):
        if f.segments is None or f.type is None:
            out.append("feature %d (%s): segments=%s type=%s"
                       % (f.num, f.name, f.segments, f.type))
    return out


def categories():
    return CATEGORIES


if __name__ == "__main__":
    import sys
    feats = parse(open(sys.argv[1] if len(sys.argv) > 1
                       else "docs/manuals/txt/R128.txt").read())
    for f in sorted(feats.values(), key=lambda f: f.num):
        print("%3d %2s %-4s %-50s bits=%d values=%d ref=%s"
              % (f.num, f.segments, {0: "bits", 2: "num"}.get(f.type, "??"),
                 f.name[:50], len(f.bits), len(f.values), f.refer))
    for p in problems(feats):
        print("PROBLEM", p)
