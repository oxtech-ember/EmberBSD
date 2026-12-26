/* SPDX-License-Identifier: BSD-2-Clause */
/* Execute acpi_pci_link_route_irqs with real ACPICA resource layouts. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ACPI_APPLICATION
#include <acpi.h>

#define CHECK(c) do { \
	checks++; \
	if (!(c)) { \
		fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
		exit(EXIT_FAILURE); \
	} \
} while (0)

struct link {
	uint8_t l_irq;
	uint8_t l_pol;
	uint8_t l_trig;
	bool l_routed;
	unsigned int l_references;
};

struct acpi_pci_link_softc {
	const char *pl_name;
	struct link *pl_links;
};

static ACPI_RESOURCE resources[3];
static unsigned int pci_link_interrupt_weights[256];
static unsigned int checks;

#define PCI_INTERRUPT_VALID(irq) ((irq) != 0 && (irq) != 255)
#undef ACPI_FREE
#define ACPI_FREE(p) ((void)(p))

static ACPI_STATUS
acpi_pci_link_srs(struct acpi_pci_link_softc *sc, ACPI_BUFFER *buf)
{
	(void)sc;
	buf->Pointer = resources;
	buf->Length = sizeof(resources);
	return AE_OK;
}

const char *
AcpiFormatException(ACPI_STATUS status)
{
	(void)status;
	return "contract stub";
}

#include "acpi-pci-link-route.h"

static void
set_irq(ACPI_RESOURCE *resource, uint8_t irq, uint8_t trig, uint8_t pol)
{
	memset(resource, 0, sizeof(*resource));
	resource->Type = ACPI_RESOURCE_TYPE_IRQ;
	resource->Length = sizeof(*resource);
	resource->Data.Irq.InterruptCount = 1;
	resource->Data.Irq.Interrupts[0] = irq;
	resource->Data.Irq.Triggering = trig;
	resource->Data.Irq.Polarity = pol;
}

static void
set_extended_irq(ACPI_RESOURCE *resource, uint32_t irq, uint8_t trig,
    uint8_t pol)
{
	memset(resource, 0, sizeof(*resource));
	resource->Type = ACPI_RESOURCE_TYPE_EXTENDED_IRQ;
	resource->Length = sizeof(*resource);
	resource->Data.ExtendedIrq.InterruptCount = 1;
	resource->Data.ExtendedIrq.Interrupts[0] = irq;
	resource->Data.ExtendedIrq.Triggering = trig;
	resource->Data.ExtendedIrq.Polarity = pol;
}

static void
check_routed_resource(unsigned int target, uint32_t irq, uint8_t trig,
    uint8_t pol)
{
	struct link links[2] = {
		{ .l_irq = 41, .l_references = 3 },
		{ .l_irq = 42, .l_references = 5 },
	};
	struct acpi_pci_link_softc sc = { .pl_name = "contract", .pl_links = links };
	int got_irq = -1, got_trig = -1, got_pol = -1;

	links[target].l_routed = false;
	links[1 - target].l_routed = true;
	memset(pci_link_interrupt_weights, 0, sizeof(pci_link_interrupt_weights));

	CHECK(acpi_pci_link_route_irqs(&sc, &got_irq, &got_pol,
	    &got_trig) == AE_OK);
	CHECK(got_irq == (int)irq);
	CHECK(got_trig == trig);
	CHECK(got_pol == pol);
	CHECK(links[target].l_routed);
	CHECK(pci_link_interrupt_weights[links[target].l_irq] ==
	    links[target].l_references);
	CHECK(pci_link_interrupt_weights[links[1 - target].l_irq] == 0);
}

static void
check_order(bool extended_first, uint32_t first_irq, uint8_t first_trig,
	uint8_t first_pol, uint32_t second_irq, uint8_t second_trig,
    uint8_t second_pol)
{
	if (extended_first) {
		set_extended_irq(&resources[0], first_irq, first_trig, first_pol);
		set_irq(&resources[1], (uint8_t)second_irq, second_trig, second_pol);
	} else {
		set_irq(&resources[0], (uint8_t)first_irq, first_trig, first_pol);
		set_extended_irq(&resources[1], second_irq, second_trig,
		    second_pol);
	}
	memset(&resources[2], 0, sizeof(resources[2]));
	resources[2].Type = ACPI_RESOURCE_TYPE_END_TAG;
	resources[2].Length = sizeof(resources[2]);

	check_routed_resource(0, first_irq, first_trig, first_pol);
	check_routed_resource(1, second_irq, second_trig, second_pol);
}

int
main(void)
{
	check_order(true, 0x12345678, 2, 1, 17, 1, 0);
	check_order(false, 19, 2, 0, 0x76543210, 1, 2);
	printf("acpi pci link mixed irq contract: %u checks\n", checks);
	return 0;
}
