/*	$NetBSD: t_posix_fallocate.c,v 1.1 2015/01/31 23:06:57 christos Exp $	*/

/*-
 * Copyright 2015, Google Inc. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 *  * Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 *  * Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *  * Neither the name of Google nor the names of its contributors may
 *    be used to endorse or promote products derived from this software
 *    without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
 * LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */

#include <sys/cdefs.h>
__RCSID("$NetBSD: t_posix_fallocate.c,v 1.1 2015/01/31 23:06:57 christos Exp $");

#include <sys/mman.h>
#include <sys/stat.h>

#include <atf-c.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

ATF_TC_WITHOUT_HEAD(ebadf);
ATF_TC_BODY(ebadf, tc)
{
	int rc, saved;

	errno = 1111;
	rc = posix_fallocate(-1, 0, 4096);
	saved = errno;
	if (rc == -1 && saved != 1111)
		atf_tc_fail("Should return error %s without setting errno.",
		    strerror(saved));
	if (rc != EBADF)
		atf_tc_fail("returned %s but expected %s.",
		    strerror(saved), strerror(EBADF));
	if (saved != 1111)
		atf_tc_fail("errno should be %d but got changed to %d.",
		    1111, saved);
}

ATF_TC_WITHOUT_HEAD(reserve);
ATF_TC_BODY(reserve, tc)
{
	struct stat st;
	int fd;
	long can;

	ATF_REQUIRE((fd = open("file", O_RDWR | O_CREAT | O_TRUNC, 0600)) >= 0);
	ATF_REQUIRE(write(fd, "x", 1) == 1);
	can = fpathconf(fd, _PC_FALLOC);
	ATF_REQUIRE(can == 0 || can == 1);
	ATF_CHECK_EQ(pathconf("file", _PC_FALLOC), can);
	ATF_CHECK_EQ(posix_fallocate(fd, 0, 0), EINVAL);
	ATF_CHECK_EQ(posix_fallocate(fd, 4096, 8192), can ? 0 : ENOTSUP);
	ATF_REQUIRE(fstat(fd, &st) == 0);
	ATF_CHECK_EQ(st.st_size, can ? 12288 : 1);
	ATF_CHECK_EQ(lseek(fd, 0, SEEK_CUR), 1);
	ATF_REQUIRE(close(fd) == 0);
}

ATF_TC_WITHOUT_HEAD(sealed);
ATF_TC_BODY(sealed, tc)
{
	int fd;

	ATF_REQUIRE((fd = memfd_create("reserve", MFD_ALLOW_SEALING)) >= 0);
	ATF_CHECK_EQ(fpathconf(fd, _PC_FALLOC), 1);
	ATF_REQUIRE(posix_fallocate(fd, 0, 8192) == 0);
	ATF_REQUIRE(fcntl(fd, F_ADD_SEALS, F_SEAL_GROW) == 0);
	ATF_CHECK_EQ(posix_fallocate(fd, 0, 4096), 0);
	ATF_CHECK_EQ(posix_fallocate(fd, 8192, 1), EPERM);
	ATF_CHECK_EQ(lseek(fd, 0, SEEK_END), 8192);
	ATF_REQUIRE(close(fd) == 0);
}

ATF_TP_ADD_TCS(tp)
{
	ATF_TP_ADD_TC(tp, reserve);
	ATF_TP_ADD_TC(tp, sealed);
	ATF_TP_ADD_TC(tp, ebadf);
	return atf_no_error();
}
