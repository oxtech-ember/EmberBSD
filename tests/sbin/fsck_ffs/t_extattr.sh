# $NetBSD: t_extattr.sh,v 1.6 2025/04/19 02:07:43 rin Exp $
#
#  Copyright (c) 2021 The NetBSD Foundation, Inc.
#  All rights reserved.
# 
#  Redistribution and use in source and binary forms, with or without
#  modification, are permitted provided that the following conditions
#  are met:
#  1. Redistributions of source code must retain the above copyright
#     notice, this list of conditions and the following disclaimer.
#  2. Redistributions in binary form must reproduce the above copyright
#     notice, this list of conditions and the following disclaimer in the
#     documentation and/or other materials provided with the distribution.
# 
#  THIS SOFTWARE IS PROVIDED BY THE NETBSD FOUNDATION, INC. AND CONTRIBUTORS
#  ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
#  TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
#  PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE FOUNDATION OR CONTRIBUTORS
#  BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
#  CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
#  SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
#  INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
#  CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
#  ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
#  POSSIBILITY OF SUCH DAMAGE.
#

VND=vnd0
BDEV=/dev/${VND}
CDEV=/dev/r${VND}
IMG=fsimage
MNT=mnt

atf_test_case newfs_extattr_superblocks
atf_test_case fsck_extattr_alternates
atf_test_case fsck_extattr_enable cleanup
atf_test_case fsck_extattr_enable_corrupted cleanup
atf_test_case fsck_extattr_disable cleanup

cleanup()
{
	echo in cleanup
	umount -f "${MNT}" > /dev/null 2>&1 || true
	vnconfig -u "${VND}" > /dev/null 2>&1 || true
}

newfs_extattr_superblocks_head()
{
	atf_set "descr" "Check all FFSv2ea superblocks in both byte orders"
}

newfs_extattr_superblocks_body()
{
	for order in le be; do
		atf_check -o ignore newfs -F -B "${order}" -O 2ea \
		    -b 8k -f 1k -s 32m "${IMG}.${order}"
		atf_check -o 'match:^format[[:space:]]+FFSv2ea$' \
		    dumpfs -F -s "${IMG}.${order}"
		atf_check -o ignore fsck_ffs -F -fn "${IMG}.${order}"
	done
}

fsck_extattr_alternates_head()
{
	atf_set "descr" "Check old FFSv2ea alternates before skipping a clean file system"
}

fsck_extattr_alternates_body()
{
	for order in le be; do
		image="$IMG.$order"
		atf_check -o ignore newfs -F -B "$order" -O 2 \
		    -b 8k -f 1k -s 32m "$image"
		# Reproduce the old layout. Only the primary has FFSv2ea
		# magic (SBLOCK_UFS2 + offsetof(struct fs, fs_magic)).
		case "$order" in
		le) printf '\070\040\001\031' >magic ;;
		be) printf '\031\001\040\070' >magic ;;
		esac
		atf_check -e ignore dd if=magic of="$image" bs=1 \
		    seek=$((65536 + 1372)) conv=notrunc
		atf_check cp "$image" before
		atf_check -s exit:2 -o ignore -e ignore fsck_ffs -F -n "$image"
		atf_check cmp before "$image"
		atf_check -o ignore -e ignore fsck_ffs -F -p "$image"
		atf_check -o ignore -e ignore fsck_ffs -F -fn "$image"
		atf_check -o save:copies dumpfs -F -as "$image"
		atf_check awk '$1 == "format" { n++; if ($2 != "FFSv2ea") bad++ }
		    END { exit (n < 2 || bad) }' copies
		atf_check cp "$image" clean
		atf_check -o ignore -e ignore fsck_ffs -F -p "$image"
		atf_check cmp clean "$image"
	done
}

fsck_extattr_enable_head()
{
	atf_set "descr" "Checks fsck_ffs enabling extattrs"
	atf_set "require.user" "root";
}

fsck_extattr_enable_body()
{
	if [ $(uname -p) = vax ]; then
		atf_skip "port-vax/59287 vnd(4) can cause kernel crash"
	fi

	atf_check mkdir -p "${MNT}"

	atf_check -o ignore newfs -O2 -s 4m -F "${IMG}"
	atf_check vnconfig "${VND}" "${IMG}"

	# Verify that extattrs are disabled.
	atf_check -o ignore -e 'match:POSIX1e ACLs not supported by this fs' \
		tunefs -p enable "${CDEV}"
	atf_check mount -t ffs "${BDEV}" "${MNT}"
	atf_check touch "${MNT}/file"
	atf_check -s exit:1 -e ignore setextattr user name1 value1 "${MNT}/file"
	atf_check umount "${MNT}"

	# Enable extattrs.
	atf_check -o 'match:ENABLING EXTATTR SUPPORT' \
		fsck_ffs -c ea "${CDEV}"

	# Verify that extattrs are now enabled.
	atf_check -o 'match:POSIX1e ACLs set' -e ignore \
		tunefs -p enable "${CDEV}"
	atf_check mount -t ffs "${BDEV}" "${MNT}"
	atf_check touch "${MNT}/file"
	atf_check setextattr user testname testvalue "${MNT}/file"
	atf_check -o 'match:testvalue' getextattr user testname "${MNT}/file"
	atf_check umount "${MNT}"
	atf_check vnconfig -u "${VND}"
}

fsck_extattr_enable_cleanup()
{
	cleanup
}

fsck_extattr_enable_corrupted_head()
{
	atf_set "descr" "Checks fsck_ffs enabling extattrs with corruption"
	atf_set "require.user" "root";
}

fsck_extattr_enable_corrupted_body()
{
	if [ $(uname -p) = vax ]; then
		atf_skip "port-vax/59287 vnd(4) can cause kernel crash"
	fi

	atf_check mkdir -p "${MNT}"

	# Create an fs with extattrs enabled and set an extattr on the test file.
	atf_check -o ignore newfs -O2ea -b 8k -f 1k -s 4m -F "${IMG}"
	atf_check vnconfig "${VND}" "${IMG}"

	atf_check mount -t ffs "${BDEV}" "${MNT}"
	atf_check touch "${MNT}/file"
	atf_check setextattr user testname testvalue "${MNT}/file"
	atf_check -o 'match:testvalue' getextattr user testname "${MNT}/file"
	atf_check umount "${MNT}"

	# Find the location and size of the extattr block.
	extb0=$(printf 'cd file\niptrs\n' |
		fsdb -n "$CDEV" |
		grep 'di_extb 0' |
		awk '{print $3}')
	extsize=$(printf 'cd file\n' |
		fsdb -n "$CDEV" |
		grep EXTSIZE |
		tail -n 1 |
		awk '{print $4}' |
		sed 's,.*=,,')
	atf_check [ "$extb0" != 0 ]
	atf_check [ "$extsize" != 0 ]

	# Recreate the fs with extattrs disabled and set the extattr block
	# size/location of the new test file to the same values as the old
	# test file.  This simulates extattrs having been created in a
	# UFS2-non-ea file system before UFS2ea was invented.
	atf_check -o ignore newfs -O2 -b 8k -f 1k -s 4m -F "${IMG}"
	atf_check mount -t ffs "${BDEV}" "${MNT}"
	atf_check touch "${MNT}/file"
	atf_check umount "${MNT}"
	printf "cd file\nchextb 0 $extb0\n" | fsdb -N "$CDEV"
	printf "cd file\nchextsize $extsize\n" | fsdb -N "$CDEV"

	# Convert to enable extattrs.
	atf_check -o 'match:CLEAR EXTATTR FIELDS' \
		  -o 'match:ENABLING EXTATTR SUPPORT' \
		  fsck_ffs -y -c ea "${CDEV}"

	# Verify that the test file does not have the extattr.
	atf_check -o ignore fsck_ffs -n "${CDEV}"
	atf_check mount -t ffs "${BDEV}" "${MNT}"
	atf_check -s exit:1 -e 'match:Attribute not found' \
		  getextattr user testname "${MNT}/file"
	atf_check umount "${MNT}"
	atf_check vnconfig -u "${VND}"
}

fsck_extattr_enable_corrupted_cleanup()
{
	cleanup
}

fsck_extattr_disable_head()
{
	atf_set "descr" "Checks fsck_ffs disabling extattrs"
	atf_set "require.user" "root";
}

fsck_extattr_disable_body()
{
	if [ $(uname -p) = vax ]; then
		atf_skip "port-vax/59287 vnd(4) can cause kernel crash"
	fi

	atf_check mkdir -p "${MNT}"

	# Create an fs with extattrs enabled and set an extattr on the test file.
	atf_check -o ignore newfs -O2ea -b 8k -f 1k -s 4m -F "${IMG}"
	atf_check vnconfig "${VND}" "${IMG}"

	atf_check mount -t ffs "${BDEV}" "${MNT}"
	atf_check touch "${MNT}/file"
	atf_check setextattr user testname testvalue "${MNT}/file"
	atf_check -o 'match:testvalue' getextattr user testname "${MNT}/file"
	atf_check umount "${MNT}"

	# Convert to disable extattrs.
	atf_check -o 'match:CLEAR EXTATTR FIELDS' \
		  -o 'match:DISABLING EXTATTR SUPPORT' \
		  fsck_ffs -y -c no-ea "${CDEV}"

	# Verify that the test file does not have the test extattr.
	atf_check -o ignore fsck_ffs -n "${CDEV}"
	atf_check mount -t ffs "${BDEV}" "${MNT}"
	atf_check -s exit:1 \
	    -e 'match:getextattr: mnt/file: failed: Operation not supported' \
		  getextattr user testname "${MNT}/file"
	atf_check umount "${MNT}"

	# Convert to enable extattrs again.
	atf_check -o 'match:ENABLING EXTATTR SUPPORT' \
		  fsck_ffs -y -c ea ${CDEV}

	# Verify that the test extattr is still gone.
	atf_check -o ignore fsck_ffs -n "${CDEV}"
	atf_check mount -t ffs "${BDEV}" "${MNT}"
	atf_check -s exit:1 -e 'match:Attribute not found' \
		  getextattr user testname "${MNT}/file"
	atf_check umount "${MNT}"

	atf_check vnconfig -u "${VND}"
}

fsck_extattr_disable_cleanup()
{
	cleanup
}

atf_init_test_cases()
{
	atf_add_test_case newfs_extattr_superblocks
	atf_add_test_case fsck_extattr_alternates
	atf_add_test_case fsck_extattr_enable
	atf_add_test_case fsck_extattr_enable_corrupted
	atf_add_test_case fsck_extattr_disable
}
