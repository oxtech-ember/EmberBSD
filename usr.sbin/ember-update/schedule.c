/* SPDX-License-Identifier: BSD-2-Clause */
#include <time.h>

#include "control.h"

#define OS_SCHEDULE DATABASE "/os-schedule.json"
#define OS_INTERVAL (24 * 60 * 60)

/* Called with the update lock held. A clock correction starts a new interval. */
bool
os_check_due(const char *channel, const char *profile, time_t now)
{
	struct eu_json *last = read_record(OS_SCHEDULE, true);
	int64_t when = int_field(last, "checked_at");
	bool due = when <= 0 || now < when || now - when >= OS_INTERVAL ||
	    !eu_equal(channel, text_field(last, "channel")) ||
	    !eu_equal(profile, text_field(last, "profile"));

	eu_json_free(last);
	return due;
}

void
os_checked(const char *channel, const char *profile, time_t now)
{
	if (now <= 0)
		fail("cannot time automatic OS check");
	struct eu_json *last = eu_new(EU_OBJECT);
	eu_put(last, "channel", eu_text(channel));
	eu_put(last, "profile", eu_text(profile));
	eu_put(last, "checked_at", eu_int(now));
	if (eu_save(OS_SCHEDULE, last, 0600) < 0)
		fail("cannot save automatic OS check time");
	eu_json_free(last);
}
