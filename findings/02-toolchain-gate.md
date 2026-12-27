# Finding 02 — Toolchain gate: SDK builds on ARM64 Linux

> The SDK test build described here (`board/`, `build/build.sh`, `build/jl-postbuild.sh`, the key file, `tools/stock_loader.py`) was dropped for a patch on stock firmware (see 06) and removed from the repo. Last commit with it: `5bf9960`.

Date: 2026-11-29.

**Bottom line: GO.** The stock Jieli AC701N/BR28 soundbox SDK
(`apps/soundbox/board/br28/board_jl701n_demo`) builds from source to a
`update.ufw` on the ARM64 Ubuntu VM, using Jieli's free x86-64 Linux toolchain
under qemu-user. No Windows, no paid tools.

## What we used

| piece | source | notes |
|---|---|---|
| SDK | github.com/UWINGS-KUNYI/ac701n_soundbox @ `f8eeea1` (2026-03-02) | GitHub mirror of gitcode.com/yunthinker/AC701N_Soundbox_SDK (the official one; Jieli-Tech's GitHub has no AC701N repo). 573 C files. |
| Compiler | `jieli-linux-toolchains-20260730.1` from `https://pkgman.jieliapp.com/s/linux-toolchain` | 26 MB, sha256 `a1545cdd…47bd`. clang 4.0.1, pi32v2. x86-64 ELF, needs libc/libstdc++/libgcc only. |
| Packers | `jieli-linux-post-build-tools-20260923.1.tar.xz` from `jl-update.oss-cn-shenzhen.aliyuncs.com` | 39 MB, sha256 `6949d48c…b739`. `isd_download` 4.2.81 (static), `fw_add`, `ufw_maker` 1.1.14 (dynamic, need `libEGL.so.1`). |

Both downloads are free and need no account. The cloud sandbox can't reach
Jieli's hosts, so they were fetched on the Mac.

## Results

| host | emulation | wall time | output |
|---|---|---|---|
| Cloud, x86-64, 4 cores | none | 41 s clean build + ~10 s packing | `update.ufw` 2,235,392 B |
| UTM VM, Ubuntu 26.04 ARM64, 6 cores, 3 GB | qemu-user 10.2 binfmt + amd64 sysroot | 3 m 35 s (`make -j6`) + ~10 s packing | `update.ufw` 2,235,456 B; `sdk.elf` sha256 `dc6698bd…` (differs from the SDK's checked-in prebuilt, so a real rebuild) |

Only warnings: `LLVM gold plugin: stack size limit exceeded` (normal for this SDK).

Sanity check: our `update.ufw` unpacks cleanly with `tools/unpack.sh`
(jl-misctools) — full JLFS with `app.bin`, `uboot.boot`, `ota`, tones, `cfg_tool.bin`.

## Gotchas (all solved in `build/`)

1. **The SDK's Linux post-build is broken by design.** `make` compiles and links,
   then runs `download.sh`, which is Jieli-internal: wrong working dir,
   `/opt/utils/strip-ini`, and `host-client` (ships files to a Windows box).
   → `build/jl-postbuild.sh` does the same steps as the Windows
   `download/soundbox/download.bat` with the public Linux packers.
2. `isd_download` packs the image then tries to flash over USB; it exits non-zero
   with `Device Offline`. The `.fw` is already written — ignore it.
3. `isd_download` 4.2.81 already embeds `ota.bin`; the `.bat`'s
   `fw_add -add ota.bin` then fails with "file already exists". Skipped.
4. `fw_add`/`ufw_maker` print Chinese messages; set `LC_ALL=C.UTF-8`.
5. Ubuntu 26.04 has no `qemu-user-static`; use `qemu-user` + `qemu-user-binfmt`.
6. dpkg multiarch (`:amd64`) didn't work on the VM: the archive no longer had amd64
   glibc at the VM's exact version. → `build/mk-x86-sysroot.py` unpacks the amd64
   libs (42 pkgs, ~200 MB) into `/opt/jieli/x86_64-sysroot`, used via `QEMU_LD_PREFIX`.
7. Linking opens many files: `ulimit -n 8192`.
8. **The VM had no internet** (reaches the Mac but nothing beyond; UTM network
   sharing looks broken). Packages and the SDK were fetched on the Mac and copied
   over with scp. Worth fixing before the next round.

## How to build

```sh
# once, in the VM (needs the two tarballs in ~/jl):
build/setup-arm64-vm.sh ~/jl
# each build:
build/build.sh            # clones the SDK to ~/jl/ac701n_soundbox if missing
# -> ~/jl/ac701n_soundbox/sdk/cpu/br28/tools/download/soundbox/update.ufw
```

## Not done / next

- **Chip key — done.** The SDK's dev key file (`AC69XX.key`) gives chip key
  0xB50F. `build/tiivoo-3496.key` (made with jl-misctools `keyfile/keyfgen.py`,
  parsed back as `0x3496`) is now the default in `build/build.sh`
  (`JL_KEY=` overrides). Rebuilt `update.ufw` unpacks with **chip-key 13462 =
  0x3496**, matching the Tiivoo-2's stock firmware; sha256 `b87a1d97…9c0e`
  (cloud build; the image embeds build-time data, so hashes vary per build).
- Not flashed. Next gate is still finding 01's #3: confirm a hand-built
  CRC-valid `.ufw` is accepted from SD.
- Not byte-compared with a Windows build.
