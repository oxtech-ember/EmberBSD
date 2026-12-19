/* SPDX-License-Identifier: BSD-2-Clause */
/* Origin: EmberBSD contributors (AI-assisted). */

#ifndef _BOOTX64_TRIAL_RESET_H_
#define _BOOTX64_TRIAL_RESET_H_

/*
 * One hardware watchdog for EFI trial boots.  The provider function returns
 * its name only if the requested name matches and the timer is usable.
 * The arm function runs after ExitBootServices.
 */
const char *amdfch_reset_provider(const char *, size_t);
bool amdfch_reset_arm(void);
const char *intel_tco_reset_provider(const char *, size_t);
bool intel_tco_reset_arm(void);

#endif /* _BOOTX64_TRIAL_RESET_H_ */
