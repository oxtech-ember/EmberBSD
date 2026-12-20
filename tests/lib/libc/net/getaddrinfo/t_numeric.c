/*	$NetBSD$	*/

/*-
 * Copyright (c) 2026 The EmberBSD Project.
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
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.
 */

#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <string.h>

#include <atf-c.h>

static int
lookup(const char *host, int family, int flags, struct addrinfo **res)
{
	struct addrinfo hints;

	memset(&hints, 0, sizeof(hints));
	hints.ai_family = family;
	hints.ai_flags = flags;
	return getaddrinfo(host, NULL, &hints, res);
}

ATF_TC(numeric_other_family);
ATF_TC_HEAD(numeric_other_family, tc)
{
	atf_tc_set_md_var(tc, "descr",
	    "Reject numeric addresses of the other family without DNS");
}
ATF_TC_BODY(numeric_other_family, tc)
{
	struct addrinfo *res;

	ATF_CHECK_EQ(lookup("192.0.2.1", AF_INET, 0, &res), 0);
	if (res != NULL)
		freeaddrinfo(res);
	ATF_CHECK_EQ(lookup("2001:db8::1", AF_INET6, 0, &res), 0);
	if (res != NULL)
		freeaddrinfo(res);
	ATF_CHECK_EQ(lookup("localhost", AF_INET, 0, &res), 0);
	if (res != NULL)
		freeaddrinfo(res);
	ATF_CHECK_EQ(lookup("192.0.2.1", AF_INET6, 0, &res), EAI_NONAME);
	ATF_CHECK_EQ(lookup("2001:db8::1", AF_INET, 0, &res), EAI_NONAME);
	ATF_CHECK_EQ(lookup("fe80::1%lo0", AF_INET, 0, &res), EAI_NONAME);
}

ATF_TC(v4mapped_numeric);
ATF_TC_HEAD(v4mapped_numeric, tc)
{
	atf_tc_set_md_var(tc, "descr",
	    "Map an IPv4 literal to IPv6 without DNS");
}
ATF_TC_BODY(v4mapped_numeric, tc)
{
	struct addrinfo *res;
	const struct sockaddr_in6 *sin6;
	static const unsigned char expected[16] = {
	    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 192, 0, 2, 1
	};

	ATF_REQUIRE_EQ(lookup("192.0.2.1", AF_INET6, AI_V4MAPPED, &res), 0);
	ATF_REQUIRE(res != NULL);
	ATF_CHECK_EQ(res->ai_family, AF_INET6);
	ATF_REQUIRE_EQ(res->ai_addrlen, sizeof(*sin6));
	sin6 = (const struct sockaddr_in6 *)(const void *)res->ai_addr;
	ATF_CHECK(memcmp(&sin6->sin6_addr, expected, sizeof(expected)) == 0);
	freeaddrinfo(res);
}

ATF_TC(scoped_numeric);
ATF_TC_HEAD(scoped_numeric, tc)
{
	atf_tc_set_md_var(tc, "descr",
	    "Keep scoped IPv6 numeric addresses in the IPv6 family");
}
ATF_TC_BODY(scoped_numeric, tc)
{
	struct addrinfo *res;

	ATF_CHECK_EQ(lookup("fe80::1%lo0", AF_INET6, 0, &res), 0);
	if (res != NULL)
		freeaddrinfo(res);
}

ATF_TP_ADD_TCS(tp)
{
	ATF_TP_ADD_TC(tp, numeric_other_family);
	ATF_TP_ADD_TC(tp, v4mapped_numeric);
	ATF_TP_ADD_TC(tp, scoped_numeric);
	return atf_no_error();
}
