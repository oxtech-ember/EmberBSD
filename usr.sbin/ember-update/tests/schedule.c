/* SPDX-License-Identifier: BSD-2-Clause */
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "control.h"

static struct record {
	const char *path;
	char *data;
	size_t size;
} records[] = {
	{OS_SCHEDULE, NULL, 0},
	{PACKAGE_SCHEDULE, NULL, 0},
	{SHARED_PACKAGE_SCHEDULE, NULL, 0}
};
static unsigned writes;

static struct record *
record(const char *path)
{
	for (size_t i = 0; i < sizeof(records) / sizeof(records[0]); i++)
		if (!strcmp(path, records[i].path))
			return &records[i];
	abort();
}

struct eu_json *
read_record(const char *path, bool optional)
{
	struct record *r = record(path);
	assert(optional);
	return r->data ? eu_json_parse(r->data, r->size) : NULL;
}

int
eu_save(const char *path, const struct eu_json *doc, unsigned mode)
{
	struct record *r = record(path);
	assert(mode == 0600);
	free(r->data);
	r->data = NULL;
	FILE *file = open_memstream(&r->data, &r->size);
	assert(file != NULL);
	assert(eu_emit(file, doc) == 0);
	assert(fclose(file) == 0);
	writes++;
	return 0;
}

void
fail(const char *detail)
{
	fprintf(stderr, "%s\n", detail);
	abort();
}

int64_t
int_field(const struct eu_json *obj, const char *key)
{
	const struct eu_json *value = eu_get(obj, key);
	return value && value->type == EU_INTEGER ? value->integer : -1;
}

const char *
text_field(const struct eu_json *obj, const char *key)
{
	return eu_string(eu_get(obj, key));
}

int
main(void)
{
	time_t now = 100000;
	struct hardware h = {.name = "board", .profile = eu_new(EU_OBJECT)};
	struct policy p = {.channel = "current", .packages = true, .os = true};
	struct checks c = schedule_checks(&p, &h, true, false, now);
	/* The default keeps the combined board pass and hourly package checks. */
	assert(c.os && c.packages && !c.package_schedule);
	/* A failed discovery leaves the next service pass eligible. */
	assert(daily_due(OS_SCHEDULE, "current", "board", now + 30));
	assert(writes == 0);
	daily_checked(OS_SCHEDULE, "current", "board", now);
	c = schedule_checks(&p, &h, true, false, now + 3600);
	assert(!c.os && c.packages && !c.package_schedule);
	assert(!daily_due(OS_SCHEDULE, "current", "board", now + 86399));
	assert(daily_due(OS_SCHEDULE, "current", "board", now + 86400));
	assert(daily_due(OS_SCHEDULE, "current", "board", now + 7 * 86400));
	assert(daily_due(OS_SCHEDULE, "current", "board", now - 1));
	assert(daily_due(OS_SCHEDULE, "stable", "board", now));
	assert(daily_due(OS_SCHEDULE, "current", "other", now));
	assert(writes == 1);
	daily_checked(OS_SCHEDULE, "current", "board", now - 1);
	assert(!daily_due(OS_SCHEDULE, "current", "board", now));

	p.daily_packages = true;
	h.single = true;
	c = schedule_checks(&p, &h, true, false, now);
	assert(!c.os && c.packages && !strcmp(c.package_schedule, PACKAGE_SCHEDULE));
	daily_checked(c.package_schedule, p.channel, h.name, now);
	h.single = false;
	eu_put(h.profile, "shared_data", eu_text("data"));
	h.name = "workstation";
	/* An OS pass never consumes the Store interval, even with no candidate. */
	c = schedule_checks(&p, &h, true, false, now);
	assert(c.os && !c.packages && !c.package_schedule);
	daily_checked(OS_SCHEDULE, p.channel, h.name, now);
	c = schedule_checks(&p, &h, true, false, now + 3600);
	assert(!c.os && c.packages && !strcmp(c.package_schedule, SHARED_PACKAGE_SCHEDULE));
	/* Retry an unsuccessful Store check, then keep its time across restarts. */
	time_t success = now + 3630;
	c = schedule_checks(&p, &h, true, false, success);
	assert(!c.os && c.packages);
	daily_checked(c.package_schedule, p.channel, h.name, success);
	c = schedule_checks(&p, &h, true, false, success + 3600);
	assert(!c.os && !c.packages && !c.package_schedule);
	c = schedule_checks(&p, &h, true, false, now + 86400);
	assert(c.os && !c.packages && !c.package_schedule);
	daily_checked(OS_SCHEDULE, p.channel, h.name, now + 86400);
	c = schedule_checks(&p, &h, true, false, success + 86399);
	assert(!c.os && !c.packages);
	c = schedule_checks(&p, &h, true, false, success + 86400);
	assert(!c.os && c.packages);
	assert(daily_due(SHARED_PACKAGE_SCHEDULE, "stable", h.name, success));
	assert(daily_due(SHARED_PACKAGE_SCHEDULE, p.channel, "other", success));
	assert(daily_due(SHARED_PACKAGE_SCHEDULE, p.channel, h.name, success - 1));
	/* Manual checks and explicit installs must not change either timer. */
	c = schedule_checks(&p, &h, false, false, now + 86400);
	assert(c.os && c.packages && !c.package_schedule);
	p.packages = false;
	c = schedule_checks(&p, &h, false, true, now + 86400);
	assert(!c.os && c.packages && !c.package_schedule);
	c = schedule_checks(&p, &h, true, false, success + 86400);
	assert(!c.os && !c.packages && !c.package_schedule);
	assert(writes == 6);

	/* Without a hardware reset, only a person starts an OS trial. */
	struct hardware bare = {.name = "bare", .profile = eu_new(EU_OBJECT)};
	eu_put(bare.profile, "reset_provider", eu_text("none"));
	p = (struct policy){.channel = "current", .packages = true, .os = true};
	c = schedule_checks(&p, &bare, true, false, now);
	assert(!c.os && c.packages);
	c = schedule_checks(&p, &bare, false, false, now);
	assert(c.os && c.packages);
	eu_json_free(bare.profile);
	eu_json_free(h.profile);
	for (size_t i = 0; i < sizeof(records) / sizeof(records[0]); i++)
		free(records[i].data);
	return 0;
}
