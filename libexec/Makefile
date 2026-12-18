#	$NetBSD: Makefile,v 1.65 2025/12/24 15:37:29 thorpej Exp $
#	@(#)Makefile	8.1 (Berkeley) 6/4/93
# Origin: EmberBSD optional desktop helper integration, prepared with AI assistance.

.include <bsd.own.mk>

SUBDIR= atrun ember-desktop ember-install-slot ember-os-slot \
	comsat fingerd ftpd getty httpd identd ld.aout_so \
	ld.elf_so mail.local makekey rexecd \
	rlogind rshd rpc.rstatd rpc.rusersd rpc.rwalld \
	rpc.sprayd talkd telnetd tftpd utmp_update

.if (${MKLFS} != "no")
SUBDIR+= lfs_cleanerd
.endif

.if (${MKNFS} != "no")
SUBDIR+= rpc.rquotad
.endif

.if ${MKMAKEMANDB} == "no"
SUBDIR+= getNAME makewhatis
.endif

.include <bsd.subdir.mk>
