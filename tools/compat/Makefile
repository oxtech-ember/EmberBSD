#	$NetBSD: Makefile,v 1.98 2026/10/11 20:08:24 tls Exp $

HOSTLIB=	nbcompat

.include <bsd.hostinit.mk>

SRCS=		atoll.c basename.c cdbr.c cdbw.c dirname.c \
		dprintf.c fgetln.c flock.c fparseln.c fpurge.c \
		getcap.c getline.c getmode.c getopt_long.c gettemp.c \
		heapsort.c getsubopt.c random.c \
		issetugid.c lchflags.c lchmod.c lchown.c libyywrap.c \
		md2.c md2hl.c md4c.c md4hl.c md5c.c md5hl.c \
		mi_vector_hash.c mkdtemp.c mkstemps.c \
		mkstemp.c pread.c putc_unlocked.c pwcache.c pwrite.c \
		pw_scan.c \
		raise_default_signal.c rbtree.c reallocarray.c \
		rmd160.c rmd160hl.c \
		regcomp.c regerror.c regexec.c regfree.c \
		setenv.c setgroupent.c \
		setpassent.c setprogname.c sha1.c sha1hl.c sha2.c \
		sha256hl.c sha384hl.c sha512hl.c \
		shquote.c \
		snprintb.c snprintf.c \
		strlcat.c strlcpy.c strmode.c mempcpy.c \
		strcasecmp.c strncasecmp.c strcasestr.c strndup.c strnlen.c \
		strsep.c strsuftoll.c strtonum.c strtoll.c \
		unvis.c vis.c err.c errx.c errc.c verr.c verrx.c verrc.c \
		vwarn.c vwarnx.c vwarnc.c warn.c warnx.c warnc.c \
		fts.c glob.c

.include "${.CURDIR}/listing.mk"
SRCS+=		${COMPAT_LISTING_SRCS}

.include "${.CURDIR}/efun.mk"
SRCS+=		${COMPAT_EFUN_SRCS}

.include "${.CURDIR}/filetime.mk"
SRCS+=		${COMPAT_FILETIME_SRCS}

.include "${.CURDIR}/filemeta.mk"
SRCS+=		${COMPAT_FILEMETA_SRCS}
compat_filemeta.o: ${COMPAT_FILEMETA_HEADERS}

BUILD_OSTYPE!=  uname -s

# Disable use of pre-compiled headers for Clang on Darwin.
# The legacy Apple preprocessor flag is accepted by Clang, not GNU GCC.
HOST_COMPILER_CLANG!= if ${HOST_CC} --version | grep -q -s clang; then echo yes; else echo no; fi
.if ${BUILD_OSTYPE} == "Darwin" && ${HOST_COMPILER_CLANG} == "yes"
HOST_CPPFLAGS+=	-no-cpp-precomp
.endif

# -D_FILE_OFFSET_BITS=64 produces a much more amenable `struct stat', and
# other file ops, on many systems, without changing function names.

HOST_CPPFLAGS+=	-I. -I./include -I${.CURDIR} -I${.CURDIR}/sys \
		-DHAVE_NBTOOL_CONFIG_H=1 -D_FILE_OFFSET_BITS=64

.PATH:		${.CURDIR}/../../lib/libc/cdb \
		${.CURDIR}/../../lib/libc/gen \
		${.CURDIR}/../../lib/libc/hash \
		${.CURDIR}/../../lib/libc/hash/md2 \
		${.CURDIR}/../../lib/libc/hash/md5 \
		${.CURDIR}/../../lib/libc/hash/rmd160 \
		${.CURDIR}/../../lib/libc/hash/sha1 \
		${.CURDIR}/../../lib/libc/hash/sha2 \
		${.CURDIR}/../../lib/libc/md \
		${.CURDIR}/../../lib/libc/regex \
		${.CURDIR}/../../lib/libc/stdio \
		${.CURDIR}/../../lib/libc/stdlib \
		${.CURDIR}/../../lib/libc/string \
		${.CURDIR}/../../lib/libutil \
		${.CURDIR}/../../common/lib/libc/cdb \
		${.CURDIR}/../../common/lib/libc/gen \
		${.CURDIR}/../../common/lib/libc/string \
		${.CURDIR}/../../common/lib/libc/hash/rmd160 \
		${.CURDIR}/../../common/lib/libc/hash/sha1 \
		${.CURDIR}/../../common/lib/libc/hash/sha2 \
		${.CURDIR}/../../common/lib/libc/md \
		${.CURDIR}/../../common/lib/libc/stdlib \
		${.CURDIR}/../../common/lib/libutil \
		${.CURDIR}/../../external/bsd/flex/dist/src

DPSRCS+=	defs.mk
CLEANFILES+=	config.log config.status configure.lineno *.stamp
CLEANFILES+=	config.cache.tmp
CLEANDIRFILES+=	defs.mk config.cache confdefs.h

# Get components of Berkeley DB.
_CURDIR:=	${.CURDIR}
.CURDIR:=	${_CURDIR}/../../lib/libc
.include "${.CURDIR}/db/Makefile.inc"
.CURDIR:=	${_CURDIR}

SRCS:=		${SRCS:M*.c}

.include "${.CURDIR}/parsedate.mk"
SRCS+=		${COMPAT_PARSEDATE_SRCS}
DPSRCS+=	${COMPAT_PARSEDATE_SRCS}
CLEANFILES+=	${COMPAT_PARSEDATE_SRCS}

# compat precedes tools/yacc. The caller must select an existing SDK Byacc.
.if !defined(HOST_YACC) || empty(HOST_YACC)
.error "Set HOST_YACC to the selected absolute SDK Byacc path"
.elif empty(HOST_YACC:M/*) || ${HOST_YACC:[#]} != 1
.error "Set HOST_YACC to the selected absolute SDK Byacc path"
.endif

.if ${MAKEVERBOSE} == 0
CONFIGURE_ARGS+=--silent
.endif

config.cache: include/.stamp configure nbtool_config.h.in defs.mk.in
config.cache: ${COMPAT_FILEMETA_PROBES} ${COMPAT_FILEMETA_HEADERS}
config.cache: ${COMPAT_LISTING_PROBES:@p@ probes/${p}.c @}
config.cache: compat_acl_features.h compat_native_features.h compat_native_acl.h
compat_acl.o: compat_acl_features.h compat_native_features.h compat_native_acl.h
config.cache: probes/func-mktime_z.c probes/func-timegm.c compat_parsedate_features.h
	rm -f ${.TARGET}.tmp ${.TARGET}
	CC=${HOST_CC:Q} CFLAGS=${_HOST_SELECTED_CFLAGS:Q} CPPFLAGS=${_HOST_SELECTED_CPPFLAGS:Q} \
		LDFLAGS=${_HOST_SELECTED_LDFLAGS:Q} \
		${HOST_SH} ${.CURDIR}/configure \
		--cache-file=${.TARGET}.tmp \
		${CONFIGURE_ARGS}
	mv -f ${.TARGET}.tmp ${.TARGET}

defs.mk: config.cache
	@touch ${.TARGET}

INCFILES=	nbtool_config.h compat_listing.h compat_acl.h compat_filemeta.h \
		compat_stat_time.h
INCSUBDIRS=	sys machine rpc arpa
CLEANDIRFILES+= nbtool_config.h

# CLEANDIRFILES may not contain directory names
cleandir:	cleandir.include
cleandir.include: .PHONY
		rm -rf include

include/.stamp:
	mkdir -p ${INCSUBDIRS:@d@ include/$d @}
	@touch ${.TARGET}

# Install rules

HOST_LIBDIR=	${TOOLDIR}/lib
HOST_INCSDIR=	${TOOLDIR}/include
HOST_SHAREDIR= ${TOOLDIR}/share

install:	.PHONY install.lib includes install.defs.mk

# Install lib${HOSTLIB}.a in ${TOOLDIR}/lib
install.lib: .PHONY ${HOST_LIBDIR}/lib${HOSTLIB}.a
${HOST_LIBDIR}/lib${HOSTLIB}.a: lib${HOSTLIB}.a
	${_MKTARGET_INSTALL}
	${HOST_INSTALL_DIR} ${HOST_LIBDIR}
	${HOST_INSTALL_FILE} -m ${LIBMODE} ${.ALLSRC} ${.TARGET}

.for _f in ${INCFILES}
HOST_INCINSTFILES+= ${HOST_INCSDIR}/compat/${_f}
${HOST_INCSDIR}/compat/${_f}: ${_f}
	${_MKTARGET_INSTALL}
	${HOST_COMPAT_INSTALL_FILE} ${.ALLSRC} ${.TARGET}
.endfor

.for _d in ${INCSUBDIRS}
HOST_INCINSTDIRS+= ${HOST_INCSDIR}/compat/${_d}
${HOST_INCSDIR}/compat/${_d}:
	${_MKTARGET_INSTALL}
	${HOST_INSTALL_DIR} ${.TARGET}
.endfor

# Install include files in ${TOOLDIR}/include/compat
includes: .PHONY ${HOST_INCINSTDIRS} .WAIT ${HOST_INCINSTFILES}
	@(cd include && find . -name '*.h' -print | while read f ; do \
	    ${HOST_COMPAT_INSTALL_FILE} $$f ${HOST_INCSDIR}/compat/$$f ; \
	done)


# Install defs.mk in ${TOOLDIR}/share/compat
install.defs.mk: .PHONY ${HOST_SHAREDIR}/compat/defs.mk
${HOST_SHAREDIR}/compat/defs.mk: defs.mk
	${_MKTARGET_INSTALL}
	${HOST_INSTALL_DIR} ${HOST_SHAREDIR}
	${HOST_INSTALL_DIR} ${HOST_SHAREDIR}/compat
	${HOST_COMPAT_INSTALL_FILE} ${.ALLSRC} ${.TARGET}

# bsd.hostlib.mk wants HOST_CPPFLAGS, not CPPFLAGS

HOST_CPPFLAGS+=	${CPPFLAGS}

.include <bsd.hostlib.mk>

# Use uninstalled copy of host-mkdep
HOST_MKDEP_OBJ!= cd ${.CURDIR}/../host-mkdep && ${PRINTOBJDIR}
HOST_MKDEP=	${HOST_MKDEP_OBJ}/host-mkdep
MKDEP=		${HOST_MKDEP}

parsedate.c: ${.CURDIR}/../../lib/libutil/${COMPAT_PARSEDATE_YSRCS}
	${_MKTARGET_YACC}
	${HOST_YACC:Q} ${COMPAT_PARSEDATE_YFLAGS} -o ${.TARGET} ${.ALLSRC}

# Use uninstalled copy of the install program
INSTALL_OBJ!=	cd ${NETBSDSRCDIR}/tools/binstall && ${PRINTOBJDIR}
INSTALL=	${INSTALL_OBJ}/xinstall

# Only our host xinstall implements the content-aware -C option.  Keep
# externally selected install commands and their arguments unchanged.
HOST_COMPAT_INSTALL_FILE= ${HOST_INSTALL_FILE}
.if "${INSTALL}" == "${INSTALL_OBJ}/xinstall" && \
    "${HOST_INSTALL_FILE}" == "${INSTALL} ${COPY} ${PRESERVE} ${RENAME}"
HOST_COMPAT_INSTALL_FILE+= -C
.endif

# Run "${TOOLDIR}/bin/nbmake-${MACHINE} regen" by hand after editing
# configure.ac.  See more detailed instructions in configure.ac.
regen:
	${_MKMSG_REGEN} configure nbtool_config.h.in
	cd ${.CURDIR} && ${TOOLDIR}/bin/${_TOOL_PREFIX}autoreconf \
		${${MAKEVERBOSE} >= 2 :? -v :}
