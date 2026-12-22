# A/B slot selector for the vendor U-Boot 2018.05 of the Allwinner A133.
# Install it as a legacy script image on the FAT ESP. The environment runs it
# with "source" and keeps "run boot_normal" after it as the factory path.
#
# This U-Boot has no hush parser. It has no "if". A false "itest" stops a
# "run" list, so each condition is the first part of a list. Each variable
# holds one command.
setenv ember_dev '@ESP@'
setenv ember_slot
setenv ember_c
setenv ember_trial no
setenv ember_ok no
setenv ember_armed no

# One-byte marker files. A marker is valid only when its size is 1.
setenv e_good 'fatload ${ember_dev} @MARKER_ADDRESS@ osgood.dat 2'
setenv e_back 'fatload ${ember_dev} @MARKER_ADDRESS@ osback.dat 2'
setenv e_next 'fatload ${ember_dev} @MARKER_ADDRESS@ osnext.dat 2'
setenv e_one 'itest.l ${filesize} == 1'
setenv e_isa 'itest.b *@MARKER_ADDRESS@ == 0x41'
setenv e_isb 'itest.b *@MARKER_ADDRESS@ == 0x42'
setenv e_sa 'setenv ember_slot A'
setenv e_sb 'setenv ember_slot B'
setenv e_ca 'setenv ember_c A'
setenv e_cb 'setenv ember_c B'
setenv e_none 'itest.s x${ember_slot} == x'
setenv e_have 'itest.s x${ember_slot} != x'
run e_good e_one e_isa e_sa
run e_good e_one e_isb e_sb
run e_none e_back e_one e_isa e_sa
run e_none e_back e_one e_isb e_sb

# A trial starts only after the script has used up its request.
run e_have e_next e_one e_isa e_ca
run e_have e_next e_one e_isb e_cb
setenv e_hc 'itest.s x${ember_c} != x'
setenv e_diff 'itest.s x${ember_c} != x${ember_slot}'
setenv e_dash 'mw.b @MARKER_ADDRESS@ 2d 1'
setenv e_write 'fatwrite ${ember_dev} @MARKER_ADDRESS@ osnext.dat 1'
setenv e_zero 'mw.b @MARKER_ADDRESS@ 0 1'
setenv e_isd 'itest.b *@MARKER_ADDRESS@ == 0x2d'
setenv e_trial 'setenv ember_trial yes'
setenv e_take 'setenv ember_slot ${ember_c}'
run e_have e_hc e_diff e_dash e_write e_zero e_next e_one e_isd e_take e_trial

# Load an Android boot header, the slot kernel and the device tree of this
# tablet. The header fixes the kernel size at 32 MiB, so the offsets are
# constant: header at 0x45000000, kernel at +0x800, tree at +0x2000800.
setenv e_hdr 'fatload ${ember_dev} 0x45000000 a133-boot.hdr'
setenv e_ka 'fatload ${ember_dev} 0x45000800 netbsd.img'
setenv e_kb 'fatload ${ember_dev} 0x45000800 os-b/netbsd.img'
setenv e_small 'itest.l ${filesize} < 0x2000000'
setenv e_dtb 'fatload ${ember_dev} 0x47000800 vendor.dtb'
setenv e_ra 'setenv bootargs root=NAME=@ROOT_A@'
setenv e_rb 'setenv bootargs root=NAME=@ROOT_B@'
setenv e_okset 'setenv ember_ok yes'
setenv e_isA 'itest.s x${ember_slot} == xA'
setenv e_isB 'itest.s x${ember_slot} == xB'
run e_isA e_hdr e_ka e_small e_dtb e_ra e_okset
run e_isB e_hdr e_kb e_small e_dtb e_rb e_okset

# A trial runs only with the SoC watchdog armed for a system reset. The
# kernel finds the mark in /chosen and keeps the timer until "confirm".
setenv e_ok 'itest.s ${ember_ok} == yes'
setenv e_tri 'itest.s ${ember_trial} == yes'
setenv e_wcfg 'mw.l 0x030090b4 1'
setenv e_wmode 'mw.l 0x030090b8 0xb1'
setenv e_wkick 'mw.l 0x030090b0 0x14af'
setenv e_wchk 'itest.l *0x030090b8 == 0xb1'
setenv e_armed 'setenv ember_armed yes'
setenv e_at 'fdt addr 0x47000800'
setenv e_ar 'fdt resize 4096'
setenv e_mark 'fdt set /chosen emberbsd,trial-watchdog'
setenv e_vt 'fdt addr ${fdtcontroladdr}'
setenv e_marked 'setenv ember_marked yes'
setenv ember_marked no
run e_ok e_tri e_wcfg e_wmode e_wkick e_wchk e_armed
run e_ok e_tri e_at e_ar e_mark e_marked
run e_ok e_tri e_vt e_mark

# A trial that cannot start goes back to the good slot through a reset.
setenv e_unarmed 'itest.s ${ember_armed} != yes'
setenv e_unmarked 'itest.s ${ember_marked} != yes'
setenv e_notok 'itest.s ${ember_ok} != yes'
run e_tri e_notok reset
run e_tri e_unarmed reset
run e_tri e_unmarked reset

# Restart the 16-second period immediately before the kernel.
run e_ok e_tri e_wkick
setenv e_go 'bootm 45000000'
run e_ok e_go
# "bootm" returned: a trial goes back through a reset.
run e_tri reset
