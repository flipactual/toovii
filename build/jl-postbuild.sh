#!/usr/bin/env bash
# Linux replacement for the BR28 SDK's post-build step.
# The SDK's generated download.sh calls Jieli-internal tools (/opt/utils/strip-ini,
# host-client) that aren't public; this does the same as download.sh + the Windows
# download/soundbox/download.bat, using Jieli's public Linux post-build tools.
# Usage: jl-postbuild.sh <sdk dir>   (after `make` has produced cpu/br28/tools/sdk.elf)
# JL_KEY=<file.key> picks the chip-key file (default: the SDK's dev key AC69XX.key, chip key 0xB50F).
set -euo pipefail
export LC_ALL=C.UTF-8
SDK=$(cd "${1:?usage: $0 <sdk dir>}" && pwd)
TC=${JL_TOOLCHAIN:-/opt/jieli}
BIN=$TC/pi32v2/bin
PB=${JL_POSTBUILD:-$TC/post-build}
KEY=${JL_KEY:+$(cd "$(dirname "$JL_KEY")" && pwd)/$(basename "$JL_KEY")}
cd "$SDK/cpu/br28/tools"

# 1. sdk.elf -> app.bin (same sections, same order as download.sh)
"$BIN/objdump" -D -address-mask=0x7ffffff -print-imm-hex -print-dbg -mcpu=r3 sdk.elf > sdk.lst
for s in text:text data:data moveable_slot:mov_slot data_code:data_code overlay_aec:aec overlay_aac:aac ps_ram_data_code:psram_data_code; do
  "$BIN/objcopy" -O binary -j ".${s%%:*}" sdk.elf "${s##*:}.bin"
done
"$BIN/objdump" -section-headers -address-mask=0x7ffffff sdk.elf
cat text.bin data.bin mov_slot.bin data_code.bin aec.bin aac.bin psram_data_code.bin > app.bin
rm -f text.bin data.bin mov_slot.bin data_code.bin aec.bin aac.bin psram_data_code.bin
cp ./effect_file/music_base.bin eq_cfg_hw.bin

# 2. strip-ini stand-in: drop the blank lines the C preprocessor left behind
sed -i '/^[[:space:]]*$/d' isd_config.ini

# 3. download.bat: pack flash image, then .fw -> update.ufw
cd download/soundbox
cp ../../script.ver ../../tone.cfg ../../p11_code.bin ../../br28loader.bin ../../ota.bin .
"$PB/isd_download" ../../isd_config.ini -tonorflash -dev br28 -boot 0x120000 -div8 -wait 300 \
  -uboot ../../uboot.boot -app ../../app.bin -res tone.cfg ../../cfg_tool.bin ../../eq_cfg_hw.bin p11_code.bin \
  -uboot_compress -key "${KEY:-AC69XX.key}" || true   # exits non-zero with "Device Offline" (no USB dongle); the .fw is already written
test -s jl_isd.fw
# (download.bat also adds ../../ota.bin here; isd_download 4.2.81 already embeds it, and re-adding
#  makes the .ufw differ from the Windows-built one shipped in the SDK, so skip it)
"$PB/fw_add" -noenc -fw jl_isd.fw -add script.ver -out jl_isd.fw
"$PB/ufw_maker" -fw_to_ufw jl_isd.fw
mv -f jl_isd.ufw update.ufw
rm -f script.ver tone.cfg p11_code.bin br28loader.bin
ls -la "$PWD/update.ufw" "$PWD/jl_isd.fw"
