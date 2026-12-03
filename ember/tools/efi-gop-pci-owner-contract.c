/* SPDX-License-Identifier: BSD-2-Clause */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gop-pci-owner.h"

typedef size_t UINTN;
typedef int EFI_STATUS;
typedef int EFI_GUID;
typedef struct handle *EFI_HANDLE;
typedef struct path {
	EFI_HANDLE parent;
	unsigned type;
	unsigned consumed;
} EFI_DEVICE_PATH;
typedef struct mode {
	uint64_t FrameBufferBase;
	UINTN FrameBufferSize;
} EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE;
typedef struct gop {
	EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE *Mode;
} EFI_GRAPHICS_OUTPUT_PROTOCOL;
typedef struct io {
	EFI_STATUS (*GetLocation)(struct io *, UINTN *, UINTN *, UINTN *,
	    UINTN *);
	EFI_HANDLE handle;
} EFI_PCI_IO_PROTOCOL;

#define EFI_SUCCESS 0
#define EFI_UNSUPPORTED 3
#define EFI_DEVICE_ERROR 7
#define EFI_NOT_FOUND 14
#define EFI_ERROR(status) ((status) != EFI_SUCCESS)
#define EFI_PCI_IO_PROTOCOL_GUID 1
#define ByProtocol 2
#define HARDWARE_DEVICE_PATH 1
#define HW_PCI_DP 1
#define IsDevicePathEnd(path) ((path)->type == 0)
#define DevicePathType(path) ((path)->type)
#define DevicePathSubType(path) 1
#define DevicePathNodeLength(path) sizeof(*(path))
#define NextDevicePathNode(path) ((path) + 1)
#define uefi_call_wrapper(fn, n, ...) (fn)(__VA_ARGS__)
#define FreePool free

struct handle {
	EFI_STATUS gop_status, path_status, location_status;
	unsigned device;
	EFI_DEVICE_PATH path[3];
	EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE mode;
	EFI_GRAPHICS_OUTPUT_PROTOCOL gop;
	EFI_PCI_IO_PROTOCOL io;
};

static EFI_GUID GraphicsOutputProtocol = 2;
static EFI_GUID DevicePathProtocol = 3;
static struct handle handles[3];
static EFI_GRAPHICS_OUTPUT_PROTOCOL *efi_gop = &handles[0].gop;

static EFI_STATUS
get_location(EFI_PCI_IO_PROTOCOL *io, UINTN *segment, UINTN *bus,
    UINTN *device, UINTN *function)
{
	*segment = *bus = *function = 0;
	*device = io->handle->device;
	return io->handle->location_status;
}

static EFI_STATUS
handle_protocol(EFI_HANDLE handle, EFI_GUID *protocol, void **out)
{
	EFI_STATUS status = EFI_SUCCESS;

	switch (*protocol) {
	case EFI_PCI_IO_PROTOCOL_GUID:
		*out = &handle->io;
		break;
	case 2:
		*out = &handle->gop;
		status = handle->gop_status;
		break;
	case 3:
		assert(protocol == &DevicePathProtocol);
		*out = handle->path;
		status = handle->path_status;
		break;
	}
	return status;
}

static EFI_STATUS
locate_device_path(EFI_GUID *protocol, EFI_DEVICE_PATH **path, EFI_HANDLE *out)
{
	assert(*protocol == EFI_PCI_IO_PROTOCOL_GUID);
	*out = (*path)->parent;
	if (*out == NULL)
		return EFI_NOT_FOUND;
	*path += (*path)->consumed;
	return EFI_SUCCESS;
}

static const struct {
	EFI_STATUS (*HandleProtocol)(EFI_HANDLE, EFI_GUID *, void **);
	EFI_STATUS (*LocateDevicePath)(EFI_GUID *, EFI_DEVICE_PATH **, EFI_HANDLE *);
} services = { handle_protocol, locate_device_path }, *BS = &services;

static struct {
	EFI_HANDLE ConsoleOutHandle;
} system_table, *ST = &system_table;

static EFI_STATUS
LibLocateHandle(int search, EFI_GUID *protocol, void *key, UINTN *count,
    EFI_HANDLE **out)
{
	assert(search == ByProtocol && protocol == &GraphicsOutputProtocol);
	assert(key == NULL);
	*count = sizeof(handles) / sizeof(handles[0]);
	*out = malloc(*count * sizeof(**out));
	assert(*out != NULL);
	for (UINTN i = 0; i < *count; i++)
		(*out)[i] = &handles[i];
	return EFI_SUCCESS;
}

#include "efi-gop-owner.h"

static struct btinfo_framebuffer
discover(void)
{
	struct btinfo_framebuffer fb = { .physaddr = 0x70800000,
	    .height = 1600, .stride = 10240 };
	efi_gop_framebuffer_owner(&fb);
	return fb;
}

int
main(void)
{
	struct btinfo_framebuffer fb;

	for (unsigned i = 0; i < sizeof(handles) / sizeof(handles[0]); i++) {
		struct handle *h = &handles[i];
		h->mode = (EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE){ 0x70800000, 0xfa0000 };
		h->gop.Mode = &h->mode;
		h->device = i + 1;
		h->path[0] = (EFI_DEVICE_PATH){ h, HARDWARE_DEVICE_PATH, 1 };
		h->io = (EFI_PCI_IO_PROTOCOL){ get_location, h };
	}
	/* The splitter borrows the framebuffer from only the Intel GOP. */
	handles[0].path_status = EFI_UNSUPPORTED;
	handles[2].mode.FrameBufferBase += handles[2].mode.FrameBufferSize;
	fb = discover();
	assert(btinfo_fb_pci_relation(&fb, 0, 0, 2, 0) == BI_FB_OWNER_MATCH);

	/* Virtual console output can retain a different mode on the same base. */
	handles[2].mode = handles[1].mode;
	handles[2].mode.FrameBufferSize += 4096;
	handles[2].path_status = EFI_UNSUPPORTED;
	ST->ConsoleOutHandle = &handles[2];
	fb = discover();
	assert(btinfo_fb_pci_relation(&fb, 0, 0, 2, 0) == BI_FB_OWNER_MATCH);
	ST->ConsoleOutHandle = NULL;
	fb = discover();
	assert(btinfo_fb_pci_relation(&fb, 0, 0, 2, 0) == BI_FB_OWNER_CONFLICT);
	handles[2].path_status = EFI_SUCCESS;

	/* A different extent can still claim the same active pixels. */
	handles[2].mode = handles[1].mode;
	handles[2].mode.FrameBufferSize += 4096;
	handles[2].location_status = EFI_DEVICE_ERROR;
	fb = discover();
	assert(btinfo_fb_pci_relation(&fb, 0, 0, 2, 0) == BI_FB_OWNER_CONFLICT);
	handles[2].location_status = EFI_SUCCESS;
	handles[2].mode.FrameBufferBase += 4096;
	fb = discover();
	assert(btinfo_fb_pci_relation(&fb, 0, 0, 2, 0) == BI_FB_OWNER_CONFLICT);

	/* Two physical devices claim the same complete framebuffer. */
	handles[2].mode = handles[1].mode;
	fb = discover();
	assert(btinfo_fb_pci_relation(&fb, 0, 0, 2, 0) == BI_FB_OWNER_CONFLICT);
	handles[2].location_status = EFI_DEVICE_ERROR;
	fb = discover();
	assert(btinfo_fb_pci_relation(&fb, 0, 0, 2, 0) == BI_FB_OWNER_CONFLICT);
	handles[2].gop_status = EFI_DEVICE_ERROR;
	fb = discover();
	assert(btinfo_fb_pci_relation(&fb, 0, 0, 2, 0) == BI_FB_OWNER_CONFLICT);
	handles[2].gop_status = EFI_SUCCESS;
	handles[2].path[0].parent = NULL;
	fb = discover();
	assert(btinfo_fb_pci_relation(&fb, 0, 0, 2, 0) == BI_FB_OWNER_CONFLICT);

	/* LocateDevicePath can resolve a bridge and leave a PCI child. */
	handles[2].mode.FrameBufferBase += handles[2].mode.FrameBufferSize;
	handles[2].location_status = EFI_SUCCESS;
	handles[1].path[0].parent = &handles[2];
	handles[1].path[1].type = HARDWARE_DEVICE_PATH;
	fb = discover();
	assert(btinfo_fb_pci_relation(&fb, 0, 0, 3, 0) == BI_FB_OWNER_CONFLICT);
	/* An ACPI display node after the endpoint does not hide a PCI child. */
	handles[1].path[0].parent = &handles[1];
	handles[1].path[1].type = 2;
	fb = discover();
	assert(btinfo_fb_pci_relation(&fb, 0, 0, 2, 0) == BI_FB_OWNER_MATCH);
	puts("efi-gop-pci-owner: ok");
	return 0;
}
