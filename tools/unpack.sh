#!/usr/bin/env bash
# Reproduce the Tiivoo-2 firmware decrypt/unpack.
# Usage: ./tools/unpack.sh /path/to/tiivoo.ufw [outdir]
set -euo pipefail
UFW="${1:?usage: unpack.sh <tiivoo.ufw> [outdir]}"
OUT="${2:-/tmp/tiivoo_unpack}"
HERE="$(cd "$(dirname "$0")" && pwd)"

WORK="$(mktemp -d)"
git clone --depth 1 https://github.com/kagaimiq/jl-misctools "$WORK/jl-misctools"
cp "$HERE/crcmod.py" "$WORK/jl-misctools/firmware/crcmod.py"   # pure-python shim; crcmod C wheel won't build on bare ARM
python3 -m pip install --quiet pyyaml

cd "$WORK/jl-misctools/firmware"
python3 fwunpack_newfw.py "$UFW" --dirname "$OUT"
echo "Unpacked to: $OUT"
echo "Chip key + layout: $OUT/jlfw.yaml"
