/* SPDX-License-Identifier: BSD-2-Clause */
/* Check the tree selection before EFI releases boot services. */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(test) do { if (!(test)) { \
	fprintf(stderr, "EFI FDT selection failed at line %d\n", __LINE__); \
	exit(EXIT_FAILURE); \
} } while (0)

static uintptr_t dtb_addr;
static int size, external_error;

static int
efi_fdt_set_data(void *dtb)
{
	CHECK((uintptr_t)dtb == dtb_addr);
	if (external_error != 0)
		return external_error;
	size = 2;
	return 0;
}

static int
efi_fdt_size(void)
{
	return size;
}

#ifdef EFIBOOT_ACPI
#define ELFDATA2LSB 1
static int netbsd_elf_data = ELFDATA2LSB;
static int acpi, acpi_error;
#define efi_acpi_available() acpi
static int
efi_fdt_create_acpifdt(void)
{
	if (acpi_error != 0)
		return acpi_error;
	size = 3;
	return 0;
}
#endif

#include "select.h"

int
main(void)
{
	CHECK(efi_fdt_select() == ENOENT);
	size = 1;
	CHECK(efi_fdt_select() == 0 && size == 1);
	dtb_addr = 1;
	CHECK(efi_fdt_select() == 0 && size == 2);
	external_error = EINVAL;
	CHECK(efi_fdt_select() == EINVAL);
#ifdef EFIBOOT_ACPI
	acpi = 1;
	size = 0;
	CHECK(efi_fdt_select() == 0 && size == 3);
	acpi_error = ENOMEM;
	CHECK(efi_fdt_select() == ENOMEM);
	netbsd_elf_data = 2;
	dtb_addr = 0;
	size = 0;
	CHECK(efi_fdt_select() == ENOENT);
#endif
	return 0;
}
