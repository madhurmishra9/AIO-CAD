#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Opens DXF files AIO-CAD wrote in LibreCAD (headless `librecad dxf2pdf`, fit to page) and fails
# if LibreCAD can't print one or the page comes out blank (ADR-016, acceptance test 1).
# Needs librecad, poppler-utils (pdftoppm) and netpbm (pamsumm).
# Usage: tools/ci/librecad_check.sh OUTDIR FILE.dxf...
set -euo pipefail
out="$1"; shift
mkdir -p "$out"
export QT_QPA_PLATFORM=offscreen
status=0
for f in "$@"; do
  name="$(basename "$f" .dxf)"
  cp "$f" "$out/$name.dxf"
  if ! timeout 120 librecad dxf2pdf -a -m -o "$out/$name.pdf" "$out/$name.dxf" > "$out/$name.log" 2>&1 \
     || [[ ! -s "$out/$name.pdf" ]]; then
    echo "FAIL $f: LibreCAD didn't print it"; cat "$out/$name.log"; status=1; continue
  fi
  pdftoppm -gray -r 30 -singlefile "$out/$name.pdf" "$out/$name"
  mean="$(pamsumm -mean -brief "$out/$name.pgm")"
  # A blank page averages 255 (white); any drawing pulls it down.
  if awk -v m="$mean" 'BEGIN { exit !(m >= 254.9) }'; then
    echo "FAIL $f: LibreCAD printed a blank page (mean grey $mean)"; status=1
  else
    echo "ok   $f: LibreCAD printed it (mean grey $mean)"
  fi
done
exit $status
