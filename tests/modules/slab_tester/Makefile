#	$NetBSD$

.include <bsd.own.mk>

KMOD=		slab_tester
KMODULEDIR=	${TESTSBASE}/modules/${KMOD}

SRCS=		slab_tester.c

# Set SLAB_TEST_LINUXKPI=618 to select the DRM 6.18 shadow headers.
SLAB_TEST_LINUXKPI?=56
_BSDDIR=	${NETBSDSRCDIR}/sys/external/bsd
.if ${SLAB_TEST_LINUXKPI} == 618
CPPFLAGS+=	-I${_BSDDIR}/drm2/drm618/include
.elif ${SLAB_TEST_LINUXKPI} != 56
.error SLAB_TEST_LINUXKPI must be 56 or 618
.endif
CPPFLAGS+=	-I${_BSDDIR}/drm2/include -I${_BSDDIR}/common/include

ATFFILE=	no
NOMAN=		# defined

.include <bsd.test.mk>
.include <bsd.kmodule.mk>
