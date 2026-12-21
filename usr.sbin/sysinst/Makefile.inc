#	$NetBSD: Makefile.inc,v 1.56 2026/07/12 20:07:45 martin Exp $
#
# Makefile for sysinst

.if exists(${.CURDIR}/../../../Makefile.inc)
.include "${.CURDIR}/../../../Makefile.inc"
.endif

PROG=		sysinst
MAN=		sysinst.8

WARNS=		4

SRCS+=	menu_defs.c msg_defs.c main.c install.c upgrade.c \
	wizard.c wizard_ui.c wizard_console.c txtwalk.c run.c factor.c net.c disks.c disks_lfs.c util.c geom.c \
	label.c target.c md.c sizemultname.c configmenu.c checkrc.c \
	disklabel.c partitions.c part_edit.c

SRCS+=	${MD_OPTIONS:MAOUT2ELF:S/AOUT2ELF/aout2elf.c/}
SRCS+=	${CPPFLAGS:M-DWSKBD:S/-DWSKBD/wskbd.c/}
SRCS+=	${NODISKLABEL:D:Ubsddisklabel.c}
SRCS+=	${NOPARTMAN:D:Upartman.c}

.PATH: ${.CURDIR}/../../../../sbin/fsck
SRCS+=partutil.c

DPSRCS+= defs.h

SYSINSTLANG?=	en
LANGUAGES?=	de en es fr pl
SYSINST_BUILTIN_LANG?=	${SYSINSTLANG}
.if ${SYSINST_BUILTIN_LANG} != ${SYSINSTLANG}
CPPFLAGS.main.c+=	-DSYSINST_CONFIGURED_LANGUAGE=\"${SYSINSTLANG}\"
CATALOG_LANGUAGES=	${LANGUAGES}
.else
CATALOG_LANGUAGES=	${LANGUAGES:N${SYSINST_BUILTIN_LANG}}
.endif

MENUS_MI=	menus.mi
MENUS_MI+=	${NOPARTMAN:D:Umenus.pm}

.if ${NO_GPT:Uno} != "yes"
CPPFLAGS+=	-DHAVE_GPT
MD_OPTIONS+=	HAVE_GPT
GPT_DIR=${.CURDIR}/../../../../sbin/gpt
SRCS+=	gpt.c gpt_uuid.c
CPPFLAGS.gpt_uuid.c+=	-I${GPT_DIR}
CPPFLAGS.gpt.c+=	-I${GPT_DIR}
.endif
.if ${NO_MBR:Uyes} != "yes"
CPPFLAGS+=	-DHAVE_MBR
SRCS+=	mbr.c
COPTS.mbr.c+=	${CC_WNO_MAYBE_UNINITIALIZED}
.endif
.if ${NO_CLONES:Uno} == "yes"
CPPFLAGS+=	-DNO_CLONES
.else
MD_OPTIONS+=	HAVE_CLONES
.endif
.if ${HAVE_DVD_IMAGE:Uno} == "yes"
CPPFLAGS+=	-DHAVE_DVD_IMAGE
MD_OPTIONS+=	HAVE_DVD_IMAGE
.endif
.if ${NO_DISKSIZE_CHECKS:Uno} == "yes"
CPPFLAGS+=	-DNO_DISKSIZE_CHECKS
.else
MD_OPTIONS+=	HAVE_DISKSIZE_CHECKS
.endif

.if ${CHECK_ENTROPY:Uyes} != "no"
MENUS_MI+=	menus.entropy
CPPFLAGS+=	-DCHECK_ENTROPY=1
.endif

MSG_MD?=	msg.md.${SYSINST_BUILTIN_LANG}
MENUS_MD?=	menus.md.${SYSINSTLANG}

.include <bsd.own.mk>		# for mk.conf

# Use the userland clock for the time-of-day check in development sets.
.if defined(_EMBER_USERLAND_EPOCH)
CPPFLAGS+=	-DBUILD_TIMESTAMP=${_EMBER_USERLAND_EPOCH}
.elif ${MKREPRO_TIMESTAMP:Uno} != "no"
CPPFLAGS+=	-DBUILD_TIMESTAMP=${MKREPRO_TIMESTAMP}
.else
BUILD_TS!=	${TOOL_DATE} -u '+%s'
CPPFLAGS+=	-DBUILD_TIMESTAMP=${BUILD_TS}
.endif

.if !empty(LANGUAGES:Mru)
.if !empty(EMBER_HOST_PREFIX:U)
HOST_ICONV?=	${EMBER_HOST_PREFIX}/bin/iconv
.else
HOST_ICONV?=	iconv
.endif
.endif
#.include "${NETBSDSRCDIR}/distrib/common/Makefile.distrib"

DISTRIBVER!=	${HOST_SH} ${NETBSDSRCDIR}/sys/conf/osrelease.sh
DISTRIBVERDEP=	${NETBSDSRCDIR}/sys/sys/param.h \
		${NETBSDSRCDIR}/sys/conf/osrelease.sh

_MKSHTARGET_CREATE?=	${_MKSHMSG_CREATE} ${.CURDIR:T}/${.TARGET}

DPADD=		${LIBCURSES} ${LIBTERMLIB} ${LIBPROP} ${LIBUTIL}
LDADD=		-lcurses -ltermlib -lprop -lutil

UNIF_AWK=	${.CURDIR}/../../unif.awk
MSG_XLAT_SH=	${.CURDIR}/../../msg_xlat.sh
MSG_CMP_SH=	${.CURDIR}/../../msg_cmp.sh

SETS_TAR_SUFF=${"${USE_XZ_SETS:Uno}"!="no":?"tar.xz":"tgz"}

.if ${MKBSDTAR:Uno} == "no"
CPPFLAGS+=	-DUSING_PAXASTAR
.endif

.if ${MKCOMPAT:Uno} != "no"
CPPFLAGS+=	-DHAVE_BASE32
.endif

.if ${MKCOMPAT:Uno} != "no" && \
    (${MACHINE_ARCH} == "mips64eb" || ${MACHINE_ARCH} == "mips64el")
CPPFLAGS+=	-DHAVE_BASE64
.endif

.if ${MKCOMPAT:Uno} != "no" && ${MKDEBUG:Uno} != "no"
CPPFLAGS+=	-DHAVE_DEBUG32
.endif

.if ${MKCOMPAT:Uno} != "no" && ${MKDEBUG:Uno} != "no" && \
    (${MACHINE_ARCH} == "mips64eb" || ${MACHINE_ARCH} == "mips64el")
CPPFLAGS+=	-DHAVE_DEBUG64
.endif

.if ${MKDTB:Uno} != "no"
CPPFLAGS+=	-DHAVE_DTB
.endif

.if ${MKKMOD:Uno} != "no"
CPPFLAGS+=	-DHAVE_MODULES
.endif

EMBER_BUILD_ID?=development
# Only these translation units use the release identity or runtime mode.
.if defined(_EMBER_USERLAND_EPOCH)
_EMBER_BUILD_LABEL= development
CPPFLAGS.main.c+= -DEMBER_PROFILE_SETS
CPPFLAGS.wizard.c+= -DEMBER_PROFILE_SETS
_EMBER_INPUTS.ember-download-dir= kernel ${_EMBER_USERLAND_EPOCH} ${SYSINST_FTP_DIR:U:Q}
.else
_EMBER_BUILD_LABEL= ${EMBER_BUILD_ID}
.if defined(SYSINST_FTP_DIR)
_EMBER_INPUTS.ember-download-dir= override ${SYSINST_FTP_DIR:Q}
.elif ${MACHINE} == "amd64"
_EMBER_INPUTS.ember-download-dir= pinned
.else
_EMBER_INPUTS.ember-download-dir= release ${EMBER_BUILD_ID:Q}
CPPFLAGS.main.c+= -DEMBER_BUILD_ID=\"${EMBER_BUILD_ID}\"
.endif
CPPFLAGS.wizard.c+= -DEMBER_BUILD_ID=\"${EMBER_BUILD_ID}\"
.endif
CPPFLAGS.wizard.c+= -DEMBER_VERSION=\"${EMBER_VERSION}\"
.if defined(EMBER_EXTERNAL_GCC_RUNTIME)
CPPFLAGS.util.c+= -DEMBER_BASE_RUNTIME_GCC16
CPPFLAGS.wizard.c+= -DEMBER_BASE_RUNTIME_GCC16
_EMBER_SYSINST_RUNTIME= gcc16
.else
_EMBER_SYSINST_RUNTIME= base
.endif

main.o wizard.o: .NOTMAIN ember-download-dir
wizard.o: .NOTMAIN ember-build-version ember-build-id
util.o wizard.o: .NOTMAIN ember-runtime-config
_EMBER_INPUTS.ember-build-version= ${EMBER_VERSION:Q}
_EMBER_INPUTS.ember-build-id= ${_EMBER_BUILD_LABEL:Q}
_EMBER_INPUTS.ember-runtime-config= ${_EMBER_SYSINST_RUNTIME:Q}
ember-build-config-force: .PHONY .NOTMAIN
_EMBER_SYSINST_STAMPS= ember-build-version ember-build-id ember-runtime-config ember-download-dir
.for _stamp in ${_EMBER_SYSINST_STAMPS}
${_stamp}: .NOTMAIN ember-build-config-force
	@printf '%s\n' ${_EMBER_INPUTS.${_stamp}} > ${.TARGET}.tmp
	@if ! cmp -s ${.TARGET}.tmp ${.TARGET}; then \
		mv -f ${.TARGET}.tmp ${.TARGET}; \
	else \
		rm -f ${.TARGET}.tmp; \
	fi
.endfor

CATALOGDIR=	/usr/share/sysinst/catalog
CPPFLAGS+=	-I. -I${.CURDIR}/../.. -I${.CURDIR} \
		-I${.CURDIR}/../../../../sbin/fsck \
		-DSETS_TAR_SUFF=${SETS_TAR_SUFF:Q} \
		-DREL=\"${DISTRIBVER}\" -DMACH=\"${MACHINE}\" \
		-DMACH_${MACHINE} -DARCH_${MACHINE_ARCH} \
		${NODISKLABEL:D-DNO_DISKLABEL} \
		${NOPARTMAN:D-DNO_PARTMAN}

.if ${USE_XZ_SETS:Uno} != "no"
CPPFLAGS+=	-DEXTRACT_NEEDS_BIG_RAM
.endif

.if ${RELEASEMACHINEDIR} != ${MACHINE}
CPPFLAGS+=	-DARCH_SUBDIR="\"${RELEASEMACHINEDIR}\""
CPPFLAGS+=	-DPKG_ARCH_SUBDIR="\"${MACHINE_ARCH}\""
.endif

.if defined(NETBSD_OFFICIAL_RELEASE) && ${NETBSD_OFFICIAL_RELEASE} == "yes"
CPPFLAGS+= -DNETBSD_OFFICIAL_RELEASE
CPPFLAGS+= -DREL_PATH=\"netbsd-${DISTRIBVER:C/\.[0-9][_A-Z]*[0-9]*$//:S/./-/}\"
CPPFLAGS+= -DPKG_SUBDIR="\"${DISTRIBVER:C/_.*$//}\""
.else
.if (${DISTRIBVER:M*.99.*})
CPPFLAGS+= -DREL_PATH=\"HEAD\"
CPPFLAGS+= -DPKG_SUBDIR="\"${DISTRIBVER:C/\.99\.[0-9]*[_A-Z]*$//}.0\""
.elif (${DISTRIBVER:M*.[0-9].[0-9]*})
CPPFLAGS+= -DREL_PATH=\"netbsd-${DISTRIBVER:C/\.[0-9][_A-Z]*[0-9]*$//:S/./-/}\"
CPPFLAGS+= -DPKG_SUBDIR="\"${DISTRIBVER:C/_.*$//}\""
.elif (${DISTRIBVER:M*.[0-9]*})
CPPFLAGS+= -DREL_PATH=\"netbsd-${DISTRIBVER:C/\.[0-9][_A-Z]*[0-9]*$//}\"
CPPFLAGS+= -DPKG_SUBDIR="\"${DISTRIBVER:C/_.*$//}\""
.endif
.endif
CPPFLAGS+= -DNETBSD_MAJOR='"${DISTRIBVER:C/\..*//}"'

.if !defined(DEBUG)
CPPFLAGS+=	-DCATALOG_DIR=\"${CATALOGDIR}\"
.endif

.if (defined(DEBUG))
.if ${ACTIVE_CC} == "gcc"
# make gcc run additional passes for better debug info (only needed
# when compiling with -O0)
O0TRACKING=	-fvar-tracking-assignments -fvar-tracking
.endif
CPPFLAGS+=-DDEBUG
DBG +=-g -O0 ${O0TRACKING}
COPTS.net.c	+= ${CC_WNO_MAYBE_UNINITIALIZED}
.else
.if defined(SMALLPROG)
COPTS += -Os
.if !defined(SMALLPROG_HTTPS)
CPPFLAGS+=	-DNO_HTTPS
.endif
.endif
.endif

.if (!defined(SMALLPROG) || defined(SMALLPROG_INET6)) && (${USE_INET6} != "no")
CPPFLAGS+=-DINET6
.endif

COPTS+=	${CC_WNO_FORMAT_TRUNCATION}
COPTS.disklabel.c+= ${CC_WNO_STRINGOP_TRUNCATION}

# OS set hosts default to the architecture's source in defs.h.
# Release builds override the host, path and prefix together.
#
.if defined(SYSINST_FTP_HOST)
CPPFLAGS+= -DSYSINST_FTP_HOST=\"${SYSINST_FTP_HOST}\"
.endif
.if defined(SYSINST_HTTP_HOST)
CPPFLAGS+= -DSYSINST_HTTP_HOST=\"${SYSINST_HTTP_HOST}\"
.endif

# Top-level set directory. The architecture default is in defs.h.
#
.if defined(SYSINST_FTP_DIR)
CPPFLAGS+=	-DSYSINST_FTP_DIR=\"${SYSINST_FTP_DIR}\"
.endif

# Remote binary sets can use a flat release without changing media paths.
.if defined(SYSINST_FTP_SET_DIR_BIN)
CPPFLAGS+=	-DSYSINST_FTP_SET_DIR_BIN=\"${SYSINST_FTP_SET_DIR_BIN}\"
.endif

# Top-level CDROM directory.  Default:
#	"/" + MACH
#
.if defined(SYSINST_CDROM_DIR)
CPPFLAGS+=	-DSYSINST_CDROM_DIR=\"${SYSINST_CDROM_DIR}\"
.endif


DPSRCS+=	msg_defs.h menu_defs.h

CLEANFILES=	menu_defs.c menu_defs.h menus.def menus.def.rendered menus.def.tmp \
		msg_defs.c msg_defs.h msg.def msgtouch \
		sysinstmsgs.* catalog.*.src catalog.*.src.tmp \
		ember-build-config ember-build-config.tmp \
		${_EMBER_SYSINST_STAMPS} ${_EMBER_SYSINST_STAMPS:S/$/.tmp/}

.PATH: ${.CURDIR}/../..

menu_defs.h: menu_defs.c
	[ -f ${.TARGET} ] || { \
		${_MKSHTARGET_CREATE}; \
		${TOOL_MENUC} menus.def; \
	}
menu_defs.c: menus.def
	${_MKTARGET_CREATE}
	[ ! -f menu_defs.h ] || mv -f menu_defs.h menu_defs.oh
	${TOOL_MENUC} menus.def
	! cmp -s menu_defs.oh menu_defs.h || mv -f menu_defs.oh menu_defs.h
	@rm -f menu_defs.oh

msg_defs.h: msg_defs.c
	[ -f ${.TARGET} ] || { \
		${_MKSHTARGET_CREATE}; \
		${TOOL_MSGC} msg.def; \
	}
msg_defs.c: msg.def
	${_MKTARGET_CREATE}
	[ ! -f msg_defs.h ] || mv -f msg_defs.h msg_defs.oh
	${TOOL_MSGC} msg.def
	! cmp -s msg_defs.oh msg_defs.h || mv -f msg_defs.oh msg_defs.h
	@rm -f msg_defs.oh

# Needed to get proper dependency checks on osrelease
msgtouch: ${DISTRIBVERDEP} ember-build-version ember-build-id
	touch ${.TARGET}

.if !defined(NOPARTMAN)
MSG_MD+=	msg.pm.${SYSINST_BUILTIN_LANG}
.endif

.if ${CHECK_ENTROPY:Uyes} != "no"
MSG_MD+=	msg.entropy.${SYSINST_BUILTIN_LANG}
.endif

msg.def: msg.mi.${SYSINST_BUILTIN_LANG} ${MSG_MD} msg.wizard.en msgtouch
	${_MKTARGET_CREATE}
	${TOOL_SED} "s/@@VERSION@@/${DISTRIBVER}/" ${.ALLSRC} | \
	${TOOL_SED} -e "s/@@EMBER_VERSION@@/${EMBER_VERSION}/" -e "s/@@MACHINE@@/${MACHINE}/" -e "s/@@BUILD@@/${_EMBER_BUILD_LABEL}/" | \
	${TOOL_AWK} -f ${UNIF_AWK} -v defines="${MD_OPTIONS}" > ${.TARGET}

# Current menus have no release placeholders. Keep their timestamp stable
# while allowing a platform menu to embed its selected build identity.
menus.def: menus.def.rendered
	@if ! cmp -s ${.ALLSRC} ${.TARGET}; then \
		cp ${.ALLSRC} ${.TARGET}.tmp && mv -f ${.TARGET}.tmp ${.TARGET}; \
	fi

menus.def.rendered: ${MENUS_MI} ${MENUS_MD} msgtouch
	${_MKTARGET_CREATE}
	${TOOL_SED} "s/@@VERSION@@/${DISTRIBVER}/" ${.ALLSRC} | \
	${TOOL_SED} -e "s/@@EMBER_VERSION@@/${EMBER_VERSION}/" -e "s/@@MACHINE@@/${MACHINE}/" -e "s/@@BUILD@@/${_EMBER_BUILD_LABEL}/" | \
	${TOOL_AWK} -f ${UNIF_AWK} -v defines="${MD_OPTIONS}" > ${.TARGET}

sysinstmsgs.fmtcnt: msg.mi.${SYSINST_BUILTIN_LANG} ${MSG_MD} msg.wizard.en msgtouch msg_defs.h
	${_MKTARGET_CREATE}
	${TOOL_SED} "s/@@VERSION@@/${DISTRIBVER}/" \
		${.ALLSRC:Nmsgtouch:Nmsg_defs.h} | \
	${TOOL_SED} -e "s/@@EMBER_VERSION@@/${EMBER_VERSION}/" -e "s/@@MACHINE@@/${MACHINE}/" -e "s/@@BUILD@@/${_EMBER_BUILD_LABEL}/" | \
	${TOOL_AWK} -f ${UNIF_AWK} -v defines="${MD_OPTIONS}" | \
	LC_ALL=C ${HOST_SH} ${MSG_XLAT_SH} -c > ${.TARGET}

# Catalog offsets are measured in bytes, regardless of the build locale.
.for LANG in ${LANGUAGES}
.if ${LANG} == "ru"
_WIZARD_MSG.${LANG}=msg.wizard.ru
.else
_WIZARD_MSG.${LANG}=msg.wizard.en
.endif
catalog.${LANG}.src: msg.mi.${LANG} ${MSG_MD:S/.${SYSINST_BUILTIN_LANG}$/.${LANG}/} ${_WIZARD_MSG.${LANG}} msgtouch
	${_MKTARGET_CREATE}
	${TOOL_SED} "s/@@VERSION@@/${DISTRIBVER}/" ${.ALLSRC:Nmsgtouch} | \
	${TOOL_SED} -e "s/@@EMBER_VERSION@@/${EMBER_VERSION}/" -e "s/@@MACHINE@@/${MACHINE}/" -e "s/@@BUILD@@/${_EMBER_BUILD_LABEL}/" | \
	${TOOL_AWK} -f ${UNIF_AWK} -v defines="${MD_OPTIONS}" > ${.TARGET}
.endfor

.if !empty(LANGUAGES:Mru)
catalog.ru.KOI8-R.src: catalog.ru.src
	${_MKTARGET_CREATE}
	${HOST_ICONV} -f UTF-8 -t KOI8-R < ${.ALLSRC} > ${.TARGET}.tmp
	LC_ALL=C ${TOOL_SED} 's/ru_RU[.]UTF-8/ru_RU.KOI8-R/' ${.TARGET}.tmp > ${.TARGET}
	rm -f ${.TARGET}.tmp
_ENCODINGS+=	ru.KOI8-R
.endif

.for LANG in ${CATALOG_LANGUAGES} ${_ENCODINGS}
sysinstmsgs.${LANG}: catalog.${LANG}.src sysinstmsgs.fmtcnt
	${_MKTARGET_CREATE}
	LC_ALL=C ${HOST_SH} ${MSG_XLAT_SH} -f sysinstmsgs.fmtcnt < ${.ALLSRC:[1]} > ${.TARGET}

FILESBUILD_sysinstmsgs.${LANG}= yes
FILES+=		sysinstmsgs.${LANG}
FILESDIR_sysinstmsgs.${LANG}=	${CATALOGDIR}
.endfor

.if defined(CRUNCHEDPROG)
# crunchgen builds only depend and the program object. Install media
# copy the translated catalogs from this object directory.
${PROG}.ro: ${CATALOG_LANGUAGES:S/^/sysinstmsgs./} ${_ENCODINGS:S/^/sysinstmsgs./}
.endif

.PHONY:	check-lang
check-lang:	msg.def msg_defs.h
.if defined(LANG) && !empty(CATALOG_LANGUAGES:M${LANG}) || !empty(_ENCODINGS:M${LANG:U})
check-lang: sysinstmsgs.${LANG}
.endif
check-lang:
	${_MKTARGET_CREATE}
	${TOOL_SED} "s/@@VERSION@@/${DISTRIBVER}/" msg.def | \
	${TOOL_SED} -e "s/@@EMBER_VERSION@@/${EMBER_VERSION}/" -e "s/@@MACHINE@@/${MACHINE}/" -e "s/@@BUILD@@/${_EMBER_BUILD_LABEL}/" | \
	${TOOL_AWK} -f ${UNIF_AWK} -v defines="${MD_OPTIONS}" | \
	LC_ALL=C ${HOST_SH} ${MSG_XLAT_SH} -i > sysinstmsgs.base.tmp
	${HOST_SH} ${MSG_CMP_SH} msg_defs.h sysinstmsgs.base.tmp sysinstmsgs.${LANG}
	@rm sysinstmsgs.base.tmp

COPTS.util.c+=	${CC_WNO_STRINGOP_TRUNCATION}
COPTS+=		-fcommon

.include <bsd.prog.mk>
