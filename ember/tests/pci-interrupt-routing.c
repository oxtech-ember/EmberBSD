/* SPDX-License-Identifier: BSD-2-Clause */
/* Exercise the ARM MSI and FDT INTx code with synthetic PCI data. */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(test) do { if (!(test)) { \
	fprintf(stderr, "PCI routing failed at line %d\n", __LINE__); \
	exit(EXIT_FAILURE); \
} } while (0)
typedef unsigned int u_int, pcireg_t, pcitag_t;
typedef uint64_t pci_intr_handle_t;
struct acpi_pci_prt {
	u_int prt_bridge_dev;
	struct acpi_pci_prt *prt_parent;
};
#define KASSERT(expr) CHECK(expr)
struct pcihost_softc { int sc_phandle; };
typedef struct chipset { struct pcihost_softc *pc_intr_v; } *pci_chipset_tag_t;
struct pci_attach_args {
	pci_chipset_tag_t pa_pc;
	pcitag_t pa_tag, pa_intrtag;
	int pa_intrpin;
};
struct pci_softc {
	pci_chipset_tag_t sc_pc;
	int sc_bus;
	pcitag_t *sc_bridgetag;
};
typedef struct pci_softc *device_t;
typedef unsigned deviter_t;
static struct pci_softc buses[3];
#define deviter_first(i, flags) (*(i) = 0, &buses[0])
#define deviter_next(i) (++*(i) < 3 ? &buses[*(i)] : NULL)
#define deviter_release(i) ((void)(i))
#define device_private(dv) (dv)
#define device_is_a(dv, name) true
#define TAG(b, d, f) (((b) << 8) | ((d) << 3) | (f))
#define PCIE_XCAP_TYPE_PCIE2PCI 7
#define PCIE_XCAP_TYPE_PCI2PCIE 8
#define PCIE_XCAP_TYPE(x) (x)
static int bridge[256];
#define pci_get_capability(pc, tag, cap, off, val) \
	(*(off) = 0, bridge[(tag) >> 8] >= 0)
#define pci_conf_read(pc, tag, reg) bridge[(tag) >> 8]

static void
pci_decompose_tag(pci_chipset_tag_t pc, pcitag_t tag, int *b, int *d, int *f)
{
	(void)pc;
	*b = tag >> 8;
	*d = (tag >> 3) & 31;
	*f = tag & 7;
}

/* This fixture stores all cells in host order. */
#undef htobe32
#undef be32toh
#undef __SHIFTIN
#define htobe32(x) (x)
#define be32toh(x) (x)
#define PHYS_HI_BUS 16
#define PHYS_HI_DEVICE 11
#define PHYS_HI_FUNCTION 8
#define __SHIFTIN(v, shift) ((v) << (shift))
static u_int map[] = {
	TAG(4, 1, 0) << 8, 0, 0, 1, 1, 5,
	TAG(4, 7, 1) << 8, 0, 0, 3, 1, 9
};
static u_int ncells = 1;
static const u_int mask[] = { 0xffffff00, 0, 0, 7 };

static const u_int *
fdtbus_get_prop(int node, const char *name, int *len)
{
	(void)node;
	if (strcmp(name, "interrupt-map") == 0) {
		*len = sizeof(map);
		return map;
	}
	*len = sizeof(mask);
	return mask;
}

#define fdtbus_get_phandle_from_native(v) (v)
static int
of_getprop_uint32(int id, const char *prop, u_int *value)
{
	CHECK(id == 1);
	*value = strcmp(prop, "#interrupt-cells") == 0 ? ncells : 0;
	return 0;
}
#include "routes.h"

int
main(void)
{
	struct pcihost_softc host = { 1 };
	struct chipset pc = { &host }, foreign = { NULL };
	pcitag_t root = TAG(4, 7, 1), lower = TAG(5, 2, 0);
	struct pci_attach_args pa = { &pc, TAG(6, 3, 2), root, 3 };
	pci_intr_handle_t ih;
	int phandle;
	struct acpi_pci_prt top = { 0, NULL }, mid = { 7, &top };
	struct acpi_pci_prt bottom = { 2, &mid };
	u_int dev = 3, pin = 2;

	/* Two bridges add slots 3 and 2. The root table uses slot 7. */
	CHECK(acpi_pci_md_intr_route(&bottom, &dev, &pin) == &top);
	CHECK(dev == 7 && pin == 3);
	/* A local _PRT stops the walk before the root. */
	mid.prt_parent = NULL;
	dev = 3;
	pin = 2;
	CHECK(acpi_pci_md_intr_route(&bottom, &dev, &pin) == &mid);
	CHECK(dev == 2 && pin == 1);
	CHECK(acpi_pci_md_intr_route(&mid, &dev, &pin) == &mid);
	CHECK(dev == 2 && pin == 1);

	/* The same bus number in another domain must not intercept an MSI. */
	buses[0] = (struct pci_softc){ &foreign, 6, &root };
	buses[1] = (struct pci_softc){ &pc, 6, &lower };
	buses[2] = (struct pci_softc){ &pc, 5, &root };
	CHECK(pcihost_intr_map(&pa, &ih) == 0 && ih == 1);
	CHECK(pcihost_find_intr(&host, ih, &phandle) == &map[11]);
	CHECK(phandle == 1);
	CHECK(pcihost_find_intr(&host, 2, &phandle) == NULL);
	pa.pa_intrpin = 2;
	CHECK(pcihost_intr_map(&pa, &ih) == EINVAL);
	pa.pa_intrpin = 3;

	/* A switch forwards the endpoint ID. A bridge can replace it. */
	CHECK(md_pci_msi_requester_id(&pa) == pa.pa_tag);
	bridge[5] = PCIE_XCAP_TYPE_PCIE2PCI;
	CHECK(md_pci_msi_requester_id(&pa) == TAG(6, 0, 0));
	bridge[5] = -1;
	bridge[4] = PCIE_XCAP_TYPE_PCIE2PCI;
	CHECK(md_pci_msi_requester_id(&pa) == TAG(5, 0, 0));
	bridge[5] = PCIE_XCAP_TYPE_PCI2PCIE;
	CHECK(md_pci_msi_requester_id(&pa) == TAG(5, 0, 0));
	pa.pa_tag = root;
	CHECK(md_pci_msi_requester_id(&pa) == root);
	CHECK(pcihost_intr_map(&pa, &ih) == 0 && ih == 1);
	ncells = 0;
	CHECK(pcihost_intr_map(&pa, &ih) == ENXIO);
	CHECK(pcihost_find_intr(&host, 0, &phandle) == NULL);
	ncells = 8;
	CHECK(pcihost_find_intr(&host, 1, &phandle) == NULL);
	CHECK(pcihost_intr_map(&pa, &ih) == ENXIO);
	puts("PCI interrupt routing passed");
	return 0;
}
