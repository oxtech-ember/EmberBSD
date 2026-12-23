# Camera of Allwinner A133 tablets.  Nothing loads this module by default.

.include "../Makefile.inc"

.PATH: ${S}/arch/arm/sunxi
.PATH: ${S}/dev/i2c

KMOD=	sun50i_a133_camera
SRCS=	sun50i_a133_camera.c sun50i_a133_vin.c gcmipi.c

# A bring-up build: sysctl access to sensor and receiver registers.
.if defined(A133CAM_DEBUG)
CPPFLAGS+=	-DA133CAM_DEBUG
.endif

.include <bsd.kmodule.mk>
