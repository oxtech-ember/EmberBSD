#	$NetBSD: Makefile.inc,v 1.7 2020/01/27 22:08:08 ad Exp $

# objects built from assembler sources
SRCS+=	bcopy.S ffs.S memcpy.S memmove.S memset.S swab.S
NO_SRCS+= bzero.c

# The SSE2 versions from FreeBSD (see simd/amd64_archlevel.h for
# the alias bindings).  The integer ones in common/lib/libc/arch/x86_64/string and
# strncmp.S here are for the kernel and the dynamic loader, which must not
# touch the vector registers.
SIMD_STRING=	bcmp memccpy memchr memcmp memrchr stpcpy stpncpy strcat \
		strchrnul strcmp strcspn strlcpy strlen strncmp strrchr strspn
SIMD_STRING_C=	strcpy strchr strlcat strncat strncpy strnlen

SIMD_STRINGDIR:=	${.PARSEDIR}/simd

CPPFLAGS.strcspn_simd.S+=	-DARCHLEVEL_NO_BASELINE
CPPFLAGS.strspn_simd.S+=	-DARCHLEVEL_NO_BASELINE

# Names that only libc itself uses.
SIMD_HIDDEN=	memccpy memchr stpcpy stpncpy strchrnul strcspn strlcpy

.for f in ${SIMD_STRING}
SRCS+=		${f}_simd.S
CLEANFILES+=	${f}_simd.S
CPPFLAGS.${f}_simd.S+=	-I${SIMD_STRINGDIR}
${f}_simd.S: ${SIMD_STRINGDIR}/${f:S/bcmp/memcmp/}.S \
    ${SIMD_STRINGDIR}/amd64_archlevel.h
	${_MKTARGET_CREATE}
	{ \
	${"${f}" == "bcmp":?echo '#define memcmp bcmp';:} \
	echo '#include "${SIMD_STRINGDIR}/${f:S/bcmp/memcmp/}.S"'; \
	${"${SIMD_HIDDEN:M${f}}" != "":?echo '	.hidden __${f}';:} \
	${"${f}" == "strlcpy":?echo 'STRONG_ALIAS(_strlcpy, __strlcpy)';:} \
	} > ${.TARGET}
.endfor

SRCS+=		${SIMD_STRING_C:=_simd.c}
NO_SRCS+=	${SIMD_STRING:=.c} ${SIMD_STRING_C:=.c}
