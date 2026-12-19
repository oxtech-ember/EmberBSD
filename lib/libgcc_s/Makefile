# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The EmberBSD Project contributors.
# Developed with AI assistance.

# GCC-compatible runtime library for programs that link with -lgcc_s, for
# example the Rust standard library and prebuilt NetBSD programs. It contains
# the common Ports-prepared LLVM libunwind archive that libc also embeds. On
# amd64 and aarch64 it also contains the compiler-rt functions that NetBSD
# libgcc_s exports. It exports all of them with the GCC symbol versions. libc
# keeps its own copies, so the libc ABI does not change.

USE_SHLIBDIR=	yes
NOLINT=		# defined

LIB=		gcc_s
NOSTATICLIB=	# defined
NOPROFILE=	# defined
NOPICINSTALL=	# defined

.include <bsd.own.mk>

.if ${HAVE_LLVM_LIBGCC_S} == "yes"

SHLIB_MAJOR=	1
SHLIB_MINOR=	0

.include "${NETBSDSRCDIR}/sys/lib/libunwind/archive.mk"

# The version map is the export list. exports.amd64 and exports.aarch64 give
# the NetBSD contract that ember/tests/libgcc-s-abi.rb checks.
# --no-undefined-version makes a missing symbol a link error.
# Like GCC libgcc_s, the library has no DT_NEEDED entry for libc. bsd.lib.mk
# links gcc* libraries with -nodefaultlibs, and the run-time linker binds the
# libc symbols from the process.
# Like GCC libgcc_s, keep the library loaded: registered frames and cached
# FDEs point into it.
LDFLAGS+=	-Wl,-z,nodelete
LDFLAGS+=	-Wl,--version-script=${.OBJDIR}/libgcc_s.map
LDFLAGS+=	-Wl,--no-undefined-version
DPADD+=		libgcc_s.map
CLEANFILES+=	libgcc_s.map libgcc_s.map.tmp

# Other machines export only the unwinder.
.if ${MACHINE_CPU} == "x86_64" || ${MACHINE_CPU} == "aarch64"
.include "${.CURDIR}/builtins.mk"
.endif

.include <bsd.lib.mk>

libgcc_s.map: ${.CURDIR}/libgcc_s.map.in
	${_MKTARGET_CREATE}
	${CC} ${CPPFLAGS} -E -P -xassembler-with-cpp ${.ALLSRC} > ${.TARGET}.tmp
	mv -f ${.TARGET}.tmp ${.TARGET}
.else
.include <bsd.prog.mk> # do nothing
.endif
