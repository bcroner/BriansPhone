#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Builds what the phone boots: Linux 6.6 and an initramfs with BusyBox and the
# phone shell, all for 64-bit RISC-V.
# Needs riscv64-linux-gnu-gcc and g++ (GCC 14 or older for Linux 6.6), cmake,
# flex, bison, bc, cpio, git.
# Usage: linux/build.sh [work-dir]     (default: build/linux)
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(dirname "$HERE")
W=${1:-$ROOT/build/linux}
mkdir -p "$W" && W=$(cd "$W" && pwd)
J=$(nproc)
X=riscv64-linux-gnu-

[ -d "$W/linux" ]   || git clone -q --depth 1 --branch v6.6 https://github.com/torvalds/linux.git "$W/linux"
[ -d "$W/busybox" ] || git clone -q --depth 1 --branch 1_36_1 https://github.com/mirror/busybox.git "$W/busybox"

echo "== the phone shell"
cmake -S "$ROOT" -B "$W/shell" -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=riscv64 \
      -DCMAKE_CXX_COMPILER=${X}g++ -DCMAKE_EXE_LINKER_FLAGS=-static -DBPHONE_WINDOW=OFF >/dev/null
cmake --build "$W/shell" -j"$J"

echo "== BusyBox"
if [ ! -x "$W/busybox/busybox" ]; then
    make -C "$W/busybox" ARCH=riscv CROSS_COMPILE=$X defconfig >/dev/null
    # tc does not build against newer kernel headers
    sed -i 's/^# CONFIG_STATIC is not set/CONFIG_STATIC=y/; s/^CONFIG_TC=y/# CONFIG_TC is not set/' "$W/busybox/.config"
    make -C "$W/busybox" ARCH=riscv CROSS_COMPILE=$X -j"$J" busybox >/dev/null 2>"$W/busybox.log" || { tail "$W/busybox.log"; exit 1; }
fi

echo "== initramfs"
R=$W/root
rm -rf "$R"
mkdir -p "$R/bin" "$R/sbin" "$R/dev" "$R/proc" "$R/sys" "$R/etc" "$R/usr/share/briansphone"
cp "$W/busybox/busybox" "$W/shell/briansphone" "$R/bin/"
cp "$HERE/init" "$R/init" && chmod 755 "$R/init"
cp -r "$ROOT/shell/fonts" "$R/usr/share/briansphone/"
for a in $(tr -d '\r' < "$W/busybox/include/applets.h" 2>/dev/null | sed -n 's/^IF_[A-Z0-9_]*(APPLET[A-Z_]*(\([a-z0-9_]*\),.*/\1/p'); do ln -sf busybox "$R/bin/$a"; done
[ -e "$R/bin/sh" ] || for a in sh mount mkdir cat ls hostname uname sleep echo ps vi top grep sed awk df free dmesg; do ln -sf busybox "$R/bin/$a"; done
echo 'root:x:0:0:root:/data/home:/bin/sh' > "$R/etc/passwd"
(cd "$R" && find . | LC_ALL=C sort | cpio -o -H newc --owner 0:0 2>/dev/null | gzip -9n) > "$W/initramfs.cpio.gz"

echo "== Linux"
K="make -C $W/linux ARCH=riscv CROSS_COMPILE=$X O=$W/kbuild"
$K tinyconfig >/dev/null
(cd "$W/linux" && ARCH=riscv scripts/kconfig/merge_config.sh -m -O "$W/kbuild" "$W/kbuild/.config" "$HERE/kernel.config" >/dev/null)
$K olddefconfig >/dev/null
# Every option asked for has to have survived.
sed -n 's/^\(CONFIG_[A-Z0-9_]*=.*\)/\1/p' "$HERE/kernel.config" | while read -r o; do
    grep -qx "$o" "$W/kbuild/.config" || echo "$o"
done > "$W/dropped"
[ -s "$W/dropped" ] && { echo "The kernel dropped these options:"; cat "$W/dropped"; exit 1; }
$K -j"$J" Image >"$W/kernel.log" 2>&1 || { tail -30 "$W/kernel.log"; exit 1; }
cp "$W/kbuild/arch/riscv/boot/Image" "$W/Image"
ls -la "$W/Image" "$W/initramfs.cpio.gz"
