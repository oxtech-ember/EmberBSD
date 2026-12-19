#	$NetBSD$

.include "../Makefile.inc"

.PATH:	${S}/dev/pci/ivpu

KMOD=	ivpu

SRCS=	ivpu.c ivpu_fw.c ivpu_fwimage.c ivpu_hw.c ivpu_ipc.c ivpu_job.c
SRCS+=	ivpu_mem.c ivpu_mmu.c ioconf.c

WARNS=	5

.include <bsd.kmodule.mk>
