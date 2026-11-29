#!/usr/bin/env python3
"""
Build a named setting tree from the NetworX installation manuals.

Raw location access -- "location 24, segment 1, set it to 45" -- needs the
manual open beside you and gives no protection against typing a value the panel
will not take. The manuals already name every feature bit and every numerical
segment, and state the valid range for most of them, so the tree is generated
rather than curated by hand.

Two settings shapes, matching the two data types on the wire:

    bit      one of eight in a feature-selection segment, on or off
    numeric  a whole segment holding a number, with a range where the manual
             states one

Each gets a slug taken from the manual's own wording, so `config set quick-arm
off` reaches location 23 segment 1 bit 1 without anyone needing to know that.
"""

import re
import sys

sys.path.insert(0, "tools")
import importlib.util
_spec = importlib.util.spec_from_file_location("loc", "tools/extract_locations.py")
_loc = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_loc)


def slug(text, used, prefix=""):
    """prefix survives the trimming below: "a3-" in front of an area-3 option
    is the part that tells it from the other seven areas' identical ones."""
    if prefix:
        rest = slug(text, set(), "")
        while len(prefix + rest) > 28 and "-" in rest:
            rest = rest.split("-", 1)[1]
        s = (prefix + rest)[:28].strip("-")
        base, n = s, 2
        while s in used:
            s = "%s-%d" % (base[:26], n)
            n += 1
        used.add(s)
        return s
    s = text.lower()
    s = re.sub(r"\(.*?\)", " ", s)
    s = re.sub(r"\b(on|if|enables?|the|a|an|is|to|for|of|in|when|and|upon|during)\b", " ", s)
    s = re.sub(r"[^a-z0-9]+", "-", s).strip("-")
    words = [w for w in s.split("-") if w]
    # The distinguishing word is usually last ("keypad sounds for expander
    # troubled"), so drop from the front when trimming rather than the back.
    while len("-".join(words)) > 28 and len(words) > 2:
        words.pop(0)
    s = "-".join(words)[:28].strip("-") or "setting"
    base, n = s, 2
    while s in used:
        s = "%s-%d" % (base[:26], n)
        n += 1
    used.add(s)
    return s


def numeric_segments(text, heading_re):
    """(location, segment) -> (name, min, max) for numerical segments.

    Two passes. Manuals name a location twice -- a heading line and a
    description line, both starting "Location 24" -- so a single pass that
    guessed a name whenever a block had no segment headings would take the
    heading block's name and then refuse the real one. Segments first,
    everywhere; only then fill in locations that genuinely have none.
    """
    out = {}
    blocks = []
    for block in re.split(heading_re, text):
        m = re.match(r"\s*Location (\d+)", block, re.I)
        if not m:
            continue
        loc = int(m.group(1))
        blocks.append((loc, block))

        for sm in re.finditer(r"^Segment (\d+)\s*[-–]\s*(.+?)(?:\.|$)", block, re.M):
            seg, desc = int(sm.group(1)), sm.group(2)
            # "Default is 30, valid entries 30 to 255 seconds" usually follows
            # the heading rather than sitting on it, so look past the sentence.
            # Stop at the next segment heading: overrunning into it picked up
            # the neighbour's range, which is worse than having none.
            window = block[sm.start():sm.start() + 260]
            nxt = re.search(r"\n\s*Segment \d+\s*[-–]", window)
            if nxt:
                window = window[:nxt.start()]
            rng = (re.search(r"valid entries\s+(\d+)\s+to\s+(\d+)", window, re.I)
                   or re.search(r"(\d+)\s+to\s+(\d+)", window))
            lo, hi = (int(rng.group(1)), int(rng.group(2))) if rng else (0, 255)
            if hi > 255 or lo > hi:
                lo, hi = 0, 255
            name = re.split(r",|\bProgram\b", desc)[0]
            name = re.sub(r"\s+", " ", name).strip(" .-")
            if name:
                out.setdefault((loc, seg), (name[:44], lo, hi))

    # Single-segment locations describe the value in their own paragraph and
    # never write a "Segment 1 -" heading at all.
    have = {loc for (loc, _) in out}
    for loc, block in blocks:
        if loc in have:
            continue
        hm = re.match(r"\s*Location \d+\s*[-–]\s*(.+?)(?:\n|$)", block, re.I)
        if not hm:
            continue
        rng = re.search(r"(\d+)\s+to\s+(\d+)", block[:400])
        lo, hi = (int(rng.group(1)), int(rng.group(2))) if rng else (0, 255)
        if hi > 255 or lo > hi:
            lo, hi = 0, 255
        nm = re.sub(r"\s+", " ", hm.group(1)).strip(" .-")
        if nm:
            out[(loc, 1)] = (nm[:44], lo, hi)
    return out


def build(model, manual, bits, numerics, descs, cats=None, catlist=None,
          bitmask_values=False):
    """cats: the range list from parse_categories; catlist: filled with the
    ordered category names so the emitter can index into them."""
    used = set()
    rows = []
    covered = set()

    order = []

    def cat_of(loc):
        name = _loc.categorise(loc, descs.get(loc, ("", 0, 0))[0], cats or [])
        if name not in order:
            order.append(name)
        return order.index(name)

    for (loc, seg, bit) in sorted(bits):
        text = bits[(loc, seg, bit)]
        am = re.match(r"Area (\d) (.+)", text) if bitmask_values else None
        sl = slug(am.group(2), used, "a%s-" % am.group(1)) if am else slug(text, used)
        rows.append((loc, seg, bit, 0, 1, cat_of(loc), sl, text))
        covered.add(loc)
    for (loc, seg) in sorted(numerics):
        if descs.get(loc) and descs[loc][2] != 2 and not (
                bitmask_values and not any(k[0] == loc for k in bits)):
            # The location is feature bits; this heading is not a value. Unless
            # the parser named its segments as whole bitmasks on purpose --
            # the Reliance's repeated area tables, whose bits live elsewhere.
            continue
        name, lo, hi = numerics[(loc, seg)]
        rows.append((loc, seg, 0, lo, hi, cat_of(loc), slug(name, used), name))
        covered.add(loc)

    # Anything the manual names as a location but never breaks down -- ranges
    # described as a pattern, and the handful whose prose defeats the parser --
    # still gets one entry per segment, so every documented location is
    # reachable by name rather than only by number. Per-segment rather than
    # per-bit: expanding every bit of every one of these would be thousands of
    # near-identical strings, and `prog bit` edits individual bits anywhere.
    for loc in sorted(descs):
        if loc in covered:
            continue
        name, segs, kind = descs[loc]
        for seg in range(1, segs + 1):
            label = name if segs == 1 else "%s segment %d" % (name, seg)
            rows.append((loc, seg, 0, 0, 255, cat_of(loc), slug(label, used), label[:44]))

    if catlist is not None:
        catlist.extend(order)
    return sorted(rows)


def guard(name):
    return ("CONFIG_NX8_TABLE_NX8" if name.endswith("nx8")
            else "CONFIG_NX8_TABLE_NX6V2")


def emit_cats(name, cats):
    print("#if %s" % guard(name))
    print("static const char *const %s[] = {" % name)
    for c in cats:
        print('    "%s",' % c.replace('"', "'"))
    print("};")
    print("#endif")


def emit(name, rows):
    print("#if %s" % guard(name))
    print("static const nx8_setting_t %s[] = {" % name)
    for loc, seg, bit, lo, hi, cat, sl, text in rows:
        text = text.replace("\\", "").replace('"', "'")
        print('    {%3d, %2d, %d, %3d, %3d, %2d, "%s", "%s"},'
              % (loc, seg, bit, lo, hi, cat, sl, text))
    print("};")
    print("#endif")


SEG_SPLIT = {
    "nx6": r"(?m)^(?=Location \d+)",
    "nx8": r"(?mi)^(?=\s*LOCATION \d+)",
    "column": r"(?mi)^(?=\s*LOCATION \d+)",
    "leader": r"(?mi)^(?=\s*LOCATION \d+)",
}


if __name__ == "__main__":
    _loc.PARSERS.update({"nx6": _loc.parse_nx6, "nx8": _loc.parse_nx8,
                         "column": _loc.parse_column, "leader": _loc.parse_leader})

    for panel in _loc.PANELS:
        key, name, path, parser, family = panel
        if key == "r128" and _loc.emit_saved_r128_block("static const char *const s_cat_r128[] = {"):
            print()
            continue
        text, descs, bits, cats = _loc.load(panel)

        order = []
        if parser == "r128":
            numerics = _loc.load_r128(text)[3]
            bits = {k: v for k, v in bits.items() if k[0] not in _loc.R128_NAMES_ONLY}
        else:
            numerics = numeric_segments(text, SEG_SPLIT[parser])
        rows = build(key, text, bits, numerics, descs, cats, order,
                     bitmask_values=(parser == "r128"))

        print("#if %s" % _loc.guard_for(key))
        print("static const char *const s_cat_%s[] = {" % key)
        for c in order:
            print('    "%s",' % c.replace('"', "'"))
        print("};")
        print("static const nx8_setting_t s_set_%s[] = {" % key)
        for loc, seg, bit, lo, hi, cat, sl, txt in rows:
            print('    {%3d, %2d, %d, %3d, %3d, %2d, "%s", "%s"},'
                  % (loc, seg, bit, lo, hi, cat, sl, txt.replace('"', "'")))
        print("};")
        print("#endif")
        print()
