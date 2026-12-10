# $NetBSD: Makefile,v 1.2 2012/04/14 12:43:05 jruoho Exp $

.include <bsd.own.mk>

TESTSDIR=	${TESTSBASE}/usr.sbin/tcpdump

TESTS_SH=	t_tcpdump
TESTS_C+=	t_pcap_filter
LDADD.t_pcap_filter+=	-lpcap
DPADD.t_pcap_filter+=	${LIBPCAP}

.include <bsd.test.mk>
