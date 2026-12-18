# SPDX-License-Identifier: BSD-2-Clause
# The evbarm kernel_noload payload starts 64 bytes after its uImage header.
# Its entry point must have the same low 20 address bits as 0x80000040.
setenv bootargs root=NAME=netbsd-root
if test -n "${ember_slot}"; then
    if test -z "${ember_root}"; then exit 1; fi
    setenv bootargs "root=NAME=${ember_root}"
    if test "${ember_slot}" = B; then
        setenv prefix "${prefix}os-b/"
    elif test "${ember_slot}" != A; then
        exit 1
    fi
fi
if test "${ember_trial}" = yes; then
    if test -z "${ember_slot}"; then exit 1; fi
    # Configure RK3506 wdt0 (24 MHz) for a ~22-second system-reset handoff.
    mw.l 0xff260004 0x0d
    mw.l 0xff26000c 0x76
    mw.l 0xff260000 0x01
    if itest.l *0xff260000 != 0x01; then exit 1; fi
fi
if test -z "${fdtfile}"; then exit 1; fi
load ${devtype} ${devnum}:${distro_bootpart} ${fdt_addr_r} ${prefix}dtb/${fdtfile} || exit 1
fdt addr ${fdt_addr_r} || exit 1
fdt resize 8192 || exit 1
load ${devtype} ${devnum}:${distro_bootpart} 0x02000000 ${prefix}netbsd.ub || exit 1
if test "${ember_trial}" = yes; then
    if test -z "${ember_slot}"; then exit 1; fi
    fdt set /chosen emberbsd,trial-watchdog || exit 1
    mw.l 0xff26000c 0x76
fi
bootm 0x02000000 - ${fdt_addr_r}
