/* SPDX-License-Identifier: BSD-2-Clause */
/* Origin: EmberBSD contributors (AI-assisted). */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

typedef unsigned long pci_intr_handle_t;
enum { IPL_NET = 1, PCI_INTR_MPSAFE = 2, MPSAFE = 0x100 };
static const pci_intr_handle_t cookie_sentinel = 0x55;
static pci_intr_handle_t handle, cookie;
static unsigned int established, attached;
static bool failed;

static void
check(bool valid, const char *description)
{
	if (!valid) {
		fprintf(stderr, "%s\n", description);
		failed = true;
	}
}

static int
pci_intr_alloc(void *pa, pci_intr_handle_t **out, int *counts, int type)
{
	(void)pa;
	(void)counts;
	(void)type;
	handle = 3;
	*out = &handle;
	return 0;
}

static int
pci_intr_setattr(int pc, pci_intr_handle_t *ih, int attr, bool enabled)
{
	(void)pc;
	check(ih == &handle, "MPSAFE target differs from the allocated handle");
	check(established == 0, "MPSAFE was set after interrupt establishment");
	check(attr == PCI_INTR_MPSAFE && enabled, "Incorrect MPSAFE attribute");
	*ih |= MPSAFE;
	return 0;
}

static const char *
pci_intr_string(int pc, pci_intr_handle_t ih, char *buf, size_t size)
{
	(void)pc;
	(void)ih;
	return snprintf(buf, size, "msix0 vec 0") < (int)size ? buf : NULL;
}

static int
re_intr(void *arg)
{
	(void)arg;
	return 0;
}

static const char *
device_xname(const char *name)
{
	return name;
}

static void *
pci_intr_establish_xname(int pc, pci_intr_handle_t ih, int level,
    int (*handler)(void *), void *arg, const char *name)
{
	(void)pc;
	(void)level;
	(void)handler;
	(void)arg;
	(void)name;
	established++;
	check(ih == (3 | MPSAFE), "Establish did not receive MPSAFE on the allocated handle");
	return &cookie;
}

static void
re_attach(void *arg)
{
	(void)arg;
	attached++;
}

static void
mock_print(const char *format, ...)
{
	(void)format;
}

#define aprint_error mock_print
#define aprint_error_dev(self, ...) ((void)(self), mock_print(__VA_ARGS__))
#define aprint_normal_dev(self, ...) ((void)(self), mock_print(__VA_ARGS__))

static void
run_fragment(void)
{
	struct { pci_intr_handle_t *sc_pihp; void *sc_ih; } state = {0}, *psc = &state;
	struct { const char *sc_dev; } softc = {"re0"}, *sc = &softc;
	void *pa = NULL, *self = sc;
	const int pc = 0;
	char intrbuf[32];
	const char *intrstr;

#include "fragment.h"

	check(psc->sc_ih == &cookie, "Interrupt establishment cookie pointer changed");
	check(cookie == cookie_sentinel, "Interrupt establishment cookie contents changed");
}

int
main(void)
{
	cookie = cookie_sentinel;
	run_fragment();
	check(established == 1 && attached == 1, "Expected one establish and one driver attach");
	if (failed)
		return EXIT_FAILURE;
	puts("PASS: MPSAFE handle and interrupt cookie");
	return EXIT_SUCCESS;
}
