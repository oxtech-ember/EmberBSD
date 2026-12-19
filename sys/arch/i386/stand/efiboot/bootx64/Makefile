#	$NetBSD: Makefile,v 1.7 2026/11/22 19:30:33 jakllsch Exp $

PROG=		bootx64.efi
OBJFMT=		pei-x86-64
NEWVERSWHAT=	"EFI Boot (x64)"

EXTRA_SOURCES=	efibootx64.c startprog64.S multiboot64.S amdfch_reset.c
EXTRA_SOURCES+=	trial_reset.c intel_tco_reset.c
CPPFLAGS+=	-DEFIBOOT_TRIAL_RESET

CPUFLAGS=	-march=x86-64 -mtune=generic
COPTS=		-mno-red-zone
CPPFLAGS+=	-DEFI_FUNCTION_WRAPPER

# Follow the suit of Makefile.kern.inc; needed for the lfs64 union
# accessors -- they don't actually dereference the resulting pointer,
# just use it for type-checking.
CWARNFLAGS+=	${CC_WNO_ADDRESS_OF_PACKED_MEMBER}

.include "${.CURDIR}/../Makefile.efiboot"
