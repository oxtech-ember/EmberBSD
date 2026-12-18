# $NetBSD: mkvars.mk,v 1.48 2026/01/18 08:29:48 mrg Exp $

#
# Extra variables to print.
# Do not include entries from <bsd.own.mk> _MKVARS.no and _MKVAR.yes.
# Please keep alphabetically sorted with one entry per line.
#
MKEXTRAVARS= \
	ARCH64 \
	EABI \
	HAVE_ACPI \
	HAVE_BINUTILS \
	HAVE_COMMON_LIBCXX \
	HAVE_EFI_RT \
	HAVE_GCC \
	HAVE_GCC16_RUNTIME \
	HAVE_GDB \
	HAVE_LIBGCC_EH \
	HAVE_LLVM_LIBGCC_S \
	HAVE_LLVM_UNWIND \
	HAVE_QUADMATH \
	HAVE_MESA_VER \
	HAVE_NVMM \
	HAVE_OPENSSL \
	HAVE_SSP \
	HAVE_UEFI \
	HAVE_XORG_EGL \
	HAVE_XORG_GLAMOR \
	HAVE_XORG_SERVER_VER \
	KERNEL_DIR \
	MACHINE \
	MACHINE_ARCH \
	MACHINE_CPU \
	MAKEVERBOSE \
	MKCOMPAT \
	MKCOMPATMODULES \
	MKGDBSERVER \
	MKMANPAGES \
	MKPIE \
	MKSTATICPIE \
	MKXORG \
	NETBSDSRCDIR \
	OBJECT_FMT \
	TARGET_ENDIANNESS \
	TOOLCHAIN_MISSING \
	USE_INET6 \
	USE_KERBEROS \
	USE_LDAP \
	USE_YP

#####

.include <bsd.own.mk>
.include <bsd.endian.mk>

# The common runtime importer supplies its exact header/library inventory.
# The old static libcxx rows describe only the bundled source producer.
HAVE_COMMON_LIBCXX=no
.if ${EMBER_COMPILER_FAMILY} == "clang" && ${MKCXX} == "yes" && \
    ${MKLIBCXX} == "yes" && defined(EMBER_EXTERNAL_LLVM_RUNTIME) && \
    ${EMBER_LLVM_RUNTIME_PHASE:Ufull} == "full"
HAVE_COMMON_LIBCXX=yes
.endif

# The GCC 16 base runtime and its installer helper belong to the GCC profile.
.if defined(EMBER_EXTERNAL_GCC_RUNTIME)
HAVE_GCC16_RUNTIME=yes
.else
HAVE_GCC16_RUNTIME=no
.endif

.if (${MKMAN} == "no" || empty(MANINSTALL:Mmaninstall))
MKMANPAGES=no
.else
MKMANPAGES=yes
.endif

.if ${MKCOMPAT} != "no"
ARCHDIR_SUBDIR:=
.include "${NETBSDSRCDIR}/compat/archdirs.mk"
COMPATARCHDIRS:=${ARCHDIR_SUBDIR:T}
.endif

.if ${MKKMOD} != "no" && ${MKCOMPATMODULES} != "no"
ARCHDIR_SUBDIR:=
.include "${NETBSDSRCDIR}/sys/modules/arch/archdirs.mk"
KMODARCHDIRS:=${ARCHDIR_SUBDIR:T}
.endif

.if ${MKX11} != "no"
MKXORG:=yes
# We have to force this off, because "MKX11" is still an option
# that is in _MKVARS.
MKX11:=no
.endif

.if (!empty(MACHINE_ARCH:Mearm*))
EABI=yes
.else
EABI=no
.endif

.if (!empty(MACHINE_ARCH:M*64*) || ${MACHINE_ARCH} == alpha)
ARCH64=yes
.else
ARCH64=no
.endif

#####

MKVARS_FD?= 1

mkvars: mkvarsyesno mkextravars mksolaris .PHONY

mkvarsyesno: .PHONY .MAKE
.for i in ${_MKVARS.yes}
	@echo $i="${$i}" >&${MKVARS_FD}
.endfor
.for i in ${_MKVARS.no}
	@echo $i="${$i}" >&${MKVARS_FD}
.endfor

mkextravars: .PHONY .MAKE
.for i in ${MKEXTRAVARS}
	@echo $i="${$i}" >&${MKVARS_FD}
.endfor
.if ${MKCOMPAT} != "no"
	@echo COMPATARCHDIRS=${COMPATARCHDIRS:S/ /,/gW} >&${MKVARS_FD}
.else
	@echo COMPATARCHDIRS= >&${MKVARS_FD}
.endif
.if ${MKKMOD} != "no" && ${MKCOMPATMODULES} != "no"
	@echo KMODARCHDIRS=${KMODARCHDIRS:S/ /,/gW} >&${MKVARS_FD}
.else
	@echo KMODARCHDIRS= >&${MKVARS_FD}
.endif

mksolaris: .PHONY .MAKE
.if (${MKDTRACE} != "no" || ${MKZFS} != "no" || ${MKCTF} != "no")
	@echo MKSOLARIS="yes" >&${MKVARS_FD}
.else
	@echo MKSOLARIS="no" >&${MKVARS_FD}
.endif

.include <bsd.files.mk>
