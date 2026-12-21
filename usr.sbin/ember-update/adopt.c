/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Move a single-root EFI system to A/B slots from a signed OS update.
 *
 * The controller verifies the channel, the OS descriptor and the set
 * archives as for any update.  The installer then writes slot B and the
 * boot records.  The installed profile may not exist yet, so the profile
 * comes from the command line.
 */
#include <err.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "control.h"

#define STAGED_PROFILE INCOMING "/profile.json"

/* Run from release_cycle() after the sets are staged and the plan is saved. */
void
adopt_install(const struct hardware *h)
{
	const char *args[32];
	size_t n = 0;
	const struct adoption *a = h->adopt;
	const struct eu_json *slots = eu_get(h->profile, "slots");

	if (a->count + 5 > sizeof(args) / sizeof(args[0]))
		fail("too many adoption options");
	/* The installer reads the installed form of the profile. */
	if (eu_save(STAGED_PROFILE, slots ? slots : h->profile, 0644) < 0)
		fail("cannot save the adoption profile");
	trusted(INSTALL, false);
	checkpoint();
	args[n++] = INSTALL;
	args[n++] = "adopt";
	for (size_t i = 0; i < a->count; i++)
		args[n++] = a->options[i];
	args[n++] = INCOMING;
	args[n++] = STAGED_PROFILE;
	args[n] = NULL;
	if (eu_run(args, NULL, 0) < 0)
		fail("installation into the new slot failed");
	/* The installer also returns success after validation alone. */
	if (a->check_only) {
		report("available", NULL);
		return;
	}
	eu_put(ui, "reboot_required", eu_bool(true));
	history("prepared", "B");
	report("ready", NULL);
}

void
adopt_cycle(const struct policy *policy, const struct adoption *a)
{
	struct hardware h;
	struct slots s;
	struct eu_json *outer;
	const struct eu_json *slots;

	memset(&h, 0, sizeof(h));
	memset(&s, 0, sizeof(s));
	outer = read_record(a->profile, false);
	slots = eu_get(outer, "slots");
	h.profile = (struct eu_json *)(uintptr_t)(slots ? slots : outer);
	h.name = text_field(h.profile, "profile");
	h.target = eu_get(h.profile, "target");
	h.adopt = a;
	if (!kernel_mode(h.profile) || !eu_equal(kernel_mode(h.profile), "slots") ||
	    !eu_equal(text_field(h.profile, "adapter"), "efiboot"))
		fail("adoption needs an efiboot profile with two root slots");
	eu_put(ui, "running_slot", eu_new(EU_NULL));
	eu_put(ui, "confirmed_slot", eu_new(EU_NULL));
	eu_put(ui, "attempt", eu_new(EU_NULL));
	eu_put(ui, "os_hold", eu_new(EU_NULL));
	/* No trial exists yet: the loader has no record of this system. */
	eu_put(ui, "reboot_required", eu_bool(false));
	release_cycle(&s, &h, policy, true, false, false, NULL);
	eu_json_free(outer);
}
