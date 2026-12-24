#	$NetBSD$
#
# The Lua host of Spark for a static appliance.  EMBER_SPARK_SOURCE is a
# checkout of EmberBSD-Spark, and EMBER_WOLFSSL_PREFIX has libcurl with wolfSSL.

PROG=		agent-lua
SRCS=		main.c service.c http.c fs.c process.c equipment.c
MAN=
BINDIR?=	/usr/bin

.include <bsd.own.mk>

.if empty(EMBER_SPARK_SOURCE)
.error Set EMBER_SPARK_SOURCE to a checkout of EmberBSD-Spark
.endif
.PATH:		${EMBER_SPARK_SOURCE}/src

EMBER_WOLFSSL_PREFIX?=	${DESTDIR}/usr/pkg
CPPFLAGS+=	-DSPARK_NO_BLUETOOTH -DCURL_STATICLIB
CPPFLAGS+=	-I${EMBER_WOLFSSL_PREFIX}/include
LDADD+=		-llua -L${EMBER_WOLFSSL_PREFIX}/lib -lcurl -lwolfssl
LDADD+=		-lprop -lm -lpthread
DPADD+=		${LIBLUA} ${LIBPROP} ${LIBM} ${LIBPTHREAD}

.include <bsd.prog.mk>
