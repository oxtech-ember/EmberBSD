/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define COM_REG_FIFO	2
#define COM_REG_IIR	2
#define FIFO_ENABLE	0x01
#define FIFO_RCV_RST	0x02
#define FIFO_XMT_RST	0x04
#define FIFO_TRIGGER_1	0x00
#define IIR_NOPEND	0x01
#define IIR_FIFO_MASK	0xc0
#define DW_APB_UART_CPR	0xf4
#define UART_CPR_FIFO_MODE 0x00ff0000u
#define COM_HW_FIFO	0x01
/* A BSD host has these from its own headers. */
#ifndef ISSET
#define ISSET(t, f)	((t) & (f))
#endif
#ifndef SET
#define SET(t, f)	((t) |= (f))
#endif
#ifndef __SHIFTOUT
#define __SHIFTOUT(x, m) (((x) & (m)) / ((m) & (~(m) + 1)))
#endif

struct model {
	bool has_fifo;		/* the hardware has a FIFO */
	bool fifo_on;
	uint32_t cpr;
	unsigned cpr_reads;
	int property;		/* "fifolen"; negative: not set */
};

struct com_regs {
	int cr_iot;
	int cr_ioh;
};

struct com_softc {
	struct com_regs sc_regs;
	unsigned sc_fifolen;
	int sc_hwflags;
};

static struct model m;

static bool
prop_dictionary_get_uint(void *dict, const char *key, unsigned *value)
{
	(void)dict;
	assert(strcmp(key, "fifolen") == 0);
	if (m.property < 0)
		return false;
	*value = (unsigned)m.property;
	return true;
}

static uint32_t
bus_space_read_4(int iot, int ioh, int offset)
{
	(void)iot;
	(void)ioh;
	assert(offset == DW_APB_UART_CPR);
	m.cpr_reads++;
	return m.cpr;
}

static __attribute__((__unused__)) void
CSR_WRITE_1(struct com_regs *regs, int reg, int value)
{
	(void)regs;
	assert(reg == COM_REG_FIFO);
	m.fifo_on = m.has_fifo && (value & FIFO_ENABLE) != 0;
}

static __attribute__((__unused__)) uint8_t
CSR_READ_1(struct com_regs *regs, int reg)
{
	(void)regs;
	assert(reg == COM_REG_IIR);
	return IIR_NOPEND | (m.fifo_on ? IIR_FIFO_MASK : 0);
}

static __attribute__((__unused__)) void
delay(int us)
{
	(void)us;
}

static void
probe(struct com_softc *sc)
{
	struct com_regs *regsp = &sc->sc_regs;
	void *dict = NULL;
	const char *fifo_msg;
	uint32_t cpr;

#include "probe.inc"
	(void)fifo_msg;
}

static void
check(const char *name, bool has_fifo, uint32_t cpr, int property,
    unsigned fifolen, bool fifo, unsigned cpr_reads)
{
	struct com_softc sc = { .sc_hwflags = 0 };

	m = (struct model){ .has_fifo = has_fifo, .cpr = cpr,
	    .property = property };
	probe(&sc);
	if (sc.sc_fifolen != fifolen ||
	    (ISSET(sc.sc_hwflags, COM_HW_FIFO) != 0) != fifo ||
	    m.fifo_on != (fifo && has_fifo) || m.cpr_reads != cpr_reads) {
		printf("FAIL: %s: fifolen %u, flags %d, FIFO %s, %u CPR reads\n",
		    name, sc.sc_fifolen, sc.sc_hwflags,
		    m.fifo_on ? "on" : "off", m.cpr_reads);
		assert(!"the probe result is wrong");
	}
}

int
main(void)
{
	/* The register that tells the depth is absent, the FIFO is not. */
	check("no CPR", true, 0, -1, 16, true, 1);
	check("no FIFO", false, 0, -1, 1, false, 1);
	check("CPR", true, 4u << 16, -1, 64, true, 1);
	check("fifo-size property", true, 0, 32, 32, true, 0);
	check("property says none", true, 4u << 16, 0, 1, false, 0);
	puts("PASS: the DesignWare UART uses its FIFO when CPR reads zero");
	return 0;
}
