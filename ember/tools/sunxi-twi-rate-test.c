/*
 * Origin: EmberBSD - the Allwinner TWI bus speed and its clock divider.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define TWSI_BAUDRATE	3
#define TWI_CCR_CLK_M	0x78
#define TWI_CCR_CLK_N	0x07
#ifndef __SHIFTIN		/* A BSD host has it. */
#define __SHIFTIN(v, m)	(((v) * ((m) & -(m))) & (m))
#endif
#define delay(us)	((void)0)

typedef unsigned int u_int;
struct gttwsi_softc { uint32_t baud; };

static uint32_t property;	/* 0: the node has none */

static int
of_getprop_uint32(int phandle, const char *name, uint32_t *valp)
{
	assert(strcmp(name, "ember,bus-frequency") == 0);
	if (property == 0)
		return -1;
	*valp = property;
	return 0;
}

static uint32_t
gttwsi_read_4(struct gttwsi_softc *sc, uint32_t reg)
{
	return sc->baud;
}

static void
gttwsi_write_4(struct gttwsi_softc *sc, uint32_t reg, uint32_t val)
{
	assert(reg == TWSI_BAUDRATE);
	sc->baud = val;
}

#include "sunxi-twi-rate.inc"

/* The bus speed that the programmed divider gives from 24 MHz. */
static u_int
programmed(uint32_t value)
{
	struct gttwsi_softc sc = { 0 };
	u_int rate, n, m;

	property = value;
	rate = sunxi_twi_bus_rate(1);
	sunxi_twi_set_clock(&sc, 24000000, rate);
	n = sc.baud & TWI_CCR_CLK_N;
	m = (sc.baud & TWI_CCR_CLK_M) >> 3;
	return sunxi_twi_calc_rate(24000000, n, m);
}

int
main(void)
{
	assert(programmed(0) == 100000);
	assert(programmed(200000) == 200000);
	assert(programmed(400000) == 400000);
	/* A value outside standard and fast mode keeps the default. */
	assert(programmed(50000) == 100000);
	assert(programmed(3400000) == 100000);
	puts("Allwinner TWI bus speed: default, vendor and limits passed");
	return 0;
}
