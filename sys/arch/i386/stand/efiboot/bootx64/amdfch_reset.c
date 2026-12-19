/* SPDX-License-Identifier: BSD-2-Clause */
/* EFI trial reset for the Family 17h Model 18h B1 FCH. */

#include "../efiboot.h"
#include <stand/efiboot/efislot.h>
#include <dev/pci/amdfchwdtreg.h>
#include <efipciio.h>

#include "trial_reset.h"

static volatile uint8_t * const pm = (void *)(uintptr_t)AMDFCH_WDT_PM_BASE;
static volatile uint32_t * const wdt = (void *)(uintptr_t)AMDFCH_WDT_ACPI_BASE;
static volatile uint32_t * const fixed = (void *)(uintptr_t)AMDFCH_WDT_FIXED_BASE;

static bool
overlap(uint64_t lo, uint64_t hi)
{
	return (lo <= AMDFCH_WDT_FIXED_BASE + AMDFCH_WDT_FIXED_SIZE - 1 &&
	    hi >= AMDFCH_WDT_FIXED_BASE) ||
	    (lo <= AMDFCH_WDT_PM_BASE + AMDFCH_WDT_PM_ISA && hi >= AMDFCH_WDT_PM_BASE) ||
	    (lo <= AMDFCH_WDT_ACPI_BASE + AMDFCH_WDT_SIZE - 1 && hi >= AMDFCH_WDT_ACPI_BASE);
}

static bool
pci_read(EFI_PCI_IO_PROTOCOL *pci, unsigned reg, uint32_t *value)
{
	return !EFI_ERROR(uefi_call_wrapper(pci->Pci.Read, 5, pci, EfiPciIoWidthUint32,
	    reg, 1, value));
}

/* Check the ranges a root-port bridge forwards to its downstream devices. */
static bool
bridge_clear(EFI_PCI_IO_PROTOCOL *pci)
{
	for (unsigned reg = 0x20; reg <= 0x24; reg += 4) {
		uint32_t range, upper;
		uint64_t base, limit;

		if (!pci_read(pci, reg, &range))
			return false;
		base = (uint64_t)(range & 0xfff0) << 16;
		limit = (range & 0xfff00000) | 0xfffff;
		if (reg == 0x24 && (range & 1)) {
			if (!pci_read(pci, 0x28, &upper))
				return false;
			base |= (uint64_t)upper << 32;
			if (!pci_read(pci, 0x2c, &upper))
				return false;
			limit |= (uint64_t)upper << 32;
		}
		if (base <= limit && overlap(base, limit))
			return false;
	}
	return true;
}

/* A BAR is naturally aligned to its size. Use the largest possible range
 * at its assigned address without disabling the device to size the BAR. */
static bool
bars_clear(EFI_PCI_IO_PROTOCOL *pci, unsigned count)
{
	uint32_t rom;

	for (unsigned index = 0; index < count; index++) {
		uint32_t low, high;
		uint64_t base;

		if (!pci_read(pci, 0x10 + 4 * index, &low))
			return false;
		if (low & 1)
			continue;
		base = low & ~0xfU;
		if ((low & 6) == 4) {
			if (++index == count || !pci_read(pci, 0x10 + 4 * index, &high))
				return false;
			base |= (uint64_t)high << 32;
		}
		if (base && overlap(base, base | ((base & -base) - 1)))
			return false;
	}
	/* Expansion ROM decoding uses a separate BAR on endpoints and bridges. */
	if (!pci_read(pci, count == 6 ? 0x30 : 0x38, &rom))
		return false;
	if (rom & 1) {
		uint64_t base = rom & 0xfffff800U;
		if (!base || overlap(base, base | ((base & -base) - 1)))
			return false;
	}
	return true;
}

static bool
pci_clear(void)
{
	static EFI_GUID guid = EFI_PCI_IO_PROTOCOL_GUID;
	EFI_HANDLE *handles;
	UINTN count, seg, bus, dev, func;
	bool found = false, clear = true;

	if (EFI_ERROR(uefi_call_wrapper(BS->LocateHandleBuffer, 5, ByProtocol,
	    &guid, NULL, &count, &handles)))
		return false;
	for (UINTN i = 0; i < count && clear; i++) {
		EFI_PCI_IO_PROTOCOL *pci;
		uint32_t id, class, header;

		if (EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, handles[i],
		    &guid, (void **)&pci)) ||
		    EFI_ERROR(uefi_call_wrapper(pci->GetLocation, 5, pci,
		    &seg, &bus, &dev, &func)) || seg != 0) {
			clear = false;
			break;
		}
		if (bus != 0)
			continue;
		if (!pci_read(pci, 0, &id) || !pci_read(pci, 8, &class) ||
		    !pci_read(pci, 12, &header)) {
			clear = false;
			break;
		}
		if (dev == 20 && func == 0 && id == 0x790b1022 && class == 0x0c050061)
			found = true;
		switch ((header >> 16) & 0x7f) {
		case 0:
			clear = bars_clear(pci, 6);
			break;
		case 1:
			clear = bars_clear(pci, 2) && bridge_clear(pci);
			break;
		default:
			clear = false;
		}
	}
	FreePool(handles);
	return found && clear;
}

static bool
memory_clear(void)
{
	UINTN entries, key, stride;
	UINT32 version;
	EFI_MEMORY_DESCRIPTOR *map, *md;
	bool clear = true;

	map = LibMemoryMap(&entries, &key, &stride, &version);
	if (map == NULL)
		return false;
	for (md = map; entries--; md = NextMemoryDescriptor(md, stride)) {
		if (md->NumberOfPages == 0 || md->PhysicalStart > AMDFCH_WDT_ACPI_BASE + AMDFCH_WDT_SIZE)
			continue;
		if (md->NumberOfPages > (~(uint64_t)0 - md->PhysicalStart) / EFI_PAGE_SIZE ||
		    (overlap(md->PhysicalStart, md->PhysicalStart + md->NumberOfPages * EFI_PAGE_SIZE - 1) &&
		    md->Type != EfiReservedMemoryType && md->Type != EfiMemoryMappedIO)) {
			clear = false;
			break;
		}
	}
	FreePool(map);
	return clear;
}

/* Keep firmware-owned and running timers intact. FIRED is a W1C status. */
static bool
open_timer(uint8_t *decode)
{
	uint32_t status;

	if (!(pm[AMDFCH_WDT_PM_ISA] & AMDFCH_WDT_ISA_MMIO) ||
	    (pm[AMDFCH_WDT_PM_CONFIG] & AMDFCH_WDT_CONFIG_MASK) != AMDFCH_WDT_CONFIG_1S)
		return false;
	status = wdt[AMDFCH_WDT_CONTROL / 4];
	if (status & ~(AMDFCH_WDT_DISABLED | AMDFCH_WDT_FIRED))
		return false;
	*decode = pm[AMDFCH_WDT_PM_DECODE];
	pm[AMDFCH_WDT_PM_DECODE] = *decode | AMDFCH_WDT_DECODE_ENABLE;
	if (pm[AMDFCH_WDT_PM_DECODE] == (*decode | AMDFCH_WDT_DECODE_ENABLE)) {
		status = wdt[AMDFCH_WDT_CONTROL / 4];
		if ((status & ~AMDFCH_WDT_FIRED) == 0 && status == fixed[AMDFCH_WDT_CONTROL / 4])
			return true;
	}
	pm[AMDFCH_WDT_PM_DECODE] = *decode;
	return false;
}

const char *
amdfch_reset_provider(const char *requested, size_t len)
{
	static const char provider[] = "amd-fch";
	uint32_t cpu, b, c, d;
	uint8_t decode;

	if (len != sizeof(provider) - 1 || memcmp(requested, provider, len) != 0)
		return NULL;
	__asm volatile("cpuid" : "=a"(cpu), "=b"(b), "=c"(c), "=d"(d) : "0"(1), "2"(0));
	if (cpu != AMDFCH_WDT_CPUID || !pci_clear() || !memory_clear() || !open_timer(&decode))
		return NULL;
	pm[AMDFCH_WDT_PM_DECODE] = decode;
	return pm[AMDFCH_WDT_PM_DECODE] == decode ? provider : NULL;
}

bool
amdfch_reset_arm(void)
{
	uint8_t decode;
	uint32_t count;

	if (!open_timer(&decode))
		return false;
	wdt[AMDFCH_WDT_COUNT / 4] = AMDFCH_WDT_PERIOD;
	wdt[AMDFCH_WDT_CONTROL / 4] = AMDFCH_WDT_RUN;
	wdt[AMDFCH_WDT_CONTROL / 4] = AMDFCH_WDT_RUN | AMDFCH_WDT_TRIGGER;
	count = wdt[AMDFCH_WDT_COUNT / 4] & AMDFCH_WDT_COUNT_MASK;
	return (wdt[AMDFCH_WDT_CONTROL / 4] & ~AMDFCH_WDT_FIRED) == AMDFCH_WDT_RUN &&
	    count > 0 && count <= AMDFCH_WDT_PERIOD;
}
