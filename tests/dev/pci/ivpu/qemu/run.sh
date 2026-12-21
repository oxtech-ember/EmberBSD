#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
#
# Test the ivpu module in an amd64 guest with the ivpu-fake QEMU device.
# The host is an EmberBSD system with NVMM, or any host with TCG.
# No NPU is necessary.  Required environment:
#
#   WORK      directory for all output
#   QEMU_SRC  unpacked QEMU 11.1 source (the script adds the device to it)
#   DESTDIR   amd64 sysroot with headers and libraries, to build ivputest
#   SETS      release directory with the amd64 base.tar.xz and etc.tar.xz
#   KERNEL    amd64 GENERIC kernel
#   MODULE    ivpu.kmod built for that kernel
#
# Optional: CC (clang), MAKEFS (nbmakefs), GPT (nbgpt), PYTHON (python3),
# OVMF (UEFI firmware code file), JOBS (8), ACCEL (nvmm), EXTRA (a
# directory with run.sh and its files, for one more guest with a started NPU),
# MAKEDEV_FILE (a MAKEDEV script that the guest must use for ivpu0).
# On a host with PaX MPROTECT, use ACCEL=tcg,split-wx=on.
set -eu

: "${WORK:?}" "${QEMU_SRC:?}" "${DESTDIR:?}" "${SETS:?}" "${KERNEL:?}" "${MODULE:?}"
CC=${CC:-clang}
MAKEFS=${MAKEFS:-nbmakefs}
GPT=${GPT:-nbgpt}
OVMF=${OVMF:-/usr/pkg/share/qemu/edk2-x86_64-code.fd}
PYTHON=${PYTHON:-python3}
JOBS=${JOBS:-8}
ACCEL=${ACCEL:-nvmm}
here=$(cd "$(dirname "$0")" && pwd)
top=$(cd "$here/../../../../.." && pwd)
mkdir -p "$WORK"

# QEMU with the test device.
qemu=$WORK/qemu-build/qemu-system-x86_64
cp "$here/ivpu-fake.c" "$QEMU_SRC/hw/misc/ivpu-fake.c"
for h in vpu_boot_api vpu_jsm_api; do
	cp "$top/sys/external/mit/intel_npu/include/$h.h" \
	    "$QEMU_SRC/hw/misc/ivpu-fake-$h.h"
done
grep -q "ivpu-fake" "$QEMU_SRC/hw/misc/meson.build" ||
    echo "system_ss.add(when: 'CONFIG_PCI', if_true: files('ivpu-fake.c'))" \
	>> "$QEMU_SRC/hw/misc/meson.build"
if [ ! -f "$WORK/qemu-build/build.ninja" ]; then
	mkdir -p "$WORK/qemu-build"
	(cd "$WORK/qemu-build" && "$QEMU_SRC/configure" \
	    --target-list=x86_64-softmmu --without-default-features \
	    --enable-tcg "--enable-${ACCEL%%,*}" --python="$PYTHON") \
	    > "$WORK/qemu-configure.log" 2>&1
fi
ninja -C "$WORK/qemu-build" -j "$JOBS" qemu-system-x86_64 \
    > "$WORK/qemu-build.log" 2>&1

# Guest programs and the synthetic firmware.
"$CC" --target=x86_64--netbsd --sysroot="$DESTDIR" -fuse-ld=lld -O2 -g \
    -Wall -Wextra -Werror -o "$WORK/ivputest" "$here/../ivputest.c"
"$PYTHON" -I "$here/mkfakefw.py" "$WORK/fake-firmware.bin"

# Guest root file system.
rm -rf "$WORK/root"
mkdir -p "$WORK/root"
for s in base etc; do
	tar -xpJf "$SETS/$s.tar.xz" -C "$WORK/root"
done
mkdir -p "$WORK/root/libdata/firmware/intel/vpu" "$WORK/root/test"
cp "$WORK/fake-firmware.bin" \
    "$WORK/root/libdata/firmware/intel/vpu/vpu_37xx_v1.bin"
cp "$WORK/ivputest" "$MODULE" "$WORK/root/test/"
# The /dev/MAKEDEV of the guest sets does not know ivpu: test the MAKEDEV
# script of this source tree (a prepared one in MAKEDEV_FILE, or one that
# the generator of the tree makes).
if [ -n "${MAKEDEV_FILE:-}" ]; then
	cp "$MAKEDEV_FILE" "$WORK/root/test/MAKEDEV"
elif [ -f "$top/etc/MAKEDEV.awk" ]; then
	NETBSDSRCDIR="$top" MACHINE=amd64 MACHINE_ARCH=x86_64 \
	    awk -f "$top/etc/MAKEDEV.awk" "$top/etc/MAKEDEV.tmpl" \
	    > "$WORK/root/test/MAKEDEV"
fi
if [ -n "${EXTRA:-}" ]; then
	cp -R "$EXTRA" "$WORK/root/test/extra"
fi
cp "$here/guest-rc" "$WORK/root/etc/rc"
echo "NAME=ivpuroot / ffs rw 1 1" > "$WORK/root/etc/fstab"
cp "$KERNEL" "$WORK/root/netbsd"
# The guest boots with UEFI and the boot loader: a kernel that QEMU loads
# itself has no symbol table, and then it cannot load a module.
rm -rf "$WORK/esp"
mkdir -p "$WORK/esp/EFI/BOOT"
cp "$WORK/root/usr/mdec/bootx64.efi" "$WORK/esp/EFI/BOOT/BOOTX64.EFI"
# The loader reads the file from the ESP or from the root file system.
printf 'consdev=com0\ntimeout=0\nmenu=test:boot NAME=ivpuroot:netbsd\n' \
    > "$WORK/esp/boot.cfg"
cp "$WORK/esp/boot.cfg" "$WORK/root/boot.cfg"
rm -f "$WORK/root.img" "$WORK/esp.img" "$WORK/disk.img"
"$MAKEFS" -t ffs -o version=2 -s 1g "$WORK/root.img" "$WORK/root" \
    > "$WORK/makefs.log" 2>&1
"$MAKEFS" -t msdos -s 64m "$WORK/esp.img" "$WORK/esp" \
    >> "$WORK/makefs.log" 2>&1
# Disk: GPT, 64 MiB ESP at 1 MiB, then the 1 GiB root at 65 MiB.
dd if=/dev/zero of="$WORK/disk.img" bs=1048576 count=0 seek=1100 2> /dev/null
"$GPT" "$WORK/disk.img" create
"$GPT" "$WORK/disk.img" add -b 2048 -s 64m -t efi -l ESP > /dev/null
"$GPT" "$WORK/disk.img" add -b 133120 -s 1g -t ffs -l ivpuroot > /dev/null
dd if="$WORK/esp.img" of="$WORK/disk.img" bs=1048576 seek=1 conv=notrunc \
    2> /dev/null
dd if="$WORK/root.img" of="$WORK/disk.img" bs=1048576 seek=65 conv=notrunc \
    2> /dev/null

# Run one guest.  $1 = test mode, $2 = device properties.
run() {
	printf '%-512s' "$1" > "$WORK/mode-$1.img"
	log=$WORK/console-$1.log
	rm -f "$log"
	timeout 900 "$qemu" -M q35 -accel "$ACCEL" -smp 2 -m 1024 \
	    -display none -monitor none -no-reboot -snapshot \
	    -serial "file:$log" \
	    -drive "if=pflash,format=raw,readonly=on,file=$OVMF" \
	    -drive "if=none,id=d0,format=raw,file=$WORK/disk.img" \
	    -device virtio-blk-pci,drive=d0 \
	    -drive "if=none,id=d1,format=raw,file=$WORK/mode-$1.img" \
	    -device virtio-blk-pci,drive=d1 \
	    -device "ivpu-fake${2:+,$2}" 2> "$WORK/device-$1.log" || true
	if grep -q "IVPU-TEST: PASS $1:" "$log" &&
	    grep -q "IVPU-DONE: 0" "$log" &&
	    ! grep -Eq "IVPU-TEST: FAIL|panic:" "$log"; then
		echo "PASS $1"
	else
		echo "FAIL $1 (see $log)"
		return 1
	fi
}

# The guests are independent: run them at the same time.
run all & p1=$!
run nofirmware & p2=$!
run bootfail boot-fail=on & p3=$!
run noreset no-reset=on & p4=$!
run auto & p6=$!
run autofail & p7=$!
p5=
if [ -n "${EXTRA:-}" ]; then
	run extra & p5=$!
fi
failed=0
for p in $p1 $p2 $p3 $p4 $p6 $p7 $p5; do
	wait "$p" || failed=1
done
exit $failed
