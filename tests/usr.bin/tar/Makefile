# $NetBSD: Makefile,v 1.6 2026/04/30 13:31:47 simonb Exp $

NOMAN=

.include <bsd.own.mk>
.include "${NETBSDSRCDIR}/external/bsd/libarchive/source.mk"
LIBARCHIVE=${LIBARCHIVEDIR}

TESTSDIR=	${TESTSBASE}/usr.bin/tar

BINDIR=                 ${TESTSDIR}
PROGS+=	h_tar
TESTS_SH+=	t_tar

CPPFLAGS+=-I${LIBARCHIVE}/test_utils -I${LIBARCHIVE}/tar -I.
CPPFLAGS+=-I${LIBARCHIVE}/tar/test -I${NETBSDSRCDIR}/external/bsd/libarchive/include
CPPFLAGS+=-I${LIBARCHIVE}/libarchive
CPPFLAGS+=-DPLATFORM_CONFIG_H='"config_netbsd.h"'

.PATH: ${LIBARCHIVE}/tar/test ${LIBARCHIVE}/test_utils

DPADD+=	${LIBARCHIVE} ${LIBEXPAT} ${LIBBZ2} ${LIBLZMA} ${LIBZ} \
	${LIBCRYPTO} ${LIBPTHREAD}
LDADD+=	-larchive -lexpat -lbz2 -llzma -lz -lcrypto -lpthread  
.include "${NETBSDSRCDIR}/external/bsd/zstd/Makefile.zstd"
PROGDPLIBS+=	${ZSTDDPLIBS}	# XXX needed by libarchive

SRCS.h_tar= \
test_main.c \
test_utils.c \
test_option_P_upper.c \
test_option_ignore_zeros.c \
test_copy_data_warning.c \
test_crlf_mtree.c \
test_edit_pathname_hardlink.c \
test_list_item.c \
test_option_group.c \
test_option_mode.c \
test_option_mtime.c \
test_option_owner.c \
test_option_safe_writes.c \
test_option_stdout_size_exceeds_declared.c \
test_0.c \
test_bad_header_checksum.c \
test_basic.c \
test_copy.c \
test_empty_mtree.c \
test_extract_tar_Z.c \
test_extract_tar_bz2.c \
test_extract_tar_grz.c \
test_extract_tar_gz.c \
test_extract_tar_lrz.c \
test_extract_tar_lz.c \
test_extract_tar_lz4.c \
test_extract_tar_lzma.c \
test_extract_tar_lzo.c \
test_extract_tar_xz.c \
test_extract_tar_zstd.c \
test_format_newc.c \
test_help.c \
test_leading_slash.c \
test_missing_file.c \
test_option_C_mtree.c \
test_option_C_upper.c \
test_option_H_upper.c \
test_option_L_upper.c \
test_option_O_upper.c \
test_option_T_upper.c \
test_option_U_upper.c \
test_option_X_upper.c \
test_option_a.c \
test_option_acls.c \
test_option_b.c \
test_option_b64encode.c \
test_option_exclude.c \
test_option_exclude_vcs.c \
test_option_fflags.c \
test_option_gid_gname.c \
test_option_grzip.c \
test_option_j.c \
test_option_k.c \
test_option_keep_newer_files.c \
test_option_lrzip.c \
test_option_lz4.c \
test_option_lzma.c \
test_option_lzop.c \
test_option_n.c \
test_option_newer_than.c \
test_option_nodump.c \
test_option_older_than.c \
test_option_passphrase.c \
test_option_q.c \
test_option_r.c \
test_option_s.c \
test_option_uid_uname.c \
test_option_uuencode.c \
test_option_xattrs.c \
test_option_xz.c \
test_option_z.c \
test_option_zstd.c \
test_patterns.c \
test_print_longpath.c \
test_stdio.c \
test_strip_components.c \
test_symlink_dir.c \
test_version.c \
test_windows.c

FILESDIR=       ${TESTSDIR}
FILES=\
test_bad_header_checksum.tar.uu \
test_copy_data_warning.lzh.uu \
test_edit_pathname_hardlink.tar.Z.uu \
test_extract.tar.Z.uu \
test_extract.tar.bz2.uu \
test_extract.tar.grz.uu \
test_extract.tar.gz.uu \
test_extract.tar.lrz.uu \
test_extract.tar.lz.uu \
test_extract.tar.lz4.uu \
test_extract.tar.lzma.uu \
test_extract.tar.lzo.uu \
test_extract.tar.xz.uu \
test_extract.tar.zst.uu \
test_leading_slash.tar.uu \
test_list_item.tar.uu \
test_option_keep_newer_files.tar.Z.uu \
test_option_passphrase.zip.uu \
test_option_s.tar.Z.uu \
test_option_stdout_size_exceeds_declared_deflate.zip.uu \
test_option_stdout_size_exceeds_declared_stored.zip.uu \
test_patterns_2.tar.uu \
test_patterns_3.tar.uu \
test_patterns_4.tar.uu \
test_print_longpath.tar.Z.uu

.include <bsd.test.mk>

# Generate the list from the tests linked into this helper.
.NOPATH: list.h
test_main.o test_main.d: list.h

CLEANFILES+=list.h

list.h: ${SRCS.h_tar} Makefile
	${TOOL_GREP} -h '^DEFINE_TEST(' ${.ALLSRC} > ${.TARGET}

COPTS.test_main.c+=	${CC_WNO_STRINGOP_OVERFLOW}
COPTS.test_option_b.c+=	${CC_WNO_STRINGOP_OVERFLOW}
