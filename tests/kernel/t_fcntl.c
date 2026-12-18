/*	$NetBSD: t_fcntl.c,v 1.4 2023/08/05 08:05:16 riastradh Exp $	*/

/*-
 * Copyright (c) 2019 The NetBSD Foundation, Inc.
 * All rights reserved.
 *
 * This code is derived from software contributed to The NetBSD Foundation
 * by Christos Zoulas.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE NETBSD FOUNDATION, INC. AND CONTRIBUTORS
 * ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
 * TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE FOUNDATION OR CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */

#include <sys/param.h>
#include <sys/types.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <atf-c.h>
#include <fcntl.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

ATF_TC(getpath_vnode);
ATF_TC_HEAD(getpath_vnode, tc)
{  

	atf_tc_set_md_var(tc, "descr", "Checks fcntl(2) F_GETPATH for vnodes");
}

static const struct {
	const char *name;
	int rv;
} files[] = {
	{ "/bin/ls", 0 },
	{ "/bin/sh", 0 },
	{ "/dev/zero", 0 },
	{ "/dev/null", 0 },
	{ "/sbin/chown", 0 },
	{ "/", ENOENT },
};

ATF_TC_BODY(getpath_vnode, tc)
{
	char path[MAXPATHLEN];
	int fd, rv;

	for (size_t i = 0; i < __arraycount(files); i++) {
		fd = open(files[i].name, O_RDONLY|O_NOFOLLOW);
		ATF_REQUIRE_MSG(fd != -1, "Cannot open `%s'", files[i].name);
		rv = fcntl(fd, F_GETPATH, path);
		if (files[i].rv) {
			ATF_REQUIRE_MSG(errno == files[i].rv,
			    "Unexpected error %d != %d for `%s'", errno,
			    files[i].rv, files[i].name); 
		} else {
			ATF_REQUIRE_MSG(rv != -1,
			    "Can't get path for `%s' (%s)", files[i].name,
			    strerror(errno));
			ATF_REQUIRE_MSG(strcmp(files[i].name, path) == 0,
			    "Bad name `%s' != `%s'", path, files[i].name);
		close(fd);
		}
	}
}

ATF_TC(getpath_memfd);
ATF_TC_HEAD(getpath_memfd, tc)
{

	atf_tc_set_md_var(tc, "descr",
	    "Checks fcntl(2) F_GETPATH for fds created by memfd_create");
}

#define	MEMFD_NAME(name)	{ name, "memfd:" name }
static const struct {
	const char *bare;
	const char *prefixed;
} memfd_names[] = {
	MEMFD_NAME(""),
	MEMFD_NAME("some text"),
	MEMFD_NAME("memfd:"),
	MEMFD_NAME("../\\"),
};

ATF_TC_BODY(getpath_memfd, tc)
{
	char path[MAXPATHLEN];
	int fd, rv;

	for (size_t i = 0; i < __arraycount(memfd_names); i++) {
		fd = memfd_create(memfd_names[i].bare, 0);
		ATF_CHECK_MSG(fd != -1, "Failed to create memfd (%s)",
		    strerror(errno));
		if (fd == -1)
			continue;
		rv = fcntl(fd, F_GETPATH, path);
		ATF_CHECK_MSG(rv != -1, "Can't get path `%s' (%s)",
		    memfd_names[i].bare, strerror(errno));
		if (rv == -1)
			goto next;
		ATF_CHECK_MSG(strcmp(memfd_names[i].prefixed, path) == 0,
		    "Bad name `%s' != `%s'", path, memfd_names[i].prefixed);
next:		close(fd);
	}
}

ATF_TC(getfl_gc_marks);
ATF_TC_HEAD(getfl_gc_marks, tc)
{
	atf_tc_set_md_var(tc, "descr",
	    "F_GETFL excludes Unix socket garbage collector flags");
	atf_tc_set_md_var(tc, "timeout", "15");
}

ATF_TC_BODY(getfl_gc_marks, tc)
{
	int target[2], cycle[2], fds[2];
	char c = 0;
	union {
		struct cmsghdr align;
		char buf[CMSG_SPACE(sizeof(fds))];
	} control;
	struct iovec iov = { .iov_base = &c, .iov_len = 1 };
	struct msghdr msg = {
		.msg_iov = &iov, .msg_iovlen = 1,
		.msg_control = control.buf, .msg_controllen = sizeof(control.buf),
	};
	struct cmsghdr *cm;

	ATF_REQUIRE(socketpair(AF_LOCAL, SOCK_STREAM, 0, target) == 0);
	ATF_REQUIRE(socketpair(AF_LOCAL, SOCK_STREAM, 0, cycle) == 0);

	/*
	 * Queue the receiver itself and the peer of target[0] on it.
	 * EOF on target[0] tells us the collector has broken the cycle.
	 */
	fds[0] = cycle[1];
	fds[1] = target[1];
	memset(&control, 0, sizeof(control));
	cm = CMSG_FIRSTHDR(&msg);
	cm->cmsg_level = SOL_SOCKET;
	cm->cmsg_type = SCM_RIGHTS;
	cm->cmsg_len = CMSG_LEN(sizeof(fds));
	memcpy(CMSG_DATA(cm), fds, sizeof(fds));
	ATF_REQUIRE(sendmsg(cycle[0], &msg, 0) == 1);
	ATF_REQUIRE(close(target[1]) == 0);
	ATF_REQUIRE(close(cycle[1]) == 0);
	ATF_REQUIRE(close(cycle[0]) == 0);
	ATF_REQUIRE(read(target[0], &c, 1) == 0);
	ATF_CHECK_EQ(fcntl(target[0], F_GETFL), O_RDWR);
	ATF_REQUIRE(fcntl(target[0], F_SETFL, O_NONBLOCK) == 0);
	ATF_CHECK_EQ(fcntl(target[0], F_GETFL), O_RDWR | O_NONBLOCK);
	ATF_REQUIRE(close(target[0]) == 0);
}

ATF_TC_WITHOUT_HEAD(ofd_locks);
ATF_TC_BODY(ofd_locks, tc)
{
	struct flock fl = { .l_type = F_WRLCK, .l_whence = SEEK_SET,
	    .l_start = 2, .l_len = 3 };
	int fd, copy, other;

	ATF_REQUIRE((fd = open("ofd", O_RDWR | O_CREAT, 0600)) >= 0);
	ATF_REQUIRE((copy = dup(fd)) >= 0);
	ATF_REQUIRE((other = open("ofd", O_RDWR)) >= 0);
	ATF_REQUIRE(fcntl(fd, F_OFD_SETLK, &fl) == 0);
	ATF_REQUIRE(close(fd) == 0);

	ATF_REQUIRE(fcntl(copy, F_OFD_GETLK, &fl) == 0);
	ATF_CHECK_EQ(fl.l_type, F_UNLCK);
	fl.l_type = F_WRLCK;
	ATF_REQUIRE(fcntl(other, F_OFD_GETLK, &fl) == 0);
	ATF_CHECK_EQ(fl.l_type, F_WRLCK);
	ATF_CHECK_EQ(fl.l_pid, -1);
	ATF_REQUIRE_ERRNO(EINVAL, fcntl(other, F_OFD_SETLK, &fl) == -1);
	fl.l_pid = 0;
	ATF_CHECK(fcntl(other, F_SETLK, &fl) == -1);
	ATF_CHECK(flock(copy, LOCK_EX | LOCK_NB) == -1);
	ATF_REQUIRE(close(copy) == 0);
	ATF_REQUIRE(fcntl(other, F_OFD_SETLKW, &fl) == 0);
	ATF_REQUIRE(close(other) == 0);
}

ATF_TC_WITHOUT_HEAD(owner_ex);
ATF_TC_BODY(owner_ex, tc)
{
	struct f_owner_ex owner = { .type = F_OWNER_PGRP, .pid = getpgrp() };
	int fd = socket(AF_INET, SOCK_STREAM, 0);

	ATF_REQUIRE(fd != -1);
	ATF_REQUIRE(fcntl(fd, F_SETOWN_EX, &owner) == 0);
	ATF_CHECK_EQ(fcntl(fd, F_GETOWN), -getpgrp());
	ATF_REQUIRE(fcntl(fd, F_SETOWN, getpid()) == 0);
	ATF_REQUIRE(fcntl(fd, F_GETOWN_EX, &owner) == 0);
	ATF_CHECK_EQ(owner.type, F_OWNER_PID);
	ATF_CHECK_EQ(owner.pid, getpid());
	owner.pid = -1;
	ATF_REQUIRE_ERRNO(EINVAL, fcntl(fd, F_SETOWN_EX, &owner) == -1);
	ATF_REQUIRE(close(fd) == 0);
}

ATF_TP_ADD_TCS(tp)
{
	ATF_TP_ADD_TC(tp, owner_ex);
	ATF_TP_ADD_TC(tp, ofd_locks);
	ATF_TP_ADD_TC(tp, getpath_vnode);
	ATF_TP_ADD_TC(tp, getpath_memfd);
	ATF_TP_ADD_TC(tp, getfl_gc_marks);

	return atf_no_error();
}
