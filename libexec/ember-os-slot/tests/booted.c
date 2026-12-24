/* SPDX-License-Identifier: BSD-2-Clause */
/* Clear the boot attempt count in a temporary marker directory. */
#include <sys/stat.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../layout.c"

static char dir[] = "/tmp/ember-booted.XXXXXX";
static char path[sizeof(dir) + 16];

static void
put(const char *value)
{
	FILE *f = fopen(path, "w");

	assert(f != NULL && fputs(value, f) >= 0 && fclose(f) == 0);
}

static void
expect(const char *value)
{
	char data[8];
	FILE *f = fopen(path, "r");
	size_t n;

	assert(f != NULL);
	n = fread(data, 1, sizeof(data), f);
	assert(fclose(f) == 0);
	assert(n == strlen(value) && memcmp(data, value, n) == 0);
}

static void
booted(const char *profile)
{
	struct slot s;

	memset(&s, 0, sizeof(s));
	s.efi = 1;
	s.markers = dir;
	s.profile = eu_json_parse(profile, strlen(profile));
	assert(s.profile != NULL);
	slot_booted(&s);
	eu_json_free(s.profile);
}

int
main(void)
{
	assert(mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/attempts.dat", dir);

	/* An installation without the file has no boot limit. */
	booted("{\"recovery\":\"spare\"}");
	assert(access(path, F_OK) == -1);

	put("3");
	booted("{}");
	expect("3");
	booted("{\"recovery\":\"spare\"}");
	expect("0");

	/* echo writes a newline. */
	put("3\n");
	booted("{\"recovery\":\"spare\"}");
	expect("0");

	/* A vendor GPT gives a U-Boot slot the NTFS type. */
	struct slot kind;
	memset(&kind, 0, sizeof(kind));
	assert(slot_type(&kind, DKW_PTYPE_FFS));
	assert(slot_type(&kind, DKW_PTYPE_NTFS));
	assert(!slot_type(&kind, DKW_PTYPE_FAT));
	kind.efi = 1;
	assert(slot_type(&kind, DKW_PTYPE_FFS));
	assert(!slot_type(&kind, DKW_PTYPE_NTFS));

	assert(unlink(path) == 0 && rmdir(dir) == 0);
	puts("boot attempt count ok");
	return 0;
}
