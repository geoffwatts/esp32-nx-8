#!/bin/sh
# Rebuild the programming tables from the manuals.
#
# NetworX text inputs are checked in. The Hills data is reused until the
# local manual text is provided. See docs/manuals/SOURCES.md.
set -e
cd "$(dirname "$0")/.."
OUT=components/nx8_panel/nx8_prog_table.c

sed -n '1,13p' "$OUT" > "$OUT.new"
python3 tools/extract_settings.py >> "$OUT.new"
python3 tools/extract_locations.py >> "$OUT.new"
echo >> "$OUT.new"
sed -n '/^const nx8_prog_desc_t \*nx8_prog_describe/,$p' "$OUT" >> "$OUT.new"
mv "$OUT.new" "$OUT"
echo "regenerated $OUT"
