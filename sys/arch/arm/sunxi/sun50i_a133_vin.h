/*-
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The EmberBSD Project
 *
 * Registers of the Allwinner A133 video input: one MIPI CSI-2 receiver, its
 * parser and one memory writer.  The image processor is not programmed, the
 * data passes through it.
 */

#ifndef _ARM_SUNXI_SUN50I_A133_VIN_H_
#define _ARM_SUNXI_SUN50I_A133_VIN_H_

#include <sys/bus.h>

#include <dev/i2c/gcmipi.h>

enum a133_vin_region {
	A133_VIN_CCU,		/* clock gates inside the video input */
	A133_VIN_TOP,		/* input selectors */
	A133_VIN_PARSER,
	A133_VIN_MIPI,		/* PHY and port common part */
	A133_VIN_DPHY,
	A133_VIN_PORT,
	A133_VIN_DMA,
	A133_VIN_IOMMU,
	A133_VIN_NREGION
};

struct a133_vin {
	bus_space_tag_t		bst;
	bus_space_handle_t	bsh[A133_VIN_NREGION];
};

/* One captured frame in memory. */
struct a133_vin_mode {
	uint32_t		width;
	uint32_t		height;
	uint32_t		stride;		/* bytes of a luma line */
	uint32_t		size;		/* bytes of a frame */
	enum gcmipi_output	input;
};

/* Events of the memory writer. */
#define A133_VIN_OVERFLOW	(__BITS(4, 2) | __BIT(6))
#define A133_VIN_VSYNC		__BIT(7)
#define A133_VIN_LOST		__BIT(15)

/* The writer gives NV12 for a YUV sensor and 8-bit Bayer for a raw one. */
void	a133_vin_mode_layout(struct a133_vin_mode *);
void	a133_vin_enable(struct a133_vin *);
void	a133_vin_disable(struct a133_vin *);
void	a133_vin_start(struct a133_vin *, const struct a133_vin_mode *,
	    bus_addr_t);
void	a133_vin_quiet(struct a133_vin *);
void	a133_vin_stop(struct a133_vin *);
void	a133_vin_set_buffer(struct a133_vin *, const struct a133_vin_mode *,
	    bus_addr_t);
uint32_t a133_vin_events(struct a133_vin *);
void	a133_vin_report(struct a133_vin *, device_t);

#endif /* !_ARM_SUNXI_SUN50I_A133_VIN_H_ */
