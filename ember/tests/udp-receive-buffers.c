/* SPDX-License-Identifier: BSD-2-Clause */
/* Origin: EmberBSD contributors (AI-assisted). */

/*
 * Verify the default UDP receive-buffer policy after a normal boot.
 * Build with cc -Wall -Wextra -o udp-receive-buffers udp-receive-buffers.c.
 * Run as an unprivileged user. Both sockets stay open through the checks
 * and bind only to loopback. The probe does not send packets.
 */

#include <sys/param.h>
#include <sys/socket.h>

#include <arpa/inet.h>
#include <err.h>
#include <stdio.h>
#include <unistd.h>

int
main(void)
{
	const int requests[] = { 1024 * 1024, 64 * 1024 };
	const struct sockaddr_in addr = {
		.sin_len = sizeof(addr),
		.sin_family = AF_INET,
		.sin_addr.s_addr = htonl(INADDR_LOOPBACK),
	};
	int fd[__arraycount(requests)];
	int failed = 0;
	size_t i;

	if (geteuid() == 0)
		errx(2, "run as an ordinary user");

	for (i = 0; i < __arraycount(requests); i++) {
		fd[i] = socket(AF_INET, SOCK_DGRAM, 0);
		if (fd[i] == -1)
			err(2, "socket");
		if (bind(fd[i], (const struct sockaddr *)&addr, sizeof(addr)) == -1)
			err(2, "bind loopback UDP socket");
	}

	for (i = 0; i < __arraycount(requests); i++) {
		int actual, result;
		socklen_t len = sizeof(actual);

		result = setsockopt(fd[i], SOL_SOCKET, SO_RCVBUF,
		    &requests[i], sizeof(requests[i]));
		if (result == -1)
			warn("SO_RCVBUF request %d", requests[i]);
		if (getsockopt(fd[i], SOL_SOCKET, SO_RCVBUF, &actual, &len) == -1)
			err(2, "getsockopt");
		if (len != sizeof(actual))
			errx(2, "unexpected SO_RCVBUF length %u", (unsigned int)len);
		printf("uid=%lu requested=%d actual=%d\n",
		    (unsigned long)geteuid(), requests[i], actual);
		if (result != 0 || actual < requests[i])
			failed = 1;
	}
	for (i = 0; i < __arraycount(requests); i++)
		close(fd[i]);
	return failed;
}
