/* SPDX-License-Identifier: BSD-2-Clause */
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "control.h"

static char *saved;
static size_t size;
static unsigned writes;

struct eu_json *
read_record(const char *path, bool optional)
{
	assert(strcmp(path, DATABASE "/os-schedule.json") == 0 && optional);
	return saved ? eu_json_parse(saved, size) : NULL;
}

int
eu_save(const char *path, const struct eu_json *doc, unsigned mode)
{
	assert(strcmp(path, DATABASE "/os-schedule.json") == 0 && mode == 0600);
	free(saved);
	saved = NULL;
	FILE *file = open_memstream(&saved, &size);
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
	assert(os_check_due("current", "board", now));
	/* A failed discovery leaves the next service pass eligible. */
	assert(os_check_due("current", "board", now + 30));
	assert(writes == 0);
	os_checked("current", "board", now);
	assert(!os_check_due("current", "board", now + 3600));
	assert(!os_check_due("current", "board", now + 86399));
	assert(os_check_due("current", "board", now + 86400));
	assert(os_check_due("current", "board", now + 7 * 86400));
	assert(os_check_due("current", "board", now - 1));
	assert(os_check_due("stable", "board", now));
	assert(os_check_due("current", "other", now));
	assert(writes == 1);
	os_checked("current", "board", now - 1);
	assert(!os_check_due("current", "board", now));
	assert(writes == 2);
	free(saved);
	return 0;
}
