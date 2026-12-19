#include <assert.h>
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifndef __packed
#define __packed __attribute__((__packed__))
#endif
#include <dev/ic/i82801lpcreg.h>
#include <dev/pci/pcidevs.h>
#include <dev/pci/pcireg.h>

#ifndef MODEL_BUS_BITS
#define MODEL_BUS_BITS 64
#endif
#if MODEL_BUS_BITS == 64
typedef uint64_t bus_addr_t;
#else
typedef uint32_t bus_addr_t;
#endif
typedef bus_addr_t bus_size_t;
typedef bus_addr_t bus_space_handle_t;
typedef int bus_space_tag_t;
typedef int pci_chipset_tag_t;
typedef unsigned pcitag_t;
typedef uint32_t pcireg_t;
typedef int device_t;

struct pci_attach_args {
	pci_chipset_tag_t pa_pc;
	bus_space_tag_t pa_memt;
};

#define PCI_BAR0 0x10
#define PCI_BAR1 0x14
#define MSI_BAR0 UINT64_C(0x000000b830060000)
#define BAR32 UINT64_C(0xc0020000)
#define MODEL_PCH UINT64_C(0xc0100000)
#define MODEL_PWRM UINT64_C(0xc0200000)
#define W1C_STATUS (PCI_STATUS_MASTER_ABORT | PCI_STATUS_PARITY_DETECT)

struct fixture {
	unsigned solution_writes;
	unsigned maps;
	unsigned reads;
	unsigned unmaps;
	unsigned bar_type;
	unsigned fn;
	unsigned expected_maps;
	unsigned expected_reads;
	unsigned expected_writes;
	pcireg_t command;
	pcireg_t status;
	uint64_t bar;
	uint64_t pch;
	uint64_t pwrm;
	uint16_t pch_devid;
	bus_space_handle_t mapped;
	bool missing;
	bool map_soc_fails;
	bool map_pch_fails;
	bool enable_fails;
	bool restore_fails;
	bool invalid_csr;
};

static struct fixture hw;

static pcitag_t
pci_make_tag(pci_chipset_tag_t pc, int bus, int dev, int fn)
{
	assert(pc == 0 && bus == 0 && dev == 0x14);
	return (pcitag_t)fn;
}

static pcireg_t
pci_conf_read(pci_chipset_tag_t pc, pcitag_t tag, int reg)
{
	assert(pc == 0);
	if (reg == PCI_ID_REG)
		return !hw.missing && tag == hw.fn ?
		    PCI_ID_CODE(PCI_VENDOR_INTEL, PMC_SSRAM_SOC_ARL_S) :
		    UINT32_MAX;
	assert(tag == hw.fn);
	switch (reg) {
	case PCI_BAR0:
		return (pcireg_t)hw.bar | hw.bar_type;
	case PCI_BAR1:
		assert(hw.bar_type == PCI_MAPREG_MEM_TYPE_64BIT);
		return (pcireg_t)(hw.bar >> 32);
	case PCI_COMMAND_STATUS_REG:
		return hw.invalid_csr ? UINT32_MAX : hw.command | hw.status;
	default:
		assert(!"unexpected PCI config read");
		return UINT32_MAX;
	}
}

static void
pci_conf_write(pci_chipset_tag_t pc, pcitag_t tag, int reg, pcireg_t value)
{
	bool enable = (value & PCI_COMMAND_MEM_ENABLE) != 0;

	assert(pc == 0 && tag == hw.fn && reg == PCI_COMMAND_STATUS_REG);
	assert(hw.solution_writes == (enable ? 0 : 1));
	assert((value & ~(PCI_COMMAND_MASK)) == 0);
	hw.solution_writes++;
	hw.status &= ~(value & W1C_STATUS);
	if (!(enable ? hw.enable_fails : hw.restore_fails))
		hw.command = value & PCI_COMMAND_MASK;
}

static int
bus_space_map(bus_space_tag_t tag, bus_addr_t addr, bus_size_t size, int flags,
    bus_space_handle_t *h)
{
	assert(tag == 0 && size == PMC_SSRAM_SIZE && flags == 0);
	assert(hw.mapped == 0);
	hw.maps++;
	if (addr == hw.bar && hw.map_soc_fails)
		return EBUSY;
	if (addr == hw.pch && hw.map_pch_fails)
		return ENOMEM;
	assert(addr == hw.bar || addr == hw.pch);
	hw.mapped = *h = addr;
	return 0;
}

static void
bus_space_unmap(bus_space_tag_t tag, bus_space_handle_t h, bus_size_t size)
{
	assert(tag == 0 && size == PMC_SSRAM_SIZE && hw.mapped == h);
	hw.unmaps++;
	hw.mapped = 0;
}

static uint16_t
bus_space_read_2(bus_space_tag_t tag, bus_space_handle_t h, bus_size_t offset)
{
	assert(tag == 0 && h == hw.pch && hw.mapped == h);
	assert((hw.command & PCI_COMMAND_MEM_ENABLE) != 0);
	assert(offset == PMC_SSRAM_DEVID);
	hw.reads++;
	return hw.pch_devid;
}

static uint32_t
bus_space_read_4(bus_space_tag_t tag, bus_space_handle_t h, bus_size_t offset)
{
	assert(tag == 0 && hw.mapped == h);
	assert((hw.command & PCI_COMMAND_MEM_ENABLE) != 0);
	hw.reads++;
	if (h == hw.bar) {
		if (offset == PMC_SSRAM_PCH)
			return (uint32_t)hw.pch;
		assert(offset == PMC_SSRAM_PCH + 4);
		return (uint32_t)(hw.pch >> 32);
	}
	assert(h == hw.pch);
	if (offset == PMC_SSRAM_PWRM)
		return (uint32_t)hw.pwrm;
	assert(offset == PMC_SSRAM_PWRM + 4);
	return (uint32_t)(hw.pwrm >> 32);
}

static void __attribute__((__format__(__printf__, 2, 3)))
aprint_normal_dev(device_t dev, const char *format, ...)
{
	va_list args;

	assert(dev == 0);
	va_start(args, format);
	vfprintf(stderr, format, args);
	va_end(args);
}

#include "ichsmb-ssram-functions.inc"

int
main(int argc, char **argv)
{
	const struct pci_attach_args pa = {0};
	uint64_t expected_pwrm = MODEL_PWRM;
	unsigned expected_unmaps = 2;
	pcireg_t initial_command, expected_command;

	assert(argc == 2);
	const char *name = argv[1];
	hw = (struct fixture){
		.expected_maps = 2,
		.expected_reads = 5,
		.expected_writes = 2,
		.status = PCI_STATUS_CAPLIST_SUPPORT | W1C_STATUS,
		.bar = MSI_BAR0,
		.bar_type = PCI_MAPREG_MEM_TYPE_64BIT,
		.pch = MODEL_PCH,
		.pwrm = MODEL_PWRM,
		.pch_devid = PMC_SSRAM_PCH_ARL_S,
	};
	if (strcmp(name, "disabled-msi") == 0) {
		/* Use the Command and BAR0/1 from the MSI capture. */
	} else if (strcmp(name, "already-enabled") == 0) {
		hw.command = PCI_COMMAND_MEM_ENABLE | PCI_COMMAND_SERR_ENABLE;
		hw.expected_writes = 0;
	} else if (strcmp(name, "other-command-bits") == 0) {
		hw.command = PCI_COMMAND_IO_ENABLE | PCI_COMMAND_INTERRUPT_DISABLE;
		hw.fn = 2;
	} else if (strcmp(name, "32bit-bar") == 0) {
		hw.bar = BAR32;
		hw.bar_type = PCI_MAPREG_MEM_TYPE_32BIT;
	} else if (strcmp(name, "soc-map-fails") == 0 ||
	    strcmp(name, "enable-fails") == 0 ||
	    strcmp(name, "missing-pch") == 0) {
		hw.map_soc_fails = strcmp(name, "soc-map-fails") == 0;
		hw.enable_fails = strcmp(name, "enable-fails") == 0;
		if (!hw.map_soc_fails && !hw.enable_fails)
			hw.pch = UINT64_MAX;
		hw.expected_maps = 1;
		hw.expected_reads = hw.map_soc_fails || hw.enable_fails ? 0 : 2;
		hw.expected_writes = hw.map_soc_fails ? 0 : 2;
		expected_unmaps = hw.map_soc_fails ? 0 : 1;
		expected_pwrm = 0;
	} else if (strcmp(name, "pch-map-fails") == 0) {
		hw.map_pch_fails = true;
		hw.expected_reads = 2;
		expected_unmaps = 1;
		expected_pwrm = 0;
	} else if (strcmp(name, "invalid-pch-id") == 0) {
		hw.pch_devid = UINT16_MAX;
		expected_pwrm = 0;
	} else if (strcmp(name, "invalid-pwrm-span") == 0) {
		if (sizeof(bus_addr_t) == 4) {
			hw.bar = BAR32;
			hw.bar_type = PCI_MAPREG_MEM_TYPE_32BIT;
		}
		hw.pwrm = (bus_addr_t)-1 - UINT64_C(0x100);
		expected_pwrm = 0;
	} else if (strcmp(name, "restore-fails") == 0) {
		hw.restore_fails = true;
		expected_pwrm = 0;
	} else {
		if (strcmp(name, "missing-soc") == 0)
			hw.missing = true;
		else if (strcmp(name, "invalid-csr") == 0)
			hw.invalid_csr = true;
		else if (strcmp(name, "unassigned-bar") == 0)
			hw.bar = 0;
		else if (strcmp(name, "malformed-bar") == 0)
			hw.bar = UINT64_MAX & PCI_MAPREG_MEM64_ADDR_MASK;
		else if (strcmp(name, "unaligned-bar") == 0)
			hw.bar |= 0x10;
		else if (strcmp(name, "io-bar") == 0)
			hw.bar_type = PCI_MAPREG_TYPE_IO;
		else
			assert(strcmp(name, "bar-above-32bits") == 0 &&
			    sizeof(bus_addr_t) == 4);
		hw.expected_maps = hw.invalid_csr ? 1 : 0;
		hw.expected_reads = 0;
		hw.expected_writes = 0;
		expected_unmaps = hw.invalid_csr ? 1 : 0;
		expected_pwrm = 0;
	}

	initial_command = hw.command;
	expected_command = initial_command |
	    (hw.restore_fails ? PCI_COMMAND_MEM_ENABLE : 0);
	uint64_t result = ichsmb_ssram_pwrm(0, &pa);

	if (result != expected_pwrm) {
		fprintf(stderr, "%s: PWRMBASE 0x%"PRIx64", expected 0x%"PRIx64"\n",
		    name, result, expected_pwrm);
		return 1;
	}
	assert(hw.command == expected_command);
	assert(hw.status == (PCI_STATUS_CAPLIST_SUPPORT | W1C_STATUS));
	assert(hw.maps == hw.expected_maps && hw.unmaps == expected_unmaps);
	assert(hw.solution_writes == hw.expected_writes);
	assert(hw.reads == hw.expected_reads);
	assert(hw.mapped == 0);
	printf("%s: PASS\n", name);
	return 0;
}
