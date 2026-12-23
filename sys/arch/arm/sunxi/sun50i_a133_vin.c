/*-
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The EmberBSD Project
 *
 * Origin: EmberBSD (AI-assisted).  The register layout and the order of the
 * steps describe the hardware as the vendor kernel of the A133 drives it
 * (sunxi-vin, sun50iw10).  No code was copied.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/device.h>
#include <sys/systm.h>

#include <arm/sunxi/sun50i_a133_vin.h>

/* Clock gates inside the video input. */
#define CCU_MODE		0x000
#define  CCU_MODE_MCSI		__BIT(0)
#define  CCU_MODE_POST		__BIT(1)
#define  CCU_MODE_GATE_OFF	__BIT(31)
#define CCU_CSI_CLK		0x004
#define  CCU_CSI_PARSER0	__BIT(0)
#define  CCU_CSI_COMBO0		__BIT(8)
#define CCU_ISP_CLK		0x008
#define  CCU_ISP0		__BIT(0)
#define  CCU_ISP0_BRIDGE	__BIT(4)
#define CCU_POST0_CLK		0x00c
#define  CCU_POST_DMA0		__BIT(0)
#define  CCU_POST_VIPP0		__BIT(8)
#define  CCU_POST_TOP		__BIT(16)
#define CCU_POST1_CLK		0x010

/* Input selectors. */
#define TOP_CTRL		0x000
#define  TOP_ENABLE		__BIT(0)
#define  TOP_ISP_BRIDGE		__BIT(3)
#define TOP_ISP0_INPUT0		0x030	/* parser * 4 + parser channel */
#define TOP_VIPP0_INPUT		0x0a0	/* image processor * 4 + channel */

/* CSI parser. */
#define PRS_EN			0x000
#define  PRS_EN_PARSER		__BIT(0)
#define  PRS_EN_MIPI		__BIT(1)
#define  PRS_EN_PCLK		__BIT(15)
#define  PRS_EN_MCSI		__BIT(31)
#define PRS_MIPI_IF		0x008
#define  PRS_MIPI_YUV_SEQ	__BITS(7, 6)
#define PRS_CAP			0x00c
#define  PRS_CAP_CH0_VIDEO	__BIT(1)
#define PRS_CH0_FMT		0x024
#define  PRS_FMT_RAW		0
#define  PRS_FMT_YUV422		3
#define PRS_CH0_HSIZE		0x028
#define PRS_CH0_VSIZE		0x02c
#define  PRS_SIZE_LENGTH	__BITS(28, 16)
#define PRS_CH0_INPUT_SIZE	0x034
#define PRS_CH0_INT_STA		0x044

/* MIPI common part. */
#define MIPI_TOP		0x000
#define  MIPI_TOP_PWDNZ		__BIT(0)
#define  MIPI_TOP_RSTN		__BIT(1)
#define  MIPI_TOP_VREF		__BIT(2)
#define  MIPI_TOP_LVLDO		__BIT(3)
#define  MIPI_TOP_TRIM02	__BITS(9, 8)
#define  MIPI_TOP_TRIM09	__BITS(11, 10)
#define MIPI_RESCAL		0x004
#define  MIPI_RESCAL_AUTO	__BIT(0)
#define  MIPI_RESCAL_SOFT	__BIT(1)
#define  MIPI_RESCAL_RESETN	__BIT(2)
#define  MIPI_RESCAL_VALUE	__BITS(8, 4)

/* D-PHY. */
#define DPHY_CTL		0x000
#define  DPHY_CTL_PHY0		__BIT(0)
#define  DPHY_CTL_DATA_LANES	__BITS(7, 4)
#define  DPHY_CTL_CLOCK_LANES	__BITS(9, 8)
#define  DPHY_CTL_LP_PEFI	__BIT(12)
#define  DPHY_CTL_HS_PEFI	__BITS(18, 16)
#define  DPHY_CTL_IBIAS		__BIT(26)
#define DPHY_OFSCAL0		0x008
#define  DPHY_OFSCAL_AUTO	__BIT(4)
#define  DPHY_OFSCAL_SOFT	__BIT(12)
#define DPHY_OFSCAL1		0x00c
#define  DPHY_OFSCAL_VALUE	__BITS(24, 20)
#define DPHY_DESKEW0		0x014
#define DPHY_DESKEW1		0x018
#define  DPHY_DESKEW_ENABLE	__BITS(3, 0)
#define DPHY_TERM		0x020
#define DPHY_HS			0x024
/* Enables of the lanes and the delay, in TERM and HS. */
#define  DPHY_LANE_TIMING	(__BITS(5, 0) | __BITS(23, 16))
#define DPHY_S2P		0x028
#define  DPHY_S2P_ENABLE	__BITS(3, 0)
#define  DPHY_S2P_WIDTH		__BITS(9, 8)
#define  DPHY_S2P_DELAY		__BITS(23, 16)
#define DPHY_RX			0x02c
#define  DPHY_RX_SYNC_MODE	__BIT(2)
#define  DPHY_RX_LPDT		__BITS(11, 8)
#define  DPHY_RX_LPCK		__BITS(13, 12)
#define  DPHY_RX_DEBOUNCE	__BIT(16)

/* CSI-2 port. */
#define PORT_CTL		0x000
#define  PORT_CTL_ENABLE	__BIT(0)
#define  PORT_CTL_LANES		__BITS(11, 8)
#define  PORT_CTL_TWO_DATA	__BIT(31)
#define PORT_LANE_MAP0		0x004
#define PORT_LANE_MAP1		0x008
#define PORT_WDR		0x00c
#define PORT_FID		0x010
#define PORT_CFG		0x100
#define  PORT_CFG_UNPACK	__BIT(0)
#define PORT_DI			0x108
#define  PORT_DI_YUV422		0x1e
#define  PORT_DI_RAW10		0x2b
#define PORT_TRIGGER		0x110
/* Frame and line start and end, YUV, RGB and raw pixels. */
#define  PORT_TRIGGER_ALL	0x000e000f

/* Memory writer. */
#define DMA_EN			0x000
#define  DMA_EN_TOP		__BIT(0)
#define  DMA_EN_DMA		__BIT(4)
#define  DMA_EN_FRAME_COUNT	__BIT(5)
#define DMA_CFG			0x004
#define  DMA_CFG_FIELD		__BITS(11, 10)
#define  DMA_CFG_FIELD_ANY	2
#define  DMA_CFG_FORMAT		__BITS(19, 16)
#define  DMA_FORMAT_RAW8	0
#define  DMA_FORMAT_NV12	5
#define  DMA_CFG_CUT_TO_8	__BIT(21)
#define DMA_HSIZE		0x010
#define DMA_VSIZE		0x014
#define  DMA_SIZE_LENGTH	__BITS(29, 16)
#define DMA_ADDR_Y		0x020	/* address >> 2 */
#define DMA_ADDR_C		0x028
#define DMA_BUF_LEN		0x038
#define  DMA_BUF_LEN_Y		__BITS(13, 0)
#define  DMA_BUF_LEN_C		__BITS(29, 16)
#define DMA_FLIP_SIZE		0x03c
#define  DMA_FLIP_WIDTH		__BITS(13, 0)
#define  DMA_FLIP_LINES		__BITS(29, 16)
#define DMA_INT_EN		0x050
#define DMA_INT_STA		0x054
#define  DMA_INT_ALL		0xe3ff
#define DMA_LINE_COUNT		0x058
#define DMA_FRAME_COUNT		0x05c

/* IOMMU: a set bypass bit keeps the master on physical addresses. */
#define IOMMU_ENABLE		0x020
#define IOMMU_BYPASS		0x030
#define  IOMMU_BYPASS_CSI	__BIT(3)

#define RD(vin, r, off) \
	bus_space_read_4((vin)->bst, (vin)->bsh[r], (off))
#define WR(vin, r, off, val) \
	bus_space_write_4((vin)->bst, (vin)->bsh[r], (off), (val))

static void
a133_vin_update(struct a133_vin *vin, enum a133_vin_region r, bus_size_t off,
    uint32_t clear, uint32_t set)
{

	WR(vin, r, off, (RD(vin, r, off) & ~clear) | set);
}

#define VIN_SET(vin, r, off, bits)	a133_vin_update(vin, r, off, 0, (bits))
#define VIN_CLR(vin, r, off, bits)	a133_vin_update(vin, r, off, (bits), 0)

void
a133_vin_mode_layout(struct a133_vin_mode *mode)
{

	mode->stride = mode->width;
	mode->size = mode->stride * mode->height;
	if (mode->input == GCMIPI_YUYV)
		mode->size += mode->size / 2;
}

void
a133_vin_enable(struct a133_vin *vin)
{
	uint32_t bypass;

	/* Our buffers have physical addresses. */
	bypass = RD(vin, A133_VIN_IOMMU, IOMMU_BYPASS);
	if (RD(vin, A133_VIN_IOMMU, IOMMU_ENABLE) != 0 &&
	    (bypass & IOMMU_BYPASS_CSI) == 0)
		WR(vin, A133_VIN_IOMMU, IOMMU_BYPASS,
		    bypass | IOMMU_BYPASS_CSI);

	a133_vin_update(vin, A133_VIN_CCU, CCU_MODE, CCU_MODE_GATE_OFF,
	    CCU_MODE_MCSI | CCU_MODE_POST);
	VIN_SET(vin, A133_VIN_CCU, CCU_POST0_CLK, CCU_POST_TOP);
	VIN_SET(vin, A133_VIN_CCU, CCU_POST1_CLK, CCU_POST_TOP);
	VIN_SET(vin, A133_VIN_TOP, TOP_CTRL, TOP_ISP_BRIDGE);
	VIN_SET(vin, A133_VIN_CCU, CCU_CSI_CLK, CCU_CSI_COMBO0);
	VIN_SET(vin, A133_VIN_TOP, TOP_CTRL, TOP_ENABLE);

	/* Common part of the MIPI receivers. */
	a133_vin_update(vin, A133_VIN_MIPI, MIPI_TOP,
	    MIPI_TOP_TRIM09 | MIPI_TOP_TRIM02,
	    __SHIFTIN(1, MIPI_TOP_TRIM09) | __SHIFTIN(2, MIPI_TOP_TRIM02));
	a133_vin_update(vin, A133_VIN_MIPI, MIPI_RESCAL,
	    MIPI_RESCAL_SOFT | MIPI_RESCAL_VALUE,
	    MIPI_RESCAL_AUTO | __SHIFTIN(0x0e, MIPI_RESCAL_VALUE));
	VIN_SET(vin, A133_VIN_MIPI, MIPI_TOP, MIPI_TOP_PWDNZ | MIPI_TOP_RSTN);
	VIN_SET(vin, A133_VIN_MIPI, MIPI_TOP, MIPI_TOP_VREF | MIPI_TOP_LVLDO);
	VIN_CLR(vin, A133_VIN_MIPI, MIPI_RESCAL, MIPI_RESCAL_RESETN);
	delay(10);
	VIN_SET(vin, A133_VIN_MIPI, MIPI_RESCAL, MIPI_RESCAL_RESETN);

	/* Parser 0, image processor 0, scaler 0 and writer 0. */
	VIN_SET(vin, A133_VIN_CCU, CCU_CSI_CLK, CCU_CSI_PARSER0);
	VIN_SET(vin, A133_VIN_CCU, CCU_ISP_CLK, CCU_ISP0 | CCU_ISP0_BRIDGE);
	VIN_SET(vin, A133_VIN_CCU, CCU_POST0_CLK, CCU_POST_DMA0 | CCU_POST_VIPP0);
	WR(vin, A133_VIN_TOP, TOP_ISP0_INPUT0, 0);
	WR(vin, A133_VIN_TOP, TOP_VIPP0_INPUT, 0);
}

void
a133_vin_disable(struct a133_vin *vin)
{

	VIN_CLR(vin, A133_VIN_CCU, CCU_POST0_CLK, CCU_POST_DMA0 | CCU_POST_VIPP0);
	VIN_CLR(vin, A133_VIN_CCU, CCU_ISP_CLK, CCU_ISP0 | CCU_ISP0_BRIDGE);
	VIN_CLR(vin, A133_VIN_CCU, CCU_CSI_CLK, CCU_CSI_PARSER0);
	VIN_CLR(vin, A133_VIN_MIPI, MIPI_TOP, MIPI_TOP_RSTN | MIPI_TOP_PWDNZ |
	    MIPI_TOP_VREF | MIPI_TOP_LVLDO);
	VIN_CLR(vin, A133_VIN_TOP, TOP_CTRL, TOP_ENABLE | TOP_ISP_BRIDGE);
	VIN_CLR(vin, A133_VIN_CCU, CCU_CSI_CLK, CCU_CSI_COMBO0);
	VIN_CLR(vin, A133_VIN_CCU, CCU_POST0_CLK, CCU_POST_TOP);
	VIN_CLR(vin, A133_VIN_CCU, CCU_POST1_CLK, CCU_POST_TOP);
}

void
a133_vin_set_buffer(struct a133_vin *vin, const struct a133_vin_mode *mode,
    bus_addr_t addr)
{

	WR(vin, A133_VIN_DMA, DMA_ADDR_Y, (uint32_t)(addr >> 2));
	if (mode->input == GCMIPI_YUYV)
		WR(vin, A133_VIN_DMA, DMA_ADDR_C, (uint32_t)
		    ((addr + (bus_addr_t)mode->stride * mode->height) >> 2));
}

static void
a133_vin_dma_start(struct a133_vin *vin, const struct a133_vin_mode *mode,
    bus_addr_t addr)
{
	const bool yuv = mode->input == GCMIPI_YUYV;

	WR(vin, A133_VIN_DMA, DMA_EN, 0);
	WR(vin, A133_VIN_DMA, DMA_CFG,
	    __SHIFTIN(DMA_CFG_FIELD_ANY, DMA_CFG_FIELD) |
	    (yuv ? __SHIFTIN(DMA_FORMAT_NV12, DMA_CFG_FORMAT) :
	    __SHIFTIN(DMA_FORMAT_RAW8, DMA_CFG_FORMAT) | DMA_CFG_CUT_TO_8));
	WR(vin, A133_VIN_DMA, DMA_HSIZE,
	    __SHIFTIN(mode->width, DMA_SIZE_LENGTH));
	WR(vin, A133_VIN_DMA, DMA_VSIZE,
	    __SHIFTIN(mode->height, DMA_SIZE_LENGTH));
	WR(vin, A133_VIN_DMA, DMA_EN, DMA_EN_DMA);
	WR(vin, A133_VIN_DMA, DMA_BUF_LEN,
	    __SHIFTIN(mode->stride, DMA_BUF_LEN_Y) |
	    (yuv ? __SHIFTIN(mode->stride, DMA_BUF_LEN_C) : 0));
	WR(vin, A133_VIN_DMA, DMA_FLIP_SIZE,
	    __SHIFTIN(mode->width * (yuv ? 2 : 1), DMA_FLIP_WIDTH) |
	    __SHIFTIN(mode->height, DMA_FLIP_LINES));
	VIN_SET(vin, A133_VIN_DMA, DMA_EN, DMA_EN_FRAME_COUNT);
	a133_vin_set_buffer(vin, mode, addr);
	VIN_SET(vin, A133_VIN_DMA, DMA_EN, DMA_EN_TOP);
	WR(vin, A133_VIN_DMA, DMA_INT_STA, DMA_INT_ALL);
	WR(vin, A133_VIN_DMA, DMA_INT_EN,
	    A133_VIN_OVERFLOW | A133_VIN_VSYNC | A133_VIN_LOST);
}

static void
a133_vin_mipi_start(struct a133_vin *vin, const struct a133_vin_mode *mode)
{

	/* One data lane and the clock lane. */
	a133_vin_update(vin, A133_VIN_DPHY, DPHY_CTL,
	    DPHY_CTL_DATA_LANES | DPHY_CTL_CLOCK_LANES,
	    __SHIFTIN(1, DPHY_CTL_DATA_LANES) |
	    __SHIFTIN(1, DPHY_CTL_CLOCK_LANES));
	a133_vin_update(vin, A133_VIN_DPHY, DPHY_CTL, DPHY_CTL_HS_PEFI,
	    DPHY_CTL_IBIAS | DPHY_CTL_LP_PEFI |
	    __SHIFTIN(4, DPHY_CTL_HS_PEFI));
	/* Fixed offset calibration with the value of the vendor kernel. */
	a133_vin_update(vin, A133_VIN_DPHY, DPHY_OFSCAL0, DPHY_OFSCAL_AUTO,
	    DPHY_OFSCAL_SOFT);
	a133_vin_update(vin, A133_VIN_DPHY, DPHY_OFSCAL1, DPHY_OFSCAL_VALUE,
	    __SHIFTIN(0x13, DPHY_OFSCAL_VALUE));
	VIN_CLR(vin, A133_VIN_DPHY, DPHY_DESKEW0, DPHY_DESKEW_ENABLE);
	VIN_CLR(vin, A133_VIN_DPHY, DPHY_DESKEW1, DPHY_DESKEW_ENABLE);
	VIN_CLR(vin, A133_VIN_DPHY, DPHY_TERM, DPHY_LANE_TIMING);
	VIN_CLR(vin, A133_VIN_DPHY, DPHY_HS, DPHY_LANE_TIMING);
	a133_vin_update(vin, A133_VIN_DPHY, DPHY_S2P,
	    DPHY_S2P_ENABLE | DPHY_S2P_WIDTH | DPHY_S2P_DELAY,
	    __SHIFTIN(3, DPHY_S2P_WIDTH) | __SHIFTIN(0x28, DPHY_S2P_DELAY));
	a133_vin_update(vin, A133_VIN_DPHY, DPHY_RX,
	    DPHY_RX_LPDT | DPHY_RX_LPCK | DPHY_RX_SYNC_MODE,
	    __SHIFTIN(1, DPHY_RX_LPDT) | __SHIFTIN(1, DPHY_RX_LPCK) |
	    DPHY_RX_DEBOUNCE);
	VIN_SET(vin, A133_VIN_DPHY, DPHY_CTL, DPHY_CTL_PHY0);

	WR(vin, A133_VIN_PORT, PORT_CTL,
	    PORT_CTL_TWO_DATA | __SHIFTIN(1, PORT_CTL_LANES));
	WR(vin, A133_VIN_PORT, PORT_LANE_MAP0, 0);
	WR(vin, A133_VIN_PORT, PORT_LANE_MAP1, 0);
	WR(vin, A133_VIN_PORT, PORT_WDR, 0);
	WR(vin, A133_VIN_PORT, PORT_FID, 0);
	WR(vin, A133_VIN_PORT, PORT_CFG, PORT_CFG_UNPACK);
	WR(vin, A133_VIN_PORT, PORT_DI, mode->input == GCMIPI_YUYV ?
	    PORT_DI_YUV422 : PORT_DI_RAW10);
	WR(vin, A133_VIN_PORT, PORT_TRIGGER, PORT_TRIGGER_ALL);
	VIN_SET(vin, A133_VIN_PORT, PORT_CTL, PORT_CTL_ENABLE);
}

static void
a133_vin_parser_start(struct a133_vin *vin, const struct a133_vin_mode *mode)
{

	WR(vin, A133_VIN_PARSER, PRS_EN, PRS_EN_PCLK);
	VIN_SET(vin, A133_VIN_PARSER, PRS_EN, PRS_EN_PARSER);
	VIN_CLR(vin, A133_VIN_PARSER, PRS_EN, PRS_EN_PARSER);
	VIN_SET(vin, A133_VIN_PARSER, PRS_EN, PRS_EN_PARSER);
	VIN_SET(vin, A133_VIN_PARSER, PRS_EN, PRS_EN_MIPI);
	/* Frame output; Y comes first in a YUV stream. */
	WR(vin, A133_VIN_PARSER, PRS_MIPI_IF,
	    __SHIFTIN(0, PRS_MIPI_YUV_SEQ));
	VIN_SET(vin, A133_VIN_PARSER, PRS_EN, PRS_EN_MCSI);
	WR(vin, A133_VIN_PARSER, PRS_CH0_FMT, mode->input == GCMIPI_YUYV ?
	    PRS_FMT_YUV422 : PRS_FMT_RAW);
	WR(vin, A133_VIN_PARSER, PRS_CH0_HSIZE,
	    __SHIFTIN(mode->width, PRS_SIZE_LENGTH));
	WR(vin, A133_VIN_PARSER, PRS_CH0_VSIZE,
	    __SHIFTIN(mode->height, PRS_SIZE_LENGTH));
	WR(vin, A133_VIN_PARSER, PRS_CAP, PRS_CAP_CH0_VIDEO);
}

/* Call before the sensor starts to stream. */
void
a133_vin_start(struct a133_vin *vin, const struct a133_vin_mode *mode,
    bus_addr_t addr)
{

	a133_vin_dma_start(vin, mode, addr);
	a133_vin_mipi_start(vin, mode);
	a133_vin_parser_start(vin, mode);
}

/* Mask and acknowledge the writer.  Only registers: safe with a spin lock. */
void
a133_vin_quiet(struct a133_vin *vin)
{

	WR(vin, A133_VIN_DMA, DMA_INT_EN, 0);
	WR(vin, A133_VIN_DMA, DMA_INT_STA, DMA_INT_ALL);
}

/* Call after the sensor stopped.  No write to memory follows. */
void
a133_vin_stop(struct a133_vin *vin)
{

	VIN_CLR(vin, A133_VIN_PARSER, PRS_EN, PRS_EN_MCSI);
	WR(vin, A133_VIN_PARSER, PRS_CAP, 0);
	VIN_CLR(vin, A133_VIN_PARSER, PRS_EN, PRS_EN_PARSER);
	VIN_CLR(vin, A133_VIN_PORT, PORT_CTL, PORT_CTL_ENABLE);
	VIN_CLR(vin, A133_VIN_DPHY, DPHY_CTL, DPHY_CTL_PHY0);
	VIN_CLR(vin, A133_VIN_DMA, DMA_EN, DMA_EN_TOP);
	a133_vin_quiet(vin);
	VIN_CLR(vin, A133_VIN_DMA, DMA_EN, DMA_EN_DMA | DMA_EN_FRAME_COUNT);
}

/* Read and acknowledge the events. */
uint32_t
a133_vin_events(struct a133_vin *vin)
{
	uint32_t status;

	status = RD(vin, A133_VIN_DMA, DMA_INT_STA) & DMA_INT_ALL;
	if (status != 0)
		WR(vin, A133_VIN_DMA, DMA_INT_STA, status);
	return status;
}

/* What the receiver, the parser and the writer saw: for a silent capture. */
void
a133_vin_report(struct a133_vin *vin, device_t dev)
{

	aprint_normal_dev(dev, "parser input size %#x status %#x, "
	    "writer status %#x lines %u frames %u, IOMMU %#x/%#x\n",
	    RD(vin, A133_VIN_PARSER, PRS_CH0_INPUT_SIZE),
	    RD(vin, A133_VIN_PARSER, PRS_CH0_INT_STA),
	    RD(vin, A133_VIN_DMA, DMA_INT_STA),
	    RD(vin, A133_VIN_DMA, DMA_LINE_COUNT) & 0xffff,
	    RD(vin, A133_VIN_DMA, DMA_FRAME_COUNT) & 0xffff,
	    RD(vin, A133_VIN_IOMMU, IOMMU_ENABLE),
	    RD(vin, A133_VIN_IOMMU, IOMMU_BYPASS));
}
