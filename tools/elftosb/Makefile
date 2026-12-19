# $NetBSD: Makefile,v 1.3 2018/05/19 17:48:51 christos Exp $

HOSTPROGNAME=	${_TOOL_PREFIX}elftosb
HOSTPROG_CXX=	${_TOOL_PREFIX}elftosb
HOST_SRCDIR=	external/bsd/elftosb/usr.sbin/elftosb

.include "${.CURDIR}/../Makefile.host"

# Use the C++ dialect selected by the elftosb sources.  The libc++ headers
# of a native EmberBSD host need C++11 or later, so raise the C++03 dialect.
HOST_CXXFLAGS+=	${CXXFLAGS:M-std=*:u:S/-std=gnu++03/-std=gnu++11/:S/-std=c++03/-std=c++11/}
