#!/bin/sh
# Rebuild the programming tables from the manuals.
#
# The extracted text in docs/manuals/txt/ is what the generators read; it is
# vendored rather than produced on the fly because pdftotext output shifts
# between versions, and a table you cannot reproduce is not generated, it is
# hand-written with extra steps.
set -e
cd "$(dirname "$0")/.."
OUT=components/nx8_panel/nx8_prog_table.c

sed -n '1,12p' "$OUT" > "$OUT.new"
python3 tools/extract_settings.py >> "$OUT.new"
python3 tools/extract_locations.py >> "$OUT.new"
sed -n '/^const nx8_prog_desc_t \*nx8_prog_describe/,$p' "$OUT" >> "$OUT.new"
mv "$OUT.new" "$OUT"
echo "regenerated $OUT"
