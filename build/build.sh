#!/usr/bin/env bash
# Build the AC701N/BR28 soundbox SDK (board_jl701n_demo + board/tiivoo2-sdk.patch) into update.ufw.
# Needs /opt/jieli set up (see setup-arm64-vm.sh; on x86-64 Linux just unpack the tarballs).
# Usage: build.sh [sdk checkout dir]   (default ~/jl/ac701n_soundbox)
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=${1:-$HOME/jl/ac701n_soundbox}
REV=f8eeea1ebecacb84d20f04515773528ad5616c1a   # 2026-03-02; mirror of gitcode.com/yunthinker/AC701N_Soundbox_SDK
if [ ! -d "$SRC/.git" ]; then
  git clone https://github.com/UWINGS-KUNYI/ac701n_soundbox "$SRC"
  git -C "$SRC" checkout -q "$REV"
fi
# Tiivoo-2 board changes (pins, flash mode, LCD test card); TIIVOO2_PATCH=0 builds the stock demo
PATCH=$HERE/../board/tiivoo2-sdk.patch
if [ "${TIIVOO2_PATCH:-1}" = 1 ] && ! git -C "$SRC" apply --reverse --check "$PATCH" 2>/dev/null; then
  git -C "$SRC" apply "$PATCH"
fi
[ -f /etc/profile.d/jieli-qemu.sh ] && . /etc/profile.d/jieli-qemu.sh
cd "$SRC/sdk"
ulimit -n 8192
# The SDK's Linux post-build (download.sh) calls Jieli-internal tools and always fails;
# build only the ELF here and package with our own script.
make -j"$(nproc)" pre_build && make -j"$(nproc)" cpu/br28/tools/sdk.elf
# Divoom's own update loader (stock refuses/hangs on the SDK's older one); needs the stock .ufw + jl-misctools
if [ -n "${TIIVOO_STOCK_UFW:-}" ]; then
  python3 "$HERE/../tools/stock_loader.py" "${JL_MISCTOOLS:?set JL_MISCTOOLS=<jl-misctools>/firmware}" "$TIIVOO_STOCK_UFW" "$SRC/sdk/cpu/br28/tools/ota.bin"
fi
# Tiivoo-2 chip key 0x3496 (made with jl-misctools keyfile/keyfgen.py); JL_KEY overrides
JL_KEY=${JL_KEY:-$HERE/tiivoo-3496.key} "$HERE/jl-postbuild.sh" "$SRC/sdk"
