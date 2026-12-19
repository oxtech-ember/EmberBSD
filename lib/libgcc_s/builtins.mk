# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The EmberBSD Project contributors.
# Developed with AI assistance.

# The arithmetic, TLS, exception and frame registration functions of the
# LP64 NetBSD libgcc_s. The sources are compiler-rt and two local files.

.include <bsd.llvm-source.mk>
.if empty(.TARGETS) || !empty(.TARGETS:Nincludes:Nobj)
.if !defined(EMBER_LLVM_SOURCE)
.error Set EMBER_LLVM_SOURCE to the common Ports-prepared LLVM source root
.endif
.endif

GCCS_RT_DIR=	${EMBER_COMPILER_RT_SOURCE}/lib/builtins
GCCS_RT_ARCH_DIR=	${GCCS_RT_DIR}/${MACHINE_CPU}
# fp_mode.c reads the rounding mode for the binary128 functions. amd64 takes
# it from the i386 directory, which must precede the generic one.
GCCS_RT_MODE_DIR=	${GCCS_RT_DIR}/${MACHINE_CPU:S/x86_64/i386/}

.PATH: ${GCCS_RT_ARCH_DIR}
.PATH: ${GCCS_RT_MODE_DIR}
.PATH: ${GCCS_RT_DIR}

GCCS_RT_SRCS= \
	absvdi2.c absvsi2.c absvti2.c addtf3.c addvdi3.c addvsi3.c \
	addvti3.c ashlti3.c ashrti3.c bswapdi2.c bswapsi2.c \
	clear_cache.c clzdi2.c clzti2.c cmpti2.c comparetf2.c ctzdi2.c \
	ctzti2.c divdc3.c divmodti4.c divsc3.c divtc3.c divtf3.c \
	divti3.c emutls.c enable_execute_stack.c extenddftf2.c \
	extendsftf2.c ffsdi2.c ffsti2.c fixdfti.c fixsfti.c fixtfdi.c \
	fixtfsi.c fixtfti.c fixunsdfdi.c fixunsdfti.c fixunssfdi.c \
	fixunssfti.c fixunstfdi.c fixunstfsi.c fixunstfti.c floatditf.c \
	floatsitf.c floattidf.c floattisf.c floattitf.c floatunditf.c \
	floatunsitf.c floatuntidf.c floatuntisf.c floatuntitf.c fp_mode.c \
	gcc_personality_v0.c int_util.c lshrti3.c modti3.c muldc3.c \
	mulsc3.c multc3.c multf3.c multi3.c mulvdi3.c mulvsi3.c \
	mulvti3.c negti2.c negvdi2.c negvsi2.c negvti2.c paritydi2.c \
	parityti2.c popcountdi2.c popcountti2.c powidf2.c powisf2.c \
	powitf2.c subtf3.c subvdi3.c subvsi3.c subvti3.c trunctfdf2.c \
	trunctfsf2.c ucmpti2.c udivmodti4.c udivti3.c umodti3.c

.if ${MACHINE_CPU} == "x86_64"
# 80-bit long double, and two conversions that NetBSD exports only here.
GCCS_RT_SRCS+= \
	divxc3.c extendsfdf2.c extendxftf2.c fixunsxfdi.c fixunsxfti.c \
	fixxfti.c floattixf.c floatuntixf.c mulxc3.c powixf2.c \
	truncdfsf2.c trunctfxf2.c
# divxc3.c and mulxc3.c call three libm functions. The library has no libm
# dependency, so it contains local copies of the libm sources.
.PATH: ${NETBSDSRCDIR}/lib/libm/arch/i387
.PATH: ${NETBSDSRCDIR}/lib/libm/src
SRCS+=		s_logbl.S s_scalbnl.S s_fmaxl.c
CPPFLAGS.s_fmaxl.c+=	-I${NETBSDSRCDIR}/lib/libm/src
.else
# Half precision. compiler-rt compiles these conversions only on request.
GCCS_RT_SRCS+=	extendhftf2.c trunctfhf2.c
CPPFLAGS.extendhftf2.c+=	-DCOMPILER_RT_HAS_FLOAT16
CPPFLAGS.trunctfhf2.c+=	-DCOMPILER_RT_HAS_FLOAT16
SRCS+=		halffloat.c
.endif

SRCS+=		frame_info.c compat.c

.for src in ${GCCS_RT_SRCS}
.  if exists(${GCCS_RT_ARCH_DIR}/${src:R}.S)
SRCS+=	${src:R}.S
.  else
SRCS+=	${src}
COPTS.${src}+=	-Wno-missing-prototypes -Wno-old-style-definition \
		-Wno-strict-prototypes -Wno-uninitialized -Wno-cast-qual
.  endif
.endfor

# The library has no libpthread dependency. Like GCC libgcc_s, emulated TLS
# uses the thread stubs of libc, which libpthread replaces.
.for _ember_gccs_call in once=thr_once key_create=thr_keycreate \
    key_delete=thr_keydelete setspecific=thr_setspecific \
    getspecific=thr_getspecific mutex_lock=mutex_lock \
    mutex_unlock=mutex_unlock
CPPFLAGS.emutls.c+=	-Dpthread_${_ember_gccs_call:C/=.*//}=__libc_${_ember_gccs_call:C/.*=//}
.endfor

# Keep the compiler-rt rounding helpers private, as libc does.
CPPFLAGS.fp_mode.c+=	-I${GCCS_RT_DIR} \
		-include ${NETBSDSRCDIR}/lib/libc/compiler_rt/fp_mode_visibility.h
.if ${MACHINE_CPU} == "aarch64" && ${MKSOFTFLOAT:Uno} == "no"
CPPFLAGS.comparetf2.c+=	-DCOMPILER_RT_NETBSD_AARCH64_FENV
.endif
