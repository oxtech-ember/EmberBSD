/* SPDX-License-Identifier: BSD-2-Clause */
/* Origin: EmberBSD contributors (AI-assisted). */
/* Select the EFI trial watchdog that the reset-provider file names. */

#include "../efiboot.h"
#include <stand/efiboot/efislot.h>
#include <x86/bootinfo.h>

#include "trial_reset.h"

static const struct trial_reset {
	const char *(*provider)(const char *, size_t);
	bool (*arm)(void);
	uint32_t btinfo;
} trial_resets[] = {
	{ amdfch_reset_provider, amdfch_reset_arm, BTINFO_EMBER_WDOG_FCH },
	{ intel_tco_reset_provider, intel_tco_reset_arm,
	    BTINFO_EMBER_WDOG_TCO },
};

static const struct trial_reset *selected;

const char *
efi_md_trial_reset_provider(const char *requested, size_t len)
{

	selected = NULL;
	for (size_t i = 0; i < __arraycount(trial_resets); i++) {
		const char *name = trial_resets[i].provider(requested, len);

		if (name != NULL) {
			selected = &trial_resets[i];
			return name;
		}
	}
	return NULL;
}

bool
efi_md_trial_reset_arm(void)
{

	return selected != NULL && selected->arm();
}

uint32_t
efi_md_trial_reset_btinfo(void)
{

	return selected != NULL ? selected->btinfo : 0;
}
