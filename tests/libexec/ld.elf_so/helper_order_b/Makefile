LIB=		h_helper_order_b
SRCS=		h_helper_order_b.c

ORDERC_cmd=	cd ${.CURDIR}/../helper_order_c && ${PRINTOBJDIR}
ORDERCDIR=	${ORDERC_cmd:sh}
LDADD+=		-Wl,-rpath,${TESTSDIR} -L${ORDERCDIR} -lh_helper_order_c

.include "../helper.mk"
