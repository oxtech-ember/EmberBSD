/*	$NetBSD: rdate.c,v 1.22 2017/08/26 19:26:32 ginsbach Exp $	*/

/*
 * Copyright (c) 1994 Christos Zoulas
 * All rights reserved.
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
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
 * IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 * OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
 * IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
 * INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
 * NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
 * THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * rdate.c: Set the date from the specified host
 * 
 * 	Uses the rfc868 time protocol at socket 37.
 *	Time is returned as the number of seconds since
 *	midnight January 1st 1900.
 *	With -n, uses SNTP (RFC 4330) at socket 123.
 */
#include <sys/cdefs.h>
#ifndef lint
__RCSID("$NetBSD: rdate.c,v 1.22 2017/08/26 19:26:32 ginsbach Exp $");
#endif /* lint */

#include <sys/types.h>
#include <sys/socket.h>
#include <sys/time.h>

#include <netinet/in.h>

#include <err.h>
#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <util.h>

/* seconds from midnight Jan 1900 - 1970 */
#define DIFFERENCE 2208988800ULL

/* The SNTP message, and the places of the values in it. */
#define NTP_PORT	"123"		/* there can be no /etc/services */
#define NTP_LEN		48
#define NTP_CLIENT	0x23		/* version 4, mode 3 */
#define NTP_ORIGIN	24
#define NTP_RECEIVE	32
#define NTP_TRANSMIT	40
#define NTP_WAIT_MS	2000

static	void	usage(void);

static void
usage(void)
{
	(void) fprintf(stderr, "usage: %s [-46anps] host\n", getprogname());
	(void) fprintf(stderr, "  -4: use IPv4 addresses only\n");
	(void) fprintf(stderr, "  -6: use IPv6 addresses only\n");
	(void) fprintf(stderr, "  -a: use adjtime instead of instant change\n");
	(void) fprintf(stderr, "  -n: use SNTP instead of the RFC 868 protocol\n");
	(void) fprintf(stderr, "  -p: just print, don't set\n");
	(void) fprintf(stderr, "  -s: just set, don't print\n");
}

/* Microseconds since 1970.  This is right until 2106. */
static int64_t
ntp_time(const uint8_t *p)
{
	const uint32_t sec = (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
	const uint32_t frac = (uint32_t)p[4] << 24 | p[5] << 16 | p[6] << 8 | p[7];

	return (int64_t)(uint32_t)(sec - DIFFERENCE) * 1000000 +
	    (int64_t)(((uint64_t)frac * 1000000) >> 32);
}

static int64_t
local_time(void)
{
	struct timeval tv;

	if (gettimeofday(&tv, NULL) == -1)
		err(1, "Could not get local time of day");
	return (int64_t)tv.tv_sec * 1000000 + tv.tv_usec;
}

/*
 * Ask one server.  Set the difference from the local clock, in microseconds.
 */
static bool
sntp(int s, int64_t *offset)
{
	struct pollfd pfd = { .fd = s, .events = POLLIN };
	uint8_t msg[NTP_LEN] = { NTP_CLIENT }, cookie[8];
	static const uint8_t zero[8];
	int64_t sent, received;
	ssize_t len;

	/* The server returns this value, so that others cannot answer. */
	arc4random_buf(cookie, sizeof(cookie));
	memcpy(msg + NTP_TRANSMIT, cookie, sizeof(cookie));
	sent = local_time();
	if (send(s, msg, sizeof(msg), 0) != (ssize_t)sizeof(msg))
		return false;
	switch (poll(&pfd, 1, NTP_WAIT_MS)) {
	case -1:
		return false;
	case 0:
		errno = ETIMEDOUT;
		return false;
	}
	len = recv(s, msg, sizeof(msg), 0);
	received = local_time();
	if (len == -1)
		return false;
	/* A server (mode 4) with a correct clock, and the answer to us. */
	if (len != (ssize_t)sizeof(msg) || (msg[0] & 7) != 4 || msg[0] >> 6 == 3 ||
	    msg[1] == 0 || msg[1] > 15 ||
	    memcmp(msg + NTP_ORIGIN, cookie, sizeof(cookie)) != 0 ||
	    memcmp(msg + NTP_TRANSMIT, zero, sizeof(zero)) == 0) {
		errno = EPROTO;
		return false;
	}
	*offset = (ntp_time(msg + NTP_RECEIVE) - sent +
	    ntp_time(msg + NTP_TRANSMIT) - received) / 2;
	return true;
}

int
main(int argc, char *argv[])
{
	int             pr = 0, silent = 0, s;
	int		slidetime = 0;
	int		adjustment;
	uint32_t	data;
	time_t          tim;
	char           *hname;
	const char     *emsg = NULL;
	struct addrinfo	hints, *res, *res0;
	int             c;
	int		error;
	int		family = AF_UNSPEC;
	bool		ntp = false;
	int64_t		offset = 0, now;
	struct timeval	tv;

	adjustment = 0;
	while ((c = getopt(argc, argv, "46anps")) != -1)
		switch (c) {
		case '4':
			family = AF_INET;
			break;

		case '6':
			family  = AF_INET6;
			break;

		case 'a':
			slidetime++;
			break;

		case 'n':
			ntp = true;
			break;

		case 'p':
			pr++;
			break;

		case 's':
			silent++;
			break;

		default:
			usage();
			return 1;
		}

	if (argc - 1 != optind) {
		usage();
		return 1;
	}
	hname = argv[optind];

	memset(&hints, 0, sizeof (hints));
	hints.ai_family = family;
	hints.ai_socktype = ntp ? SOCK_DGRAM : SOCK_STREAM;
	hints.ai_flags = AI_CANONNAME;
	error = getaddrinfo(hname, ntp ? NTP_PORT : "time", &hints, &res0);
	if (error)
		errx(1, "%s: %s", gai_strerror(error), hname);

	for (res = res0, s = -1; res != NULL; res = res->ai_next) {
		s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
		if (s < 0) {
			emsg = "socket";
			continue;
		}

		if (connect(s, res->ai_addr, res->ai_addrlen)) {
			close(s);
			s = -1;
			emsg = "connect";
			continue;
		}

		if (ntp && !sntp(s, &offset)) {
			close(s);
			s = -1;
			emsg = "No time from the server";
			continue;
		}

		break;
	}
	if (s < 0)
		err(1, "%s", emsg);

	if (ntp) {
		now = local_time() + offset;
		tim = now / 1000000;
	} else {
		if (read(s, &data, sizeof(uint32_t)) != sizeof(uint32_t))
			err(1, "Could not read data");
		tim = ntohl(data) - DIFFERENCE;
		now = (int64_t)tim * 1000000;
	}
	(void) close(s);

	if (!pr) {
	    if (!slidetime) {
		    logwtmp("|", "date", "");
		    if (ntp)
			    now = local_time() + offset;
		    tv.tv_sec = now / 1000000;
		    tv.tv_usec = now % 1000000;
		    if (settimeofday(&tv, NULL) == -1)
			    err(1, "Could not set time of day");
		    logwtmp("{", "date", "");
	    } else {
		    if (!ntp)
			    offset = (tim - local_time() / 1000000) * 1000000;
		    adjustment = tv.tv_sec = offset / 1000000;
		    tv.tv_usec = offset % 1000000;
		    if (tv.tv_usec < 0) {
			    tv.tv_sec--;
			    tv.tv_usec += 1000000;
		    }
		    if (adjtime(&tv, NULL) == -1)
			    err(1, "Could not adjust time of day");
	    }
	}

	if (!silent) {
		(void) fputs(ctime(&tim), stdout);
		if (slidetime)
		    (void) fprintf(stdout, 
				   "%s: adjust local clock by %d seconds\n",
				   getprogname(), adjustment);
	}
	return 0;
}
