# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
# Origin: EmberBSD (AI-assisted).
# Build a prepared GNU source tree for the target in a caller-owned objdir.
# The consumer installs programs, scripts, manuals and links using bsd rules.
# This adapter currently supports C target producers; C++ link flags are not routed.

.if !defined(GNU_SOURCE) || !defined(GNU_OBJDIR) || \
    !defined(GNU_BUILD_TRIPLE) || !defined(GNU_HOST_TRIPLE) || \
    !defined(HOST_SH) || !defined(HOST_GMAKE)
.error GNU target build requires source, objdir, build/host triples and selected host shell/gmake
.endif

# Configured target links use the same selected compiler runtime as native
# BSD program/library links.  Host generators retain their separate flags.
.include <bsd.llvm-runtime.mk>

# Override GNU_MAKE_TARGETS.<directory> when a target directory needs a
# narrower prerequisite than the default all target.
GNU_MAKE_TARGETS?= all
GNU_MAKE_DIRS?= .
# Optional native generators run in these directories before target builds.
# Set GNU_HOST_MAKE_TARGETS.<directory> to override the default all target.
GNU_HOST_MAKE_DIRS?=
GNU_HOST_MAKE_ENV?=
# Each invocation consumes one bmake job slot.
GNU_CONFIGURE_ARGS?=
GNU_CONFIGURE_ENV?=
GNU_MAKE_ENV?=
GNU_CONFIGURE_CFLAGS?= ${CFLAGS}
# Optional files consumed by configure or target link (for example static
# libraries). Their content digests participate in invalidation.
_GNU_DEPENDENCY_VALUE= ${GNU_CONFIGURE_DEPENDENCY:Unone}
_GNU_DEPENDENCY_HELPER:= ${.PARSEDIR}/gnu-dependency-digest.py
.if defined(GNU_CONFIGURE_DEPENDENCY) && !defined(HOST_PYTHON) && empty(.MAKEFLAGS:M-V*) && \
    (make(all) || make(dependall) || make(gnu-target-build) || make(gnu-target-config-inputs))
.error Set HOST_PYTHON to digest GNU configure dependencies
.endif
# Optional selected target libtool overrides generated scripts only for target
# make. Separate GNU_HOST_MAKE_DIRS use their own host tools; recursive
# submakes inside a target graph inherit this make variable.
# A producer without libtool sets GNU_USE_TARGET_LIBTOOL=no.  A libtool
# selected for the whole build is then neither a configure input nor a
# make override, so the producer can be built before that libtool exists.
GNU_USE_TARGET_LIBTOOL?= yes
.if ${GNU_USE_TARGET_LIBTOOL} == "no"
_GNU_LIBTOOL_VALUE= none
.else
_GNU_LIBTOOL_VALUE= ${GNU_TARGET_LIBTOOL:Unone}
.if defined(GNU_TARGET_LIBTOOL)
_GNU_LIBTOOL_MAKE_ARG= LIBTOOL=${GNU_TARGET_LIBTOOL:Q:Q}
.endif
.endif
# Libtool queries compiler search paths without CPPFLAGS/LDFLAGS. Keep its
# driver in the same target sysroot used by normal compile and link commands.
_GNU_DRIVER_SYSROOT= ${CPPFLAGS:M--sysroot=*}
# Configure and config.status may invoke make before the explicit build phase.
_GNU_TARGET_ENV= MAKE=${HOST_GMAKE:Q} CC=${CC:Q}\ ${_GNU_DRIVER_SYSROOT:Q} \
	CXX=${CXX:Q}\ ${_GNU_DRIVER_SYSROOT:Q} CPP=${CPP:Q} AR=${AR:Q} \
	AS=${AS:Q} LD=${LD:Q} NM=${NM:Q} RANLIB=${RANLIB:Q} STRIP=${STRIP:Q} \
	CPPFLAGS=${CPPFLAGS:Q} \
	CFLAGS=${GNU_CONFIGURE_CFLAGS:Q} CXXFLAGS=${CXXFLAGS:Q} \
	LDFLAGS=${LDFLAGS:Q}\ ${LD_DRIVER_FLAGS:Q}
# Trace the probes and the first target build for each configuration.
# A cache hit must still run the preprocessor during that measurement.
_GNU_CONFIGURE_ENV= ${_GNU_TARGET_ENV}
_GNU_CACHE_ARGS=
.if defined(EMBER_CCACHE) && !empty(EMBER_CCACHE) && \
    !defined(CC_PRINT_HEADERS) && !defined(CC_PRINT_HEADERS_FILE)
_GNU_CACHE_ARGS= CC=${EMBER_CCACHE:Q}\ ${CC:Q}\ ${_GNU_DRIVER_SYSROOT:Q} \
    CXX=${EMBER_CCACHE:Q}\ ${CXX:Q}\ ${_GNU_DRIVER_SYSROOT:Q}
.endif
.if defined(GNU_HEADER_TRACE) && defined(GNU_TARGET_LIBTOOL) && \
    ${GNU_USE_TARGET_LIBTOOL} == "yes"
_GNU_TRACE_ENV= CC_PRINT_HEADERS=1 CC_PRINT_HEADERS_FILE=${GNU_HEADER_TRACE:Q}
_GNU_CONFIGURE_ENV+= ${_GNU_TRACE_ENV}
.endif
.if !empty(GNU_HOST_MAKE_DIRS)
_GNU_HOST_CONTEXT= ${GNU_HOST_MAKE_DIRS:Q} ${GNU_HOST_MAKE_ENV:Q} \
	${HOST_CC:Q} ${HOST_CXX:Q} ${HOST_AR:Q} ${HOST_RANLIB:Q} ${HOST_LD:Q} \
	${_HOST_SELECTED_CPPFLAGS:Q} ${_HOST_SELECTED_CFLAGS:Q} \
	${_HOST_SELECTED_CXXFLAGS:Q} ${_HOST_SELECTED_LDFLAGS:Q}
.for _GNU_DIR in ${GNU_HOST_MAKE_DIRS}
_GNU_HOST_CONTEXT+= ${GNU_HOST_MAKE_TARGETS.${_GNU_DIR}:Uall:Q}
.endfor
.endif

# Do not let bmake or nested GNU make select the host's default shell.
# sys.mk selects the specification. A make run with -r reads no sys.mk;
# it then uses the sh specification.
.SHELL: name=${_HOST_SH_SPEC:Ush} path=${HOST_SH}

.PHONY: gnu-target-config-inputs
gnu-target-config-inputs:
	mkdir -p ${GNU_OBJDIR:Q}
	@tmp=${GNU_OBJDIR:Q}/.configure-inputs.tmp.$$$$; \
	    if test ${_GNU_DEPENDENCY_VALUE:Q} != none; then \
	        ${HOST_PYTHON:Q} -B -S ${_GNU_DEPENDENCY_HELPER:Q} \
	            --cache ${GNU_OBJDIR:Q}/.configure-dependency-cache \
	            --output "$$tmp.dependency" ${GNU_CONFIGURE_DEPENDENCY:U:@_D@${_D:Q}@} || exit 1; \
	    fi; \
	    printf '%s\n' ${GNU_SOURCE:Q} ${GNU_BUILD_TRIPLE:Q} ${GNU_HOST_TRIPLE:Q} \
	    ${HOST_SH:Q} ${HOST_GMAKE:Q} ${_GNU_CONFIGURE_ENV:Q} \
	    ${CFLAGS:Q} ${CXXFLAGS:Q} ${GNU_MAKE_ENV:Q} \
	    ${_GNU_HOST_CONTEXT} \
	    ${GNU_CONFIGURE_ARGS:Q} ${GNU_CONFIGURE_ENV:Q} \
	    target-make-overrides=recursive host-make-overrides=recursive > "$$tmp" || exit 1; \
	    if test ${_GNU_LIBTOOL_VALUE:Q} != none; then \
	        printf '%s\n' ${GNU_TARGET_LIBTOOL:U:Q} >> "$$tmp" || exit 1; \
	    fi; \
	    if test ${_GNU_DEPENDENCY_VALUE:Q} != none; then \
	        printf '%s\n' configure-dependency=${GNU_CONFIGURE_DEPENDENCY:U:Q} >> "$$tmp" || exit 1; \
	    fi; \
	    if test ! -f ${GNU_OBJDIR:Q}/.cleanup-makefile && \
	       test -f ${GNU_OBJDIR:Q}/.configure-inputs && \
	       cmp -s "$$tmp" ${GNU_OBJDIR:Q}/.configure-inputs && \
	       cmp -s ${GNU_SOURCE:Q}/configure ${GNU_OBJDIR:Q}/.configure-source && \
	       { test ${_GNU_LIBTOOL_VALUE:Q} = none || \
	         { test -f ${GNU_OBJDIR:Q}/.configure-libtool && \
	           cmp -s ${GNU_TARGET_LIBTOOL:Q} ${GNU_OBJDIR:Q}/.configure-libtool; }; } && \
	       { test ${_GNU_DEPENDENCY_VALUE:Q} = none || \
	         { test -f ${GNU_OBJDIR:Q}/.configure-dependency && \
	           cmp -s "$$tmp.dependency" ${GNU_OBJDIR:Q}/.configure-dependency; }; }; then \
	        rm "$$tmp"; \
	        if test -f "$$tmp.dependency"; then rm "$$tmp.dependency"; fi; \
	    else \
	        cp ${GNU_SOURCE:Q}/configure "$$tmp.source" || exit 1; \
	        if test ${_GNU_LIBTOOL_VALUE:Q} != none; then \
	            cp ${GNU_TARGET_LIBTOOL:U:Q} "$$tmp.libtool" || exit 1; \
	        fi; \
	        if test -f ${GNU_OBJDIR:Q}/.cleanup-makefile; then \
	            cp ${GNU_OBJDIR:Q}/.cleanup-makefile ${GNU_OBJDIR:Q}/.restore-makefile.tmp.$$$$ && \
	                mv ${GNU_OBJDIR:Q}/.restore-makefile.tmp.$$$$ ${GNU_OBJDIR:Q}/Makefile || exit 1; \
	        fi; \
	        if test -f ${GNU_OBJDIR:Q}/Makefile; then \
	            if test ! -f ${GNU_OBJDIR:Q}/.cleanup-makefile; then \
	                cp ${GNU_OBJDIR:Q}/Makefile ${GNU_OBJDIR:Q}/.cleanup-makefile.tmp.$$$$ && \
	                    mv ${GNU_OBJDIR:Q}/.cleanup-makefile.tmp.$$$$ ${GNU_OBJDIR:Q}/.cleanup-makefile || exit 1; \
	            fi; \
	            (cd ${GNU_OBJDIR:Q} && env MAKEFLAGS= MAKEOVERRIDES= SHELL=${HOST_SH:Q} \
	                ${HOST_GMAKE:Q} -j1 SHELL=${HOST_SH:Q} distclean) || exit 1; \
	            test ! -f ${GNU_OBJDIR:Q}/Makefile || rm ${GNU_OBJDIR:Q}/Makefile || exit 1; \
	        fi; \
	        mv "$$tmp.source" ${GNU_OBJDIR:Q}/.configure-source || exit 1; \
	        if test ${_GNU_LIBTOOL_VALUE:Q} != none; then \
	            mv "$$tmp.libtool" ${GNU_OBJDIR:Q}/.configure-libtool || exit 1; \
	        fi; \
	        if test ${_GNU_DEPENDENCY_VALUE:Q} != none; then \
	            mv "$$tmp.dependency" ${GNU_OBJDIR:Q}/.configure-dependency || exit 1; \
	        fi; \
	        mv "$$tmp" ${GNU_OBJDIR:Q}/.configure-inputs || exit 1; \
	        if test -f ${GNU_OBJDIR:Q}/.cleanup-makefile; then \
	            rm ${GNU_OBJDIR:Q}/.cleanup-makefile || exit 1; \
	        fi; \
	    fi

${GNU_OBJDIR}/.configure-inputs: gnu-target-config-inputs
	@${HOST_SH:Q} -c 'test -f "$$1"' sh ${.TARGET:Q}

${GNU_OBJDIR}/Makefile: ${GNU_SOURCE}/configure ${GNU_OBJDIR}/.configure-inputs
.if defined(_GNU_TRACE_ENV)
	@: > ${GNU_OBJDIR:Q}/.trace-pending
.endif
	(cd ${GNU_OBJDIR:Q} && \
	    env MAKEFLAGS= MAKEOVERRIDES= CONFIG_SHELL=${HOST_SH:Q} SHELL=${HOST_SH:Q} \
	    ${_GNU_CONFIGURE_ENV} ${GNU_CONFIGURE_ENV} \
	    ${HOST_SH:Q} ${GNU_SOURCE:Q}/configure \
	    --build=${GNU_BUILD_TRIPLE:Q} --host=${GNU_HOST_TRIPLE:Q} \
	    ${GNU_CONFIGURE_ARGS}) || \
	    { test ! -f ${GNU_OBJDIR:Q}/Makefile || rm ${GNU_OBJDIR:Q}/Makefile; false; }

.PHONY: gnu-target-build
# A recursive bmake recipe inherits its token pipe. GNU make uses a
# different error protocol. Lend it only free slots for this invocation.
.if defined(HOST_PYTHON) && defined(.MAKE.JOBS) && \
    empty(.MAKEFLAGS:M-n) && empty(.MAKEFLAGS:M-t) && empty(.MAKEFLAGS:M-q)
_GNU_RUNNER:= ${.PARSEDIR}/gnu-make.py
_GNU_MAKE_CMD= ${HOST_PYTHON:Q} -IBS ${_GNU_RUNNER:Q} ${HOST_GMAKE:Q}
gnu-target-build: .MAKE
.else
_GNU_MAKE_CMD= MAKEFLAGS= ${HOST_GMAKE:Q} -j1
.endif
gnu-target-build: ${GNU_OBJDIR}/Makefile
.for _GNU_DIR in ${GNU_HOST_MAKE_DIRS}
	cd ${GNU_OBJDIR:Q}/${_GNU_DIR:Q} && env -u MAKEOVERRIDES \
	    SHELL=${HOST_SH:Q} ${GNU_HOST_MAKE_ENV} ${_GNU_MAKE_CMD} \
	    SHELL=${HOST_SH:Q} CC=${HOST_CC:Q} CXX=${HOST_CXX:Q} \
	    AR=${HOST_AR:Q} RANLIB=${HOST_RANLIB:Q} LD=${HOST_LD:Q} \
	    CPPFLAGS=${_HOST_SELECTED_CPPFLAGS:Q} CFLAGS=${_HOST_SELECTED_CFLAGS:Q} \
	    CXXFLAGS=${_HOST_SELECTED_CXXFLAGS:Q} LDFLAGS=${_HOST_SELECTED_LDFLAGS:Q} \
	    ${GNU_HOST_MAKE_TARGETS.${_GNU_DIR}:Uall}
.endfor
.for _GNU_DIR in ${GNU_MAKE_DIRS}
	if test -f ${GNU_OBJDIR:Q}/.trace-pending; then \
	    export ${_GNU_TRACE_ENV:U} CCACHE_NODIRECT=1; \
	fi; \
	cd ${GNU_OBJDIR:Q}/${_GNU_DIR:Q} && env -u MAKEOVERRIDES SHELL=${HOST_SH:Q} \
	    ${_GNU_TARGET_ENV} ${GNU_MAKE_ENV} ${_GNU_MAKE_CMD} \
	    SHELL=${HOST_SH:Q} CFLAGS=${CFLAGS:Q} CXXFLAGS=${CXXFLAGS:Q} \
	    ${_GNU_CACHE_ARGS} ${_GNU_LIBTOOL_MAKE_ARG} ${GNU_MAKE_TARGETS.${_GNU_DIR}:U${GNU_MAKE_TARGETS}}
.endfor
.if defined(_GNU_TRACE_ENV)
	@if test -f ${GNU_OBJDIR:Q}/.trace-pending; then rm ${GNU_OBJDIR:Q}/.trace-pending; fi
.endif

_GNU_CLEAN_HELPER:= ${.PARSEDIR}/waf-clean.py
.if make(cleandir) && !defined(HOST_PYTHON)
.error Set HOST_PYTHON to the selected native Python for nested GNU object cleanup
.endif

# Source refresh reaches this owner through the ordinary BSD cleandir target.
# GNU make owns the nested objects and must remove them before reconfiguration.
.PHONY: gnu-target-cleandir
cleandir: gnu-target-cleandir
gnu-target-cleandir:
	@if test -f ${GNU_OBJDIR:Q}/.cleanup-makefile; then \
	    cp ${GNU_OBJDIR:Q}/.cleanup-makefile ${GNU_OBJDIR:Q}/Makefile || exit 1; \
	fi; \
	if test -f ${GNU_OBJDIR:Q}/Makefile; then \
	    if test ! -f ${GNU_OBJDIR:Q}/.cleanup-makefile; then \
	        cp ${GNU_OBJDIR:Q}/Makefile ${GNU_OBJDIR:Q}/.cleanup-makefile.tmp.$$$$ && \
	            mv ${GNU_OBJDIR:Q}/.cleanup-makefile.tmp.$$$$ ${GNU_OBJDIR:Q}/.cleanup-makefile || exit 1; \
	    fi; \
	    (cd ${GNU_OBJDIR:Q} && env MAKEFLAGS= MAKEOVERRIDES= SHELL=${HOST_SH:Q} \
	        ${HOST_GMAKE:Q} -j1 SHELL=${HOST_SH:Q} distclean) || exit 1; \
	fi; \
	rm -f ${GNU_OBJDIR:Q}/.configure-inputs ${GNU_OBJDIR:Q}/.configure-source \
	    ${GNU_OBJDIR:Q}/.configure-libtool ${GNU_OBJDIR:Q}/.configure-dependency \
	    ${GNU_OBJDIR:Q}/.configure-dependency-cache ${GNU_OBJDIR:Q}/.cleanup-makefile
	${HOST_PYTHON:Q} -B -S ${_GNU_CLEAN_HELPER:Q} --objdir ${.OBJDIR:Q} --output ${GNU_OBJDIR:Q}
