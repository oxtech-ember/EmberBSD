# Keep floating-point operations on the correct side of fesetround().
# Clang does not implement dynamic rounding on 32-bit ARM.
.if ${ACTIVE_CC} != "clang" || ${MACHINE_CPU} != "arm"
COPTS+=	-frounding-math
.endif
