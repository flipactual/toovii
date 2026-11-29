#!/usr/bin/env bash
# One-time setup of an ARM64 Ubuntu VM (tested: UTM, Ubuntu 26.04 "resolute")
# to run Jieli's x86-64 Linux toolchain through qemu-user + binfmt.
# Needs sudo and internet. Tarballs are free downloads from Jieli (~65 MB total):
#   https://pkgman.jieliapp.com/s/linux-toolchain   -> save as jieli-toolchain.tar.xz
#   https://jl-update.oss-cn-shenzhen.aliyuncs.com/jieli-linux-post-build-tools-20260923.1.tar.xz
#                                                   -> save as jieli-post-build.tar.xz
# Usage: setup-arm64-vm.sh <dir with both tarballs>
set -euo pipefail
DL=${1:?usage: $0 <download dir>}
HERE=$(cd "$(dirname "$0")" && pwd)
echo "a1545cddbc451a06bac43eb5cd96d831470c42a97c5c0b1f98879a20fc7647bd  $DL/jieli-toolchain.tar.xz" | sha256sum -c -
echo "6949d48c4cd82e274d7943d4ca67f214593fdb4f699ef9f51c2ecc78125ab739  $DL/jieli-post-build.tar.xz" | sha256sum -c -

sudo apt-get update
sudo apt-get install -y git make python3 qemu-user qemu-user-binfmt   # 26.04 has no qemu-user-static

# toolchain -> /opt/jieli/{common,pi32v2,...}; post-build tools -> /opt/jieli/post-build
sudo mkdir -p /opt/jieli/post-build
sudo tar -xJf "$DL/jieli-toolchain.tar.xz" -C /opt/jieli --strip-components=1
sudo tar -xJf "$DL/jieli-post-build.tar.xz" -C /opt/jieli/post-build --strip-components=1

# amd64 libs in a sysroot (not dpkg multiarch: the host glibc would have to match the archive's amd64 glibc)
. /etc/os-release
sudo python3 -I "$HERE/mk-x86-sysroot.py" "$VERSION_CODENAME" /opt/jieli/x86_64-sysroot
echo 'export QEMU_LD_PREFIX=/opt/jieli/x86_64-sysroot' | sudo tee /etc/profile.d/jieli-qemu.sh
export QEMU_LD_PREFIX=/opt/jieli/x86_64-sysroot

/opt/jieli/pi32v2/bin/clang --version | head -1
/opt/jieli/post-build/ufw_maker 2>&1 | head -1
echo "OK. New shells pick up QEMU_LD_PREFIX from /etc/profile.d/jieli-qemu.sh"
