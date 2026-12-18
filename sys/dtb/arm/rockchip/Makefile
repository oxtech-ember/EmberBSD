#	$NetBSD: Makefile,v 1.3 2026/03/31 20:24:21 yurix Exp $

# Important: Regenerate dtb set lists by running 'make update-sets' in
# sys/arch/dtb after changing this file.

DTSSUBDIR=	rockchip
.if !empty(MACHINE_ARCH:Mearmv7*)
DTSMAKEVARS=	CONFIG_ARCH_ROCKCHIP=y
.endif
DTSFILESCMD=	${MAKE} -C ${ARCHDTSDIR}/${DTSSUBDIR} ${DTSMAKEVARS} -v dtb-y
DTS=		${DTSFILESCMD:sh}

.if !empty(MACHINE_ARCH:Mearmv7*)
DTS+=		rk3506b-luckfox-lyra-zero-w.dts
.endif

.include <bsd.dtb.mk>
