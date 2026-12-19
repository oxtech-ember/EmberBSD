/* SPDX-License-Identifier: BSD-2-Clause */
#include <time.h>

#include "control.h"

#define DAILY_INTERVAL (24 * 60 * 60)

/* Called with the update lock held. A clock correction starts a new interval. */
bool
daily_due(const char *path, const char *channel, const char *profile, time_t now)
{
	struct eu_json *last = read_record(path, true);
	int64_t when = int_field(last, "checked_at");
	bool due = when <= 0 || now < when || now - when >= DAILY_INTERVAL ||
	    !eu_equal(channel, text_field(last, "channel")) ||
	    !eu_equal(profile, text_field(last, "profile"));

	eu_json_free(last);
	return due;
}

void
daily_checked(const char *path, const char *channel, const char *profile, time_t now)
{
	if (now <= 0)
		fail("cannot time automatic update check");
	struct eu_json *last = eu_new(EU_OBJECT);
	eu_put(last, "channel", eu_text(channel));
	eu_put(last, "profile", eu_text(profile));
	eu_put(last, "checked_at", eu_int(now));
	if (eu_save(path, last, 0600) < 0)
		fail("cannot save automatic update check time");
	eu_json_free(last);
}

struct checks
schedule_checks(const struct policy *policy, const struct hardware *h,
		bool automatic, bool requested, time_t now)
{
	struct checks checks = {0};
	bool shared = eu_get(h->profile, "shared_data") != NULL;

	/* Only a person can end a failed trial that has no hardware reset. */
	bool unguarded = eu_equal(text_field(h->profile, "reset_provider"), "none");

	checks.os = !requested && !h->single && policy->os && !h->custom &&
	    (!automatic || (!unguarded &&
	    daily_due(OS_SCHEDULE, policy->channel, h->name, now)));
	checks.packages = requested || policy->packages;
	if (!automatic || !checks.packages || !policy->daily_packages)
		return checks;
	/* Workstations check the OS first. Leave the Store due for a later pass. */
	if (shared && checks.os) {
		checks.packages = false;
		return checks;
	}
	const char *path = shared ? SHARED_PACKAGE_SCHEDULE : PACKAGE_SCHEDULE;
	checks.packages = daily_due(path, policy->channel, h->name, now);
	if (checks.packages)
		checks.package_schedule = path;
	return checks;
}
