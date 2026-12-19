/*	$NetBSD$	*/

/*
 * Copyright (c) 2026 The EmberBSD Project
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

/*
 * Chip-specific operations of the Realtek RTS5264: hardware setup, card
 * power, card clock and over-current protection.  The common command and
 * data paths stay in rtsx.c.
 *
 * Realtek publishes no datasheet.  The register sequence follows the
 * behaviour of the Linux rtsx_pci/rts5264 driver; this is an independent
 * implementation of it.  The card runs with 3.3 V signals at up to
 * 25 MHz.  UHS-I modes, SD Express and runtime power management are not
 * implemented.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/device.h>
#include <sys/systm.h>

#include <dev/ic/rtsxreg.h>
#include <dev/ic/rtsxvar.h>

#include <dev/sdmmc/sdmmcvar.h>

struct rtsx_regval {
	uint16_t	reg;
	uint8_t		mask;
	uint8_t		val;
};

/*
 * Write one chip register.  The chip echoes the data byte, and
 * rtsx_write() checks the echo, so keep the value inside the mask.
 */
static int
rtsx_5264_write(struct rtsx_softc *sc, uint16_t reg, uint8_t mask,
    uint8_t val)
{

	KASSERT((val & ~mask) == 0);
	return rtsx_write(sc, reg, mask, val);
}

static int
rtsx_5264_write_table(struct rtsx_softc *sc, const struct rtsx_regval *t,
    size_t n)
{
	size_t i;
	int error;

	for (i = 0; i < n; i++) {
		error = rtsx_5264_write(sc, t[i].reg, t[i].mask, t[i].val);
		if (error) {
			aprint_error_dev(sc->sc_dev,
			    "couldn't write register 0x%04x, error %d\n",
			    t[i].reg, error);
			return error;
		}
	}
	return 0;
}

#define	RTSX_5264_TABLE(sc, t)	\
	rtsx_5264_write_table((sc), (t), __arraycount(t))

/* Keep PCIe ASPM off in the chip; DMA times out with it. */
static const struct rtsx_regval rtsx_5264_aspm_off[] = {
	{ RTSX_ASPM_FORCE_CTL, 0x33, 0x30 },
	{ RTSX_SD_CFG1, RTSX_SD_ASYNC_FIFO_NOT_RST, 0 },
};

static const struct rtsx_regval rtsx_5264_setup[] = {
	{ RTSX_CLK_DIV, 0x07, 0x07 },
	{ RTSX_HOST_SLEEP_STATE, 0x03, 0x00 },
	{ RTSX_CARD_CLK_EN, 0x1e, 0x00 },
	{ RTSX_CHANGE_LINK_STATE, 0x0a, 0x00 },
	{ RTSX_5264_CARD_DRIVE_SEL, 0xff, 0x41 },
	{ RTSX_SSC_CTL1, 0xff, RTSX_SSC_8X_EN | RTSX_SSC_SEL_4M },
};

static const struct rtsx_regval rtsx_5264_setup2[] = {
	{ RTSX_CHANGE_LINK_STATE, 0x16, 0x10 },
	{ RTSX_IRQSTAT0, RTSX_LINK_READY_INT, RTSX_LINK_READY_INT },
	{ RTSX_PERST_GLITCH_WIDTH, 0xff, 0x80 },
	{ RTSX_RCCTL, 0x01, RTSX_RCCTL_F_400K },
	{ RTSX_NFTS_TX_CTRL, RTSX_INT_READ_CLR, 0x00 },
	{ RTSX_5264_PM_CLK_FORCE_CTL, 0x01, 0x01 },
};

/* Over-current limits of the three LDOs and the over-voltage detector. */
static const struct rtsx_regval rtsx_5264_ocp_limits[] = {
	{ RTSX_5264_LDO1_CFG0, 0xe0, 0x80 },	/* 1150 mA */
	{ RTSX_5264_LDO1_CFG0, 0x0c, 0x0c },	/* limit 2000 mA */
	{ RTSX_5264_LDO2_CFG0, 0xe0, 0x60 },	/* 950 mA */
	{ RTSX_5264_LDO2_CFG0, 0x0c, 0x0c },
	{ RTSX_5264_LDO3_CFG0, 0xe0, 0x60 },	/* 710 mA */
	{ RTSX_5264_LDO3_CFG0, 0x0c, 0x0c },	/* limit 1500 mA */
	{ RTSX_5264_OVP_DET, 0x03, 0x01 },	/* 1.6 V */
	{ RTSX_5264_OCPGLITCH, 0xff, 0x55 },	/* 800 us */
};

static const struct rtsx_regval rtsx_5264_ocp_on[] = {
	{ RTSX_5264_LDO1_CFG0, 0x12, 0x12 },
	{ RTSX_5264_LDO2_CFG0, 0x12, 0x12 },
	{ RTSX_5264_LDO3_CFG0, 0x12, 0x12 },
	{ RTSX_5264_OVP_DET, 0x04, 0x04 },
	{ RTSX_5264_OCPCTL, 0xcc, 0xcc },
	{ RTSX_5264_OCP_VDD3_CTL, 0x0c, 0x0c },
	{ RTSX_5264_OVP_CTL, 0x0c, 0x0c },
};

static const struct rtsx_regval rtsx_5264_ocp_off[] = {
	{ RTSX_5264_OCPCTL, 0xcc, 0x00 },
	{ RTSX_5264_OCP_VDD3_CTL, 0x0c, 0x00 },
	{ RTSX_5264_OVP_CTL, 0x0c, 0x00 },
	{ RTSX_5264_LDO1_CFG0, 0x12, 0x00 },
	{ RTSX_5264_LDO2_CFG0, 0x12, 0x00 },
	{ RTSX_5264_LDO3_CFG0, 0x12, 0x00 },
	{ RTSX_5264_OVP_DET, 0x04, 0x00 },
};

/* Set and then release the clear bits of the protection status. */
static const struct rtsx_regval rtsx_5264_ocp_clear[] = {
	{ RTSX_5264_OCPCTL, 0x33, 0x33 },
	{ RTSX_5264_OCP_VDD3_CTL, 0x03, 0x03 },
	{ RTSX_5264_OVP_CTL, 0x03, 0x03 },
};

static const struct rtsx_regval rtsx_5264_ocp_release[] = {
	{ RTSX_5264_OCPCTL, 0x33, 0x00 },
	{ RTSX_5264_OCP_VDD3_CTL, 0x03, 0x00 },
	{ RTSX_5264_OVP_CTL, 0x03, 0x00 },
};

static const struct rtsx_regval rtsx_5264_oobs_poll[] = {
	{ RTSX_5264_OOBS_OFF_TIMER, 0xff, 0x32 },
	{ RTSX_5264_OOBS_ON_TIMER, 0xff, 0x05 },
	{ RTSX_5264_VCM_ON_TIMER, 0xff, 0x83 },
	{ RTSX_5264_OOBS_POLLING, 0xff, 0xde },
};

/* Register values for revision B chips. */
static const uint8_t rtsx_5264_b_fuse_default[] = {	/* from 0xff14 */
	0x79, 0xff, 0x3d, 0xfe, 0x5b, 0xff, 0x3e, 0xfe,
	0x00, 0xff, 0x3f, 0xfe, 0x81, 0xff, 0x3c, 0xfe,
};

/* Bytes 4 and 5 (0xff28) take the PHY revision register. */
static const uint8_t rtsx_5264_b_fixed[] = {		/* from 0xff24 */
	0x79, 0x5b, 0x00, 0x40, 0x00, 0x00, 0x19, 0x40,
	0x20, 0xda, 0x0a, 0x40, 0x20, 0xd2, 0x0a, 0x40,
};

static const struct rtsx_regval rtsx_5264_finish[] = {
	{ RTSX_5264_PME_FORCE_CTL, 0x03, 0x00 },	/* efuse off */
	{ RTSX_5264_AUTOLOAD_CFG2, 0x40, 0x00 },
	{ RTSX_5264_LDO12_CFG, 0xc0, 0x00 },
	{ RTSX_5264_CDGW, 0xff, 0x01 },
	{ RTSX_5264_CKMUX_MBIAS_PWR, 0x40, 0x40 },
	{ RTSX_5264_CMD_OE_START_EARLY, 0x07, 0x01 },
	{ RTSX_5264_DAT_OE_START_EARLY, 0x07, 0x01 },
	{ RTSX_SSC_DIV_N_0, 0xff, 0x5d },
	{ RTSX_5264_PWR_CUT, 0xf0, 0xf0 },
	{ RTSX_5264_L1SUB_CONFIG1, 0x01, 0x00 },
	{ RTSX_5264_L1SUB_CONFIG3, 0xff, 0x00 },
	{ RTSX_5264_AUTOLOAD_CFG4, 0x20, 0x00 },	/* no 16 MHz aux */
	{ RTSX_5264_AUTOLOAD_CFG4, 0x40, 0x00 },	/* release PRSNT# */
	{ RTSX_5264_PCLK_CTL, 0x20, 0x20 },
	{ RTSX_OLT_LED_CTL, 0x0f, 0x02 },
};

/* The chip stays powered: there is no runtime power management here. */
static const struct rtsx_regval rtsx_5264_power_policy[] = {
	{ RTSX_5264_PETXCFG, 0x80, 0x80 },			/* CLKREQ# low */
	{ RTSX_PWD_SUSPEND_EN, 0xff, 0xff },
	{ RTSX_RBCTL, 0x20, 0x00 },
	{ RTSX_5264_AUTOLOAD_CFG4, 0x10, 0x00 },	/* 400 kHz RC */
	{ RTSX_5264_AUTOLOAD_CFG3, 0x01, 0x00 },
	{ RTSX_5264_PME_FORCE_CTL, 0x30, 0x20 },
	{ RTSX_5264_AUTOLOAD_CFG3, 0x10, 0x00 },
	{ RTSX_5264_FW_CTL, 0x20, 0x00 },
};

/* Signal driving strength for 3.3 V: clock, command and data pads. */
static int
rtsx_5264_fill_driving(struct rtsx_softc *sc)
{
	static const uint8_t drive[4] = { 0x88, 0x77, 0x99, 0x66 };
	uint8_t v = drive[sc->sc_drive_sel & 3];
	int error;

	error = rtsx_5264_write(sc, RTSX_SD30_CLK_DRIVE_SEL, 0xff, v);
	if (error == 0)
		error = rtsx_5264_write(sc, RTSX_SD30_CMD_DRIVE_SEL, 0xff, v);
	if (error == 0)
		error = rtsx_5264_write(sc, RTSX_SD30_DAT_DRIVE_SEL, 0xff, v);
	return error;
}

static int
rtsx_5264_signal_3v3(struct rtsx_softc *sc)
{
	static const struct rtsx_regval t[] = {
		{ RTSX_5264_CARD_PWR_CTL, 0x20, 0x20 },
		{ RTSX_5264_LDO_POW_CTL, 0xc0, 0xc0 },
		{ RTSX_5264_DV3318_CFG, 0x70, 0x70 },
		{ RTSX_SD_PAD_CTL, RTSX_SD_IO_USING_1V8, 0x00 },
	};
	int error;

	error = RTSX_5264_TABLE(sc, t);
	if (error == 0)
		error = rtsx_5264_fill_driving(sc);
	return error;
}

static int
rtsx_5264_fixup_rev_b(struct rtsx_softc *sc, int efuse_len)
{
	uint16_t phy;
	uint8_t val;
	size_t i;
	int error;

	sc->sc_cfg_write(sc, 0x718, 0x0007c000);
	error = rtsx_5264_write(sc, RTSX_5264_AUTOLOAD_CFG_BASE, 0xff, 0x88);
	if (error)
		return error;
	error = rtsx_read_phy(sc, RTSX_5264_PHY_REV0, &phy);
	if (error)
		return error;
	phy &= 0xfffd;

	if (efuse_len == 0) {
		error = rtsx_5264_write(sc, RTSX_5264_FW_CFG_INFO2,
		    0x0f, 0x0f);
		if (error)
			return error;
		for (i = 0; i < __arraycount(rtsx_5264_b_fuse_default); i++) {
			error = rtsx_5264_write(sc, 0xff14 + i, 0xff,
			    rtsx_5264_b_fuse_default[i]);
			if (error)
				return error;
		}
	}

	for (i = 0; i < __arraycount(rtsx_5264_b_fixed); i++) {
		val = rtsx_5264_b_fixed[i];
		if (i == 4)
			val = phy & 0xff;
		else if (i == 5)
			val = phy >> 8;
		error = rtsx_5264_write(sc, 0xff24 + i, 0xff, val);
		if (error)
			return error;
	}
	return 0;
}

/*
 * Read the board settings.  The firmware of the machine leaves them in the
 * PCI configuration space, or the chip carries them in efuse.
 */
static int
rtsx_5264_vendor_settings(struct rtsx_softc *sc, bool *reverse_cd,
    bool *reverse_wp)
{
	uint32_t lval1, lval2;
	uint8_t tmp, efuse_len, efuse_valid;
	int cfg1, cfg2, i, error;
	bool bypass;

	error = rtsx_5264_write(sc, RTSX_5264_PME_FORCE_CTL, 0x07, 0x07);
	if (error)
		return error;
	delay(1);
	error = rtsx_5264_write(sc, RTSX_5264_EFUSE_ADDR, 0x3f, 0x00);
	if (error == 0)
		error = rtsx_5264_write(sc, RTSX_5264_EFUSE_CTL, 0xc0, 0x80);
	if (error)
		return error;
	for (i = 0; i < 1024; i++) {
		error = rtsx_read(sc, RTSX_5264_EFUSE_CTL, &tmp);
		if (error)
			return error;
		if ((tmp & 0x80) == 0)
			break;
	}
	error = rtsx_read(sc, RTSX_5264_EFUSE_READ_DATA, &tmp);
	if (error)
		return error;
	efuse_len = (tmp & 0x70) >> 4;
	efuse_valid = (tmp & 0x0c) >> 2;

	lval2 = sc->sc_cfg_read(sc, RTSX_5264_SETTING_REG2);
	bypass = ((lval2 >> 16) & 0x03) == 3;

	error = rtsx_5264_write(sc, RTSX_5264_PME_FORCE_CTL, 0x04, 0x00);
	if (error)
		return error;

	if (sc->sc_ic_version == RTSX_5264_IC_VER_B) {
		error = rtsx_5264_fixup_rev_b(sc, efuse_len);
	} else {
		error = rtsx_5264_write(sc, RTSX_5264_AUTOLOAD_CFG_BASE,
		    0x80, 0x80);
	}
	if (error)
		return error;

	if (efuse_valid == 1)
		return 0;
	if (efuse_valid == 0 || bypass) {
		cfg1 = RTSX_5264_SETTING_REG1;
		cfg2 = RTSX_5264_SETTING_REG2;
	} else {
		cfg1 = RTSX_5264_SETTING_REG4;
		cfg2 = RTSX_5264_SETTING_REG5;
	}

	/* All ones: no access to the extended configuration space. */
	lval2 = sc->sc_cfg_read(sc, cfg2);
	if (lval2 == 0xffffffff || (lval2 & __BIT(16)) == 0)
		return 0;
	lval1 = sc->sc_cfg_read(sc, cfg1);

	*reverse_cd = (lval2 & __BIT(2)) != 0;
	*reverse_wp = (lval2 & __BIT(15)) != 0 &&
	    sc->sc_ic_version > RTSX_5264_IC_VER_B;
	sc->sc_drive_sel = (lval1 >> 16) & 0x03;

	if (cfg1 != RTSX_5264_SETTING_REG1)
		return 0;

	/* Keep a copy where a later attach finds it. */
	for (i = 0; i < 4; i++) {
		error = rtsx_5264_write(sc, 0xff0c + i, 0xff,
		    (lval1 >> (8 * i)) & 0xff);
		if (error)
			return error;
	}
	for (i = 0; i < 3; i++) {
		error = rtsx_5264_write(sc, 0xff10 + i, 0xff,
		    (lval2 >> (8 * i)) & 0xff);
		if (error)
			return error;
	}
	sc->sc_cfg_write(sc, RTSX_5264_SETTING_REG4, lval1);
	sc->sc_cfg_write(sc, RTSX_5264_SETTING_REG5, lval2 & 0x00ffffff);
	return 0;
}

/*
 * Bring the chip to the state in which a card can be powered.  Called on
 * attach, after card removal and on resume.
 */
int
rtsx_5264_init(struct rtsx_softc *sc)
{
	bool reverse_cd = false, reverse_wp = false;
	uint16_t phy;
	uint8_t reg;
	int error;

	error = rtsx_read(sc, RTSX_DUMMY_REG, &reg);
	if (error)
		return error;
	sc->sc_ic_version = reg & 0x0f;

	/* Ungate the MCU clock and power on the SSC clock. */
	error = rtsx_5264_write(sc, RTSX_5264_FW_CFG1, 0x02, 0x00);
	if (error == 0)
		error = rtsx_5264_write(sc, RTSX_5264_FPDCTL,
		    RTSX_SSC_POWER_DOWN, 0);
	if (error)
		return error;
	delay(200);

	error = RTSX_5264_TABLE(sc, rtsx_5264_aspm_off);
	if (error)
		return error;

	/* A board whose PHY needs a lower setting. */
	if (sc->sc_subsysid == 0x0ce11028) {
		error = rtsx_read_phy(sc, RTSX_5264_PHY_REV0, &phy);
		if (error)
			return error;
		if ((phy & 0xfe00) > 0x3800) {
			error = rtsx_write_phy(sc, RTSX_5264_PHY_REV0,
			    (phy & 0x01ff) | 0x3800);
			if (error)
				return error;
		}
	}
	if (sc->sc_ic_version == RTSX_5264_IC_VER_B) {
		error = rtsx_write_phy(sc, 0x00, 0x5b79);
		if (error)
			return error;
	}

	error = RTSX_5264_TABLE(sc, rtsx_5264_setup);
	if (error)
		return error;
	if (sc->sc_ic_version == RTSX_5264_IC_VER_A)
		error = rtsx_5264_write(sc, RTSX_SSC_CTL1, RTSX_RSTB, 0);
	else
		error = rtsx_5264_write(sc, RTSX_SSC_CTL2, 0xff, 0x03);
	if (error == 0)
		error = RTSX_5264_TABLE(sc, rtsx_5264_setup2);
	if (error == 0)
		error = RTSX_5264_TABLE(sc, rtsx_5264_ocp_limits);
	if (error == 0)
		error = rtsx_5264_write(sc, RTSX_5264_AUTOLOAD_CFG1,
		    0xf0, 0xf0);
	if (error == 0)
		error = rtsx_5264_write(sc, RTSX_5264_VREF, 0x10, 0x10);
	if (error == 0)
		error = RTSX_5264_TABLE(sc, rtsx_5264_oobs_poll);
	if (error == 0)
		error = rtsx_5264_vendor_settings(sc, &reverse_cd,
		    &reverse_wp);
	if (error == 0)
		error = RTSX_5264_TABLE(sc, rtsx_5264_finish);
	if (error == 0)
		error = rtsx_5264_fill_driving(sc);
	if (error)
		return error;

	/* Card detect and write protect switches may be inverted. */
	if (reverse_cd && sc->sc_ic_version <= RTSX_5264_IC_VER_B) {
		error = rtsx_5264_write(sc, RTSX_5264_PETXCFG, 0x30, 0x30);
	} else {
		error = rtsx_5264_write(sc, RTSX_5264_PETXCFG, 0x20,
		    reverse_cd ? 0x20 : 0);
		if (error == 0)
			error = rtsx_5264_write(sc, RTSX_5264_PETXCFG, 0x10,
			    reverse_wp ? 0x10 : 0);
	}
	if (error == 0)
		error = RTSX_5264_TABLE(sc, rtsx_5264_power_policy);
	if (error == 0)
		error = RTSX_5264_TABLE(sc, rtsx_5264_aspm_off);
	return error;
}

int
rtsx_5264_power_off(struct rtsx_softc *sc)
{
	static const struct rtsx_regval off[] = {
		{ RTSX_CARD_CLK_EN, RTSX_SD_CLK_EN, 0 },
		{ RTSX_CARD_OE, RTSX_SD_OUTPUT_EN, 0 },
		{ RTSX_DMACTL, RTSX_DMA_RST, RTSX_DMA_RST },
		{ RTSX_RBCTL, RTSX_RB_FLUSH, RTSX_RB_FLUSH },
	};
	static const struct rtsx_regval off2[] = {
		{ RTSX_5264_LDO_POW_CTL, 0x0f, 0x00 },
		{ RTSX_5264_CRC_DUMMY_0, 0x01, 0x00 },
	};
	static const struct rtsx_regval pull_off[] = {
		{ RTSX_CARD_PULL_CTL2, 0xff, 0x55 },
		{ RTSX_CARD_PULL_CTL3, 0xff, 0xd5 },
	};
	int error;

	error = RTSX_5264_TABLE(sc, off);
	if (error == 0)
		error = rtsx_5264_signal_3v3(sc);
	if (error == 0)
		error = RTSX_5264_TABLE(sc, off2);
	if (error == 0)
		error = RTSX_5264_TABLE(sc, rtsx_5264_ocp_off);
	if (error == 0)
		error = RTSX_5264_TABLE(sc, pull_off);
	return error;
}

/* Called with sc_host_mtx held; releases it while the supply settles. */
int
rtsx_5264_power_on(struct rtsx_softc *sc)
{
	static const struct rtsx_regval select[] = {
		{ RTSX_CARD_SELECT, 0x07, RTSX_SD_MOD_SEL },
		{ RTSX_CARD_SHARE_MODE, 0x0f, RTSX_CARD_SHARE_48_SD },
		{ RTSX_CARD_CLK_EN, RTSX_SD_CLK_EN, RTSX_SD_CLK_EN },
		{ RTSX_CARD_PULL_CTL2, 0xff, 0xaa },
		{ RTSX_CARD_PULL_CTL3, 0xff, 0xe9 },
	};
	static const struct rtsx_regval supply[] = {
		{ RTSX_5264_CRC_DUMMY_0, 0x01, 0x01 },
		{ RTSX_5264_LDO1_CFG1, 0x0e, 0x0e },		/* 3.3 V */
		{ RTSX_5264_LDO_POW_CTL, 0x01, 0x01 },
		{ RTSX_5264_LDO_POW_CTL, 0x08, 0x08 },
	};
	static const struct rtsx_regval bus[] = {
		{ RTSX_CARD_OE, RTSX_SD_OUTPUT_EN, RTSX_SD_OUTPUT_EN },
		{ RTSX_SD_CFG1, 0xff, RTSX_CLK_DIVIDE_128 },
		{ RTSX_SD_SAMPLE_POINT_CTL, 0xff, 0x00 },
		{ RTSX_SD_PUSH_POINT_CTL, 0xff, 0x00 },
		{ RTSX_CARD_STOP, RTSX_SD_STOP | RTSX_SD_CLR_ERR,
		    RTSX_SD_STOP | RTSX_SD_CLR_ERR },
		{ RTSX_5264_SD_CFG3, 0x10, 0x00 },
		{ RTSX_5264_SD_STOP_SDCLK_CFG, 0x07, 0x00 },
	};
	int error;

	error = RTSX_5264_TABLE(sc, select);
	if (error == 0)
		error = RTSX_5264_TABLE(sc, rtsx_5264_ocp_on);
	if (error == 0)
		error = RTSX_5264_TABLE(sc, supply);
	if (error)
		return error;

	sdmmc_pause(30000, &sc->sc_host_mtx);

	error = RTSX_5264_TABLE(sc, bus);
	if (error == 0)
		error = rtsx_5264_signal_3v3(sc);
	if (error == 0)
		error = rtsx_5264_write(sc, RTSX_SD_BUS_STAT,
		    RTSX_SD_CLK_TOGGLE_EN | RTSX_SD_CLK_FORCE_STOP,
		    RTSX_SD_CLK_TOGGLE_EN);
	if (error)
		return error;

	/* At least 74 clocks before the first command. */
	sdmmc_pause(20000, &sc->sc_host_mtx);

	return rtsx_5264_write(sc, RTSX_SD_BUS_STAT,
	    RTSX_SD_CLK_TOGGLE_EN, 0);
}

/*
 * Set the card clock, freq in kHz.  The first stage of card identification
 * runs the SSC at 30 MHz and divides it by 128.
 */
int
rtsx_5264_bus_clock(struct rtsx_softc *sc, int freq)
{
	const bool initial = freq <= 1000;
	uint8_t depth;
	int clk, div, mcu, n, error;

	if (initial)
		clk = 30;
	else
		clk = (freq / 1000) * 2;
	if (clk <= 4 || clk - 4 > 396)
		return EINVAL;

	mcu = MIN(125 / clk + 3, 15);
	n = clk - 4;
	for (div = RTSX_CLK_DIV_1; n < 76 && div < RTSX_CLK_DIV_8; div++)
		n = (n + 4) * 2 - 4;
	n = n / 2 - 1;

	/* Spread spectrum of 1 MHz, corrected for the dividers. */
	depth = 4;
	if (div == RTSX_CLK_DIV_2)
		depth -= 1;
	else if (div == RTSX_CLK_DIV_4)
		depth -= 2;
	else if (div == RTSX_CLK_DIV_8)
		depth -= 3;

	error = rtsx_5264_write(sc, RTSX_SD_CFG1, RTSX_CLK_DIVIDE_MASK,
	    initial ? RTSX_CLK_DIVIDE_128 : RTSX_CLK_DIVIDE_0);
	if (error)
		return error;

	/* Legacy timing: fixed CRC clock, sample on the rising edge. */
	const struct rtsx_regval timing[] = {
		{ RTSX_SD_CFG1, RTSX_SD_MODE_MASK, RTSX_SD20_MODE },
		{ RTSX_CLK_CTL, RTSX_CLK_LOW_FREQ, RTSX_CLK_LOW_FREQ },
		{ RTSX_CARD_CLK_SOURCE, 0xff, RTSX_CRC_FIX_CLK |
		    RTSX_SD30_VAR_CLK0 | RTSX_SAMPLE_VAR_CLK1 },
		{ RTSX_CLK_CTL, RTSX_CLK_LOW_FREQ, 0 },
		{ RTSX_SD_PUSH_POINT_CTL, 0xff, RTSX_SD20_TX_NEG_EDGE },
		{ RTSX_SD_SAMPLE_POINT_CTL, RTSX_SD20_RX_SEL_MASK,
		    RTSX_SD20_RX_POS_EDGE },
		/* Change the SSC clock. */
		{ RTSX_CLK_CTL, RTSX_CLK_LOW_FREQ, RTSX_CLK_LOW_FREQ },
		{ RTSX_CLK_DIV, 0xff, (div << 4) | mcu },
		{ RTSX_SSC_CTL1, RTSX_RSTB, 0 },
		{ RTSX_SSC_CTL2, RTSX_SSC_DEPTH_MASK, depth },
		{ RTSX_SSC_DIV_N_0, 0xff, n },
	};
	error = RTSX_5264_TABLE(sc, timing);
	if (error)
		return error;

	if (sc->sc_ic_version == RTSX_5264_IC_VER_A) {
		error = rtsx_5264_write(sc, RTSX_SSC_CTL1, RTSX_RSTB, 0);
		if (error == 0)
			error = rtsx_5264_write(sc,
			    RTSX_5264_CARD_CLK_SRC2, 0x20, 0);
	} else {
		error = rtsx_5264_write(sc, RTSX_SSC_CTL1, RTSX_RSTB,
		    RTSX_RSTB);
		if (error == 0)
			error = rtsx_5264_write(sc,
			    RTSX_5264_SYS_DUMMY_1, 0x04, 0);
	}
	if (error)
		return error;
	delay(130);

	return rtsx_5264_write(sc, RTSX_CLK_CTL, RTSX_CLK_LOW_FREQ, 0);
}

/*
 * The chip reported over-current or over-voltage.  Cut the card supply
 * and stop the detectors, so the fault does not interrupt again.  The
 * next card power-on arms them again.
 */
void
rtsx_5264_ocp(struct rtsx_softc *sc)
{

	(void)RTSX_5264_TABLE(sc, rtsx_5264_ocp_clear);
	delay(1000);
	(void)RTSX_5264_TABLE(sc, rtsx_5264_ocp_release);
	(void)RTSX_5264_TABLE(sc, rtsx_5264_ocp_off);
	(void)rtsx_5264_write(sc, RTSX_5264_LDO_POW_CTL, 0x0f, 0x00);
	(void)rtsx_5264_write(sc, RTSX_CARD_OE, RTSX_SD_OUTPUT_EN, 0);
}

void
rtsx_5264_led(struct rtsx_softc *sc, bool on)
{

	(void)rtsx_5264_write(sc, RTSX_GPIO_CTL, RTSX_GPIO_LED_ON,
	    on ? RTSX_GPIO_LED_ON : 0);
	(void)rtsx_5264_write(sc, RTSX_OLT_LED_CTL, RTSX_OLT_LED_AUTOBLINK,
	    on ? RTSX_OLT_LED_AUTOBLINK : 0);
}
