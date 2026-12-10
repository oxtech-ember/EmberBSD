/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

#include <sys/types.h>

#include <atf-c.h>
#include <pcap/pcap.h>

ATF_TC_WITHOUT_HEAD(offline_udp_filter);
ATF_TC_BODY(offline_udp_filter, tc)
{
	/* Ethernet, IPv4, and UDP from 192.0.2.1:12345 to 198.51.100.2:53. */
	static const u_char packet[60] = {
		0x02, 0x00, 0x00, 0x00, 0x00, 0x02,
		0x02, 0x00, 0x00, 0x00, 0x00, 0x01,
		0x08, 0x00,
		0x45, 0x00, 0x00, 0x20, 0x12, 0x34, 0x40, 0x00,
		0x40, 0x11, 0x3c, 0x62, 0xc0, 0x00, 0x02, 0x01,
		0xc6, 0x33, 0x64, 0x02,
		0x30, 0x39, 0x00, 0x35, 0x00, 0x0c, 0x00, 0x00,
		0x74, 0x65, 0x73, 0x74,
	};
	const struct pcap_pkthdr header = {
		.caplen = sizeof(packet),
		.len = sizeof(packet),
	};
	struct bpf_program filter;
	pcap_t *pcap;

	pcap = pcap_open_dead(DLT_EN10MB, 65535);
	ATF_REQUIRE(pcap != NULL);
	ATF_REQUIRE_MSG(pcap_compile(pcap, &filter, "udp dst port 53", 1,
	    PCAP_NETMASK_UNKNOWN) == 0, "%s", pcap_geterr(pcap));
	ATF_CHECK(pcap_offline_filter(&filter, &header, packet) != 0);
	pcap_freecode(&filter);

	ATF_REQUIRE_MSG(pcap_compile(pcap, &filter, "udp dst port 54", 1,
	    PCAP_NETMASK_UNKNOWN) == 0, "%s", pcap_geterr(pcap));
	ATF_CHECK_EQ(pcap_offline_filter(&filter, &header, packet), 0);
	pcap_freecode(&filter);
	pcap_close(pcap);
}

ATF_TP_ADD_TCS(tp)
{
	ATF_TP_ADD_TC(tp, offline_udp_filter);
	return atf_no_error();
}
