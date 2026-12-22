/* Origin: EmberBSD - retain YS-M33 Goodix reset integration. */
/* SPDX-License-Identifier: BSD-2-Clause */
#include <sys/param.h>
#include <sys/device.h>
#include <sys/bus.h>
#include <sys/kmem.h>
#include <dev/i2c/i2cvar.h>
#include <sys/intr.h>
#include <dev/fdt/fdtvar.h>
#include "gt9xx_fdt.h"
#include "gt9xx_frame.h"
int gt9xx_ys_m33_reset(bus_space_tag_t);
static const struct device_compatible_entry gt9xx_compat[] = {
	{ .compat = "goodix,gt9xx" },
	{ .compat = "goodix,gt9271" },
	DEVICE_COMPAT_EOL
};
static const struct device_compatible_entry a133_compat[] = {
	{ .compat = "allwinner,a133" },
	DEVICE_COMPAT_EOL
};
static bool
gt9xx_ys_m33_wiring(int phandle)
{
	return of_hasprop(phandle, "ember,ys-m33-reset") &&
	    of_compatible_match(OF_finddevice("/"), a133_compat) != 0;
}

int
gt9xx_fdt_match(struct i2c_attach_args *ia, cfdata_t cf)
{
	int result;

	if (devhandle_type(ia->ia_devhandle) == DEVHANDLE_TYPE_OF &&
	    ia->ia_addr == 0x5d &&
	    iic_use_direct_match(ia, cf, gt9xx_compat, &result) &&
	    result != 0 &&
	    gt9xx_ys_m33_wiring(devhandle_to_of(ia->ia_devhandle)))
		return (result);
	return (0);
}
int
gt9xx_fdt_prepare(struct i2c_attach_args *ia)
{
	int phandle = devhandle_to_of(ia->ia_devhandle), error;
	bus_space_tag_t bst;

	if (!gt9xx_ys_m33_wiring(phandle))
		return (EINVAL);
	bst = fdtbus_bus_tag_create(phandle, 0);
	error = gt9xx_ys_m33_reset(bst);
	kmem_free(bst, sizeof(*bst));
	return (error);
}

/* interrupts-extended: controller, port, pin, type */
#define GT9XX_INTR_CELLS	4

bool
gt9xx_fdt_has_intr(int phandle)
{

	return OF_getproplen(phandle, "interrupts-extended") ==
	    GT9XX_INTR_CELLS * sizeof(u_int);
}

/*
 * The line comes from the device tree.  Its polarity comes from the chip
 * configuration, so the trigger cell of the tree is replaced.
 */
void *
gt9xx_fdt_intr_establish(int phandle, unsigned int mode,
    int (*func)(void *), void *arg, const char *xname)
{
	const u_int *prop;
	u_int specifier[GT9XX_INTR_CELLS - 1];
	int len;

	prop = fdtbus_get_prop(phandle, "interrupts-extended", &len);
	if (prop == NULL || len != GT9XX_INTR_CELLS * sizeof(u_int))
		return NULL;
	memcpy(specifier, prop + 1, sizeof(specifier));
	specifier[2] = htobe32(gt9xx_trigger_rising(mode) ?
	    FDT_INTR_TYPE_POS_EDGE : FDT_INTR_TYPE_NEG_EDGE);
	return fdtbus_intr_establish_raw(
	    fdtbus_get_phandle_from_native(be32toh(prop[0])), specifier,
	    IPL_VM, FDT_INTR_MPSAFE, func, arg, xname);
}
