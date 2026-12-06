#	$NetBSD: Makefile,v 1.2.14.1 2026/06/24 07:14:09 jdc Exp $
#
# Makefile for amd64
#

MENUS_MD=	../i386/menus.md
# Keep message numbers stable. Load a configured language at startup.
SYSINST_BUILTIN_LANG=	en
MSG_MD=		../i386/msg.md.${SYSINST_BUILTIN_LANG} msg.mbr.${SYSINST_BUILTIN_LANG}
MD_OPTIONS=	BOOTSEL AOUT2ELF HAVE_INSTALL_IMAGE
LANGUAGES=de en es fr pl ru
NO_MBR=no
HAVE_DVD_IMAGE=yes

CPPFLAGS+=	-DBOOTSEL -DWSKBD

.include "../../Makefile.inc"
