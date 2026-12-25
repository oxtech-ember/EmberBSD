#	$NetBSD: Makefile.inc,v 1.8 2018/04/03 21:10:27 joerg Exp $

SRCS+=		rtld_start.S mdreloc.c

# The loader binds functions while the vector registers hold their
# arguments, and rtld_start.S saves only the integer registers.  libc's
# string functions use SSE2, so link the integer ones in their place.
.PATH:		${NETBSDSRCDIR}/common/lib/libc/arch/x86_64/string
.PATH:		${NETBSDSRCDIR}/common/lib/libc/string
.PATH:		${NETBSDSRCDIR}/lib/libc/arch/x86_64/string
SRCS+=		strchr.S strcmp.S strcpy.S strlen.S strncmp.S strrchr.S
SRCS+=		memcmp.c strlcpy.c
CPPFLAGS+=	-I${NETBSDSRCDIR}/lib/libc/include

# XXX Should not be in CPPFLAGS!
CPPFLAGS+=	-fPIC

CPPFLAGS+=	-DELFSIZE=64
CPPFLAGS+=	-DRTLD_COMMON_CALL_IFUNC_RELA

LDFLAGS+=	-Wl,-e,.rtld_start
