# SPDX-License-Identifier: BSD-2-Clause
.include <bsd.own.mk>

PROG=	ember-install-slot
BINDIR=	/usr/libexec
MAN=
SRCS=	install.c pkgcheck.c merge.c modconf.c equal.c delta.c loader_files.c layout.c efi.c adopt.c adopt_check.c guard.c debugmenu.c local.c kernel.c oldservice.c
SLOTDIR=${.CURDIR}/../ember-os-slot
.PATH: ${SLOTDIR}
CPPFLAGS+= -I${SLOTDIR}
# The JSON writer of the controller.
UPDATEDIR=${.CURDIR}/../../usr.sbin/ember-update
.PATH: ${UPDATEDIR}
CPPFLAGS+= -I${UPDATEDIR}
.include "${NETBSDSRCDIR}/common/lib/libemberupdate/Makefile.inc"
SCRIPTS= stage-ffs stage-packages stage-adopt
SCRIPTSNAME_stage-packages=ember-stage-packages
SCRIPTSNAME_stage-ffs=ember-stage-ffs
SCRIPTSNAME_stage-adopt=ember-stage-adopt
SCRIPTSDIR=/usr/libexec
LDADD+=	-lutil
DPADD+=	${LIBUTIL}
.include <bsd.prog.mk>
