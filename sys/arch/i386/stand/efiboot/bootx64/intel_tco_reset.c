/* SPDX-License-Identifier: BSD-2-Clause */
/* Origin: EmberBSD contributors (AI-assisted). */

/*
 * EFI trial reset for the Intel TCO watchdog of the 700 series PCH and of
 * the ICH9, which QEMU q35 emulates.  The loader does not take a timer that
 * runs already or a reset that the platform does not let it enable.
 *
 * The timer resets the platform when it expires the second time.  One tick
 * is 0.6 s.  TCO_LOCK protects the SMI enable bit and not the timer, so the
 * loader neither needs it nor writes SMI_EN.
 *
 * A started timer does not always count.  The loader takes the timer only
 * after it sees the counter step down while no reset is possible.  Some
 * firmware disables the ACPI PM timer in the PMC, which also stops the TCO.
 * The loader enables the PM timer again only in that case, and only when
 * ACPI shows that the PMC memory is at its default address.
 */

#include "../efiboot.h"
#include <stand/efiboot/efislot.h>
#include <dev/ic/i82801lpcreg.h>
#include <efipciio.h>

#include "trial_reset.h"

/* 30 s to the first expiry, 60 s to the reset. */
#define TRIAL_TICKS		50

#define ID_700_SERIES_SMB	0x7a238086	/* 00:1f.4 */
#define ID_ICH9_LPC		0x29188086	/* 00:1f.0 */

static uint16_t tco_base;		/* I/O address, 0 if absent */
static volatile uint32_t *tco_gcs;	/* ICH9 only: NO_REBOOT is here */
static uint16_t tco_cnt, tco_rld;	/* state at selection time */

static uint16_t
tco_read(unsigned reg)
{
	uint16_t value;

	__asm volatile("inw %w1, %w0" : "=a"(value) :
	    "Nd"((uint16_t)(tco_base + reg)));
	return value;
}

static void
tco_write(unsigned reg, uint16_t value)
{

	__asm volatile("outw %w0, %w1" : : "a"(value),
	    "Nd"((uint16_t)(tco_base + reg)));
}

/* NMI_NOW is write one to clear.  Never write it back. */
static void
tco_write_cnt(uint16_t value)
{

	tco_write(TCO1_CNT, value & ~TCO1_CNT_NMI_NOW);
}

static bool
reboot_disabled(void)
{

	if (tco_gcs != NULL)
		return (*tco_gcs & LPCIB_GCS_NO_REBOOT) != 0;
	return (tco_read(TCO1_CNT) & TCO1_CNT_NO_REBOOT) != 0;
}

static bool
set_no_reboot(bool on)
{

	if (tco_gcs != NULL) {
		const uint32_t gcs = *tco_gcs;

		*tco_gcs = on ? gcs | LPCIB_GCS_NO_REBOOT :
		    gcs & ~LPCIB_GCS_NO_REBOOT;
	} else {
		const uint16_t cnt = tco_read(TCO1_CNT);

		tco_write_cnt(on ? cnt | TCO1_CNT_NO_REBOOT :
		    cnt & ~TCO1_CNT_NO_REBOOT);
	}
	return reboot_disabled() == on;
}

static bool
pci_read(EFI_PCI_IO_PROTOCOL *pci, unsigned reg, uint32_t *value)
{

	return !EFI_ERROR(uefi_call_wrapper(pci->Pci.Read, 5, pci,
	    EfiPciIoWidthUint32, reg, 1, value));
}

static bool
io_overlap(uint32_t lo, uint32_t hi)
{

	return lo <= (uint32_t)tco_base + TCO_REGSIZE - 1 && hi >= tco_base;
}

/* Read the TCO location from the function that owns it. */
static bool
find_tco(EFI_PCI_IO_PROTOCOL *pci, unsigned func, uint32_t id, uint32_t class)
{

	if (func == 4 && id == ID_700_SERIES_SMB && (class >> 16) == 0x0c05) {
		uint32_t base, control;

		if (!pci_read(pci, SMB_TCOBASE, &base) ||
		    !pci_read(pci, SMB_TCOCTL, &control) ||
		    (control & SMB_TCOCTL_TCO_BASE_EN) == 0 ||
		    (base & SMB_TCOBASE_IOS) == 0)
			return false;
		tco_base = base & SMB_TCOBASE_TCOBA;
		tco_gcs = NULL;
	} else if (func == 0 && id == ID_ICH9_LPC && (class >> 16) == 0x0601) {
		uint32_t pmbase, control, rcba;

		if (!pci_read(pci, LPCIB_PCI_PMBASE, &pmbase) ||
		    !pci_read(pci, LPCIB_PCI_ACPI_CNTL, &control) ||
		    !pci_read(pci, LPCIB_RCBA, &rcba) ||
		    (pmbase & 1) == 0 || (pmbase & 0xff80) == 0 ||
		    (control & LPCIB_ICH9_ACPI_CNTL_EN) == 0 ||
		    (rcba & LPCIB_RCBA_EN) == 0)
			return false;
		tco_base = (pmbase & 0xff80) + PMC_TCO_BASE;
		tco_gcs = (volatile uint32_t *)(uintptr_t)
		    ((rcba & ~(uint32_t)(LPCIB_RCBA_SIZE - 1)) +
		    LPCIB_GCS_OFFSET);
	}
	return true;
}

/*
 * No other function may decode the TCO ports.  A BAR is naturally aligned
 * to its size, and an I/O BAR is not larger than 256 bytes.  Use the largest
 * possible range and leave the device enabled.
 */
static bool
io_clear(EFI_PCI_IO_PROTOCOL *pci, uint32_t command, uint32_t header)
{
	const unsigned type = (header >> 16) & 0x7f;
	const unsigned bars = type == 0 ? 6 : 2;
	uint32_t value, upper;

	if (type > 1)
		return false;
	if ((command & 1) == 0)		/* no I/O decode */
		return true;
	for (unsigned i = 0; i < bars; i++) {
		if (!pci_read(pci, 0x10 + 4 * i, &value))
			return false;
		if ((value & 1) == 0) {
			if ((value & 6) == 4)
				i++;	/* 64-bit memory BAR */
			continue;
		}
		const uint32_t base = value & ~3U;
		if (base != 0 &&
		    io_overlap(base, base + MIN(base & -base, 256U) - 1))
			return false;
	}
	if (type == 1) {
		if (!pci_read(pci, 0x1c, &value))
			return false;
		uint32_t base = (value & 0x00f0) << 8;
		uint32_t limit = (value & 0xf000) | 0x0fff;
		if ((value & 0x0f) == 1) {
			if (!pci_read(pci, 0x30, &upper))
				return false;
			base |= upper << 16;
			limit |= upper & 0xffff0000U;
		}
		/* A bridge without an I/O window reads as zero. */
		if ((value & 0xffff) != 0 && base <= limit &&
		    io_overlap(base, limit))
			return false;
	}
	return true;
}

/* Find the timer, then check every function of bus 0 against it. */
static bool
pci_probe(void)
{
	static EFI_GUID guid = EFI_PCI_IO_PROTOCOL_GUID;
	EFI_HANDLE *handles;
	UINTN count, seg, bus, dev, func;
	bool clear = true;

	tco_base = 0;
	if (EFI_ERROR(uefi_call_wrapper(BS->LocateHandleBuffer, 5, ByProtocol,
	    &guid, NULL, &count, &handles)))
		return false;
	for (unsigned pass = 0; pass < 2 && clear; pass++) {
		for (UINTN i = 0; i < count && clear; i++) {
			EFI_PCI_IO_PROTOCOL *pci;
			uint32_t id, command, class, header;

			if (EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3,
			    handles[i], &guid, (void **)&pci)) ||
			    EFI_ERROR(uefi_call_wrapper(pci->GetLocation, 5,
			    pci, &seg, &bus, &dev, &func))) {
				clear = false;
				break;
			}
			if (seg != 0 || bus != 0)
				continue;
			if (!pci_read(pci, 0x00, &id) ||
			    !pci_read(pci, 0x04, &command) ||
			    !pci_read(pci, 0x08, &class) ||
			    !pci_read(pci, 0x0c, &header))
				clear = false;
			else if (pass == 1)
				clear = io_clear(pci, command, header);
			else if (dev == 31)
				clear = find_tco(pci, func, id, class);
		}
		if (tco_base == 0)
			clear = false;
	}
	FreePool(handles);
	return clear;
}

/* A device register must not be in RAM. */
static bool
is_mmio(uint64_t address)
{
	UINTN entries, key, stride;
	UINT32 version;
	EFI_MEMORY_DESCRIPTOR *map, *md;
	bool clear = true;

	map = LibMemoryMap(&entries, &key, &stride, &version);
	if (map == NULL)
		return false;
	for (md = map; entries--; md = NextMemoryDescriptor(md, stride)) {
		if (address >= md->PhysicalStart &&
		    (address - md->PhysicalStart) / EFI_PAGE_SIZE <
		    md->NumberOfPages &&
		    md->Type != EfiReservedMemoryType &&
		    md->Type != EfiMemoryMappedIO) {
			clear = false;
			break;
		}
	}
	FreePool(map);
	return clear;
}

/*
 * A halted timer is free.  QEMU leaves the halt bit clear after reset but
 * starts to count only on a write.  A counter that stands still is free too.
 */
static bool
timer_free(void)
{
	const uint16_t cnt = tco_read(TCO1_CNT);

	if (cnt == 0xffff)
		return false;
	if (cnt & TCO1_CNT_TCO_TMR_HLT)
		return true;
	const uint16_t before = tco_read(TCO_RLD);
	uefi_call_wrapper(BS->Stall, 1, 1500000);
	return tco_read(TCO_RLD) == before;
}

/*
 * Start the timer with the reset disabled and wait for one step down.  A
 * step down by one excludes a late reload.  Restore the period and the
 * reset policy, but leave the timer halted: a timer that had a clear halt
 * bit would start to count here and reset a healthy system.
 */
static bool
timer_counts(void)
{
	const bool disabled = reboot_disabled();
	const uint16_t period = tco_read(TCO_TMR2);
	uint16_t count, last;
	bool counts = false;

	if (!set_no_reboot(true))
		return false;
	tco_write(TCO_TMR2, (period & ~TCO_TMR2_MASK) | TRIAL_TICKS);
	tco_write_cnt(tco_read(TCO1_CNT) & ~TCO1_CNT_TCO_TMR_HLT);
	tco_write(TCO_RLD, 1);
	last = tco_read(TCO_RLD) & TCO_TMR2_MASK;
	for (unsigned i = 0; i < 150 && !counts; i++) {
		uefi_call_wrapper(BS->Stall, 1, 10000);
		count = tco_read(TCO_RLD) & TCO_TMR2_MASK;
		counts = count + 1 == last;
		last = count;
	}
	/* A timer that was free before stays halted. */
	tco_write_cnt(tco_read(TCO1_CNT) | TCO1_CNT_TCO_TMR_HLT);
	tco_write(TCO_TMR2, period);
	tco_write(TCO1_STS, TCO1_STS_TIMEOUT);
	tco_write(TCO2_STS, TCO2_STS_SECONDS_TO_STS);
	return set_no_reboot(disabled) && counts;
}

/*
 * The PMC is hidden from PCI, so its memory address cannot be read there.
 * Take the default only if the firmware places an LPIT residency counter in
 * that window.  A native LPIT state has its counter address at offset 40.
 */
static bool
pwrm_at_default(void)
{
	static EFI_GUID guid = ACPI_20_TABLE_GUID;
	const uint8_t *rsdp, *xsdt, *table = NULL;
	uint32_t length, offset, size;
	uint64_t address;

	if (EFI_ERROR(LibGetSystemConfigurationTable(&guid,
	    (void **)&rsdp)) || memcmp(rsdp, "RSD PTR ", 8) != 0 ||
	    rsdp[15] < 2)
		return false;
	memcpy(&address, rsdp + 24, sizeof(address));
	xsdt = (const uint8_t *)(uintptr_t)address;
	if (xsdt == NULL || memcmp(xsdt, "XSDT", 4) != 0)
		return false;
	memcpy(&length, xsdt + 4, sizeof(length));
	for (offset = 36; offset + 8 <= length; offset += 8) {
		memcpy(&address, xsdt + offset, sizeof(address));
		table = (const uint8_t *)(uintptr_t)address;
		if (table != NULL && memcmp(table, "LPIT", 4) == 0)
			break;
	}
	if (offset + 8 > length)
		return false;
	memcpy(&length, table + 4, sizeof(length));
	for (offset = 36; offset + 56 <= length; offset += size) {
		memcpy(&size, table + offset + 4, sizeof(size));
		if (size < 56)
			break;
		memcpy(&address, table + offset + 40, sizeof(address));
		/* Type 0 is a native state; space 0 is system memory. */
		if (table[offset] == 0 && table[offset + 36] == 0 &&
		    address - PWRM_BASE_DEFAULT < PWRM_SIZE)
			return true;
	}
	return false;
}

/*
 * Enable the ACPI PM timer of a 700 series PCH.  Restore the register if the
 * TCO still stands.
 */
static bool
enable_pm_timer(void)
{
	const uint64_t address = PWRM_BASE_DEFAULT + PWRM_ACPI_TMR_CTL;
	volatile uint8_t *control = (volatile uint8_t *)(uintptr_t)address;
	uint8_t value;

	/* The ICH9 has no such register. */
	if (tco_gcs != NULL || !pwrm_at_default() || !is_mmio(address))
		return false;
	value = *control;
	if (value == 0xff || (value & PWRM_ACPI_TIM_DIS) == 0)
		return false;
	*control = value & ~PWRM_ACPI_TIM_DIS;
	if (timer_counts())
		return true;
	*control = value;
	return false;
}

const char *
intel_tco_reset_provider(const char *requested, size_t len)
{
	static const char provider[] = "intel-tco";

	if (len != sizeof(provider) - 1 ||
	    memcmp(requested, provider, len) != 0)
		return NULL;
	if (!pci_probe() ||
	    (tco_gcs != NULL && !is_mmio((uintptr_t)tco_gcs)) ||
	    !timer_free())
		return NULL;
	/* Show that the platform lets the timer reset it, then restore. */
	if (reboot_disabled() &&
	    (!set_no_reboot(false) || !set_no_reboot(true)))
		return NULL;
	if (!timer_counts() && !enable_pm_timer())
		return NULL;
	tco_cnt = tco_read(TCO1_CNT);
	tco_rld = tco_read(TCO_RLD);
	return provider;
}

bool
intel_tco_reset_arm(void)
{
	uint16_t count;

	/* Nothing may have touched the timer since its selection. */
	if (tco_base == 0 || tco_read(TCO1_CNT) != tco_cnt ||
	    tco_read(TCO_RLD) != tco_rld)
		return false;
	tco_write_cnt(tco_cnt | TCO1_CNT_TCO_TMR_HLT);
	tco_write(TCO_TMR2,
	    (tco_read(TCO_TMR2) & ~TCO_TMR2_MASK) | TRIAL_TICKS);
	if (!set_no_reboot(false))
		return false;
	/* Old expiry status would shorten the first period. */
	tco_write(TCO1_STS, TCO1_STS_TIMEOUT);
	tco_write(TCO2_STS, TCO2_STS_SECONDS_TO_STS);
	tco_write(TCO2_STS, TCO2_STS_BOOT_STS);
	tco_write_cnt(tco_read(TCO1_CNT) & ~TCO1_CNT_TCO_TMR_HLT);
	tco_write(TCO_RLD, 1);
	count = tco_read(TCO_RLD) & TCO_TMR2_MASK;
	return (tco_read(TCO1_CNT) & TCO1_CNT_TCO_TMR_HLT) == 0 &&
	    !reboot_disabled() &&
	    (tco_read(TCO_TMR2) & TCO_TMR2_MASK) == TRIAL_TICKS &&
	    count > 0 && count <= TRIAL_TICKS;
}
