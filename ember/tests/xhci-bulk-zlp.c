/* SPDX-License-Identifier: BSD-2-Clause */
/* Host harness for the production xhci_bulk_zlp helpers. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef unsigned int u_int;
typedef int usbd_status;

#define USBD_FORCE_SHORT_XFER 0x08
#define USBD_ZLP_ALWAYS 0x20
#define USBD_NORMAL_COMPLETION 0

typedef struct usb_endpoint_descriptor {
	uint16_t wMaxPacketSize;
} usb_endpoint_descriptor_t;

struct usbd_endpoint {
	struct usb_endpoint_descriptor *ue_edesc;
};

struct usbd_pipe {
	struct usbd_endpoint *up_endpoint;
};

struct usbd_xfer {
	struct usbd_pipe *ux_pipe;
	uint32_t ux_flags;
	uint32_t ux_length;
	bool ux_read;
};

struct xhci_trb {
	uint32_t trb_2;
};

#define UGETW(w) (w)
#define UE_GET_SIZE(w) ((w) & 0x7ff)
#define XHCI_TRB_2_REM_GET(w) (w)
/* The fixture stores TRB fields in host byte order. */
#undef le32toh
#define le32toh(w) (w)

static bool
usbd_xfer_isread(const struct usbd_xfer *xfer)
{
	return xfer->ux_read;
}

#include "production.h"

static void
check(const struct usbd_xfer *xfer, uint32_t packet, uint32_t length,
	uint32_t flags, bool read, bool expects_zlp)
{
	struct usbd_xfer test = *xfer;
	struct xhci_trb data = { .trb_2 = length }, zlp = { 0 };
	const bool expected = !read && expects_zlp;

	test.ux_length = length;
	test.ux_flags = flags;
	test.ux_read = read;
	test.ux_pipe->up_endpoint->ue_edesc->wMaxPacketSize = packet;
	if (xhci_bulk_zlp(&test) != expected) {
		fprintf(stderr, "predicate mismatch: mps=%u len=%u "
		    "flags=%#x read=%d\n",
		    packet, length, flags, read);
		exit(EXIT_FAILURE);
	}
	if (xhci_bulk_zlp_event_defer(&test, true,
	    USBD_NORMAL_COMPLETION, &data) != expected ||
	    xhci_bulk_zlp_event_defer(&test, true,
	    USBD_NORMAL_COMPLETION, &zlp) ||
	    xhci_bulk_zlp_event_defer(&test, true, 1, NULL) ||
	    xhci_bulk_zlp_event_defer(&test, false,
	    USBD_NORMAL_COMPLETION, NULL)) {
		fprintf(stderr, "completion mismatch: mps=%u len=%u "
		    "flags=%#x read=%d\n",
		    packet, length, flags, read);
		exit(EXIT_FAILURE);
	}
}

int
main(void)
{
	struct usb_endpoint_descriptor edesc = { .wMaxPacketSize = 64 };
	struct usbd_endpoint endpoint = { .ue_edesc = &edesc };
	struct usbd_pipe pipe = { .up_endpoint = &endpoint };
	struct usbd_xfer xfer = { .ux_pipe = &pipe };
	static const struct {
		uint32_t length, flags;
		bool zlp;
	} cases[] = {
		{ 0, 0, false }, { 0, USBD_FORCE_SHORT_XFER, false },
		{ 0, USBD_ZLP_ALWAYS, false }, { 1, 0, false },
		{ 1, USBD_FORCE_SHORT_XFER, false },
		{ 1, USBD_ZLP_ALWAYS, true },
		{ 63, USBD_FORCE_SHORT_XFER, false },
		{ 64, USBD_FORCE_SHORT_XFER, true },
		{ 64, USBD_ZLP_ALWAYS, true },
		{ 64, USBD_FORCE_SHORT_XFER | USBD_ZLP_ALWAYS, true },
		{ 65, USBD_FORCE_SHORT_XFER, false },
		{ 128, USBD_FORCE_SHORT_XFER, true },
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
		for (int read = 0; read < 2; read++)
			check(&xfer, 64, cases[i].length, cases[i].flags,
			    read != 0, cases[i].zlp);

	check(&xfer, 0, 64, USBD_FORCE_SHORT_XFER, false, false);
	check(&xfer, 0, 64, USBD_ZLP_ALWAYS, false, true);
	puts("xhci-bulk-zlp: segments and completion policy ok");
	return EXIT_SUCCESS;
}
