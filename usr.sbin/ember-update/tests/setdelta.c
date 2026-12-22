/* SPDX-License-Identifier: BSD-2-Clause */
/* Run eu_delta_apply() with a pack file in place of the channel. */
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "setdelta.h"

static const char *pack;
static uint64_t budget = UINT64_MAX;	/* bytes until the "network" fails */
static unsigned requests;

static int
fetch(void *context, uint64_t offset, uint64_t length,
    int (*sink)(void *, const unsigned char *, size_t), void *cookie)
{
	unsigned char block[4099];
	(void)context;
	int fd = open(pack, O_RDONLY);
	if (fd < 0)
		return -1;
	requests++;
	while (length) {
		size_t want = length < sizeof(block) ? (size_t)length : sizeof(block);
		if (want > budget)
			want = (size_t)budget;
		ssize_t n = want ? pread(fd, block, want, (off_t)offset) : -1;
		if (n <= 0 || sink(cookie, block, (size_t)n) < 0)
			break;
		offset += (uint64_t)n;
		length -= (uint64_t)n;
		budget -= (uint64_t)n;
	}
	close(fd);
	return length ? -1 : 0;
}

int
main(int argc, char *argv[])
{
	if (argc < 10) {
		fprintf(stderr, "usage: setdelta INDEX PACK SETSHA SETSIZE ROLE ROOT "
		    "CACHE OUTPUT MODULEDIR [BYTES]\n");
		return 2;
	}
	pack = argv[2];
	if (argc > 10)
		budget = strtoull(argv[10], NULL, 10);
	FILE *f = fopen(argv[1], "rb");
	if (!f || fseek(f, 0, SEEK_END))
		return 2;
	long size = ftell(f);
	unsigned char *index = malloc((size_t)size + 1);
	rewind(f);
	if (!index || fread(index, 1, (size_t)size, f) != (size_t)size)
		return 2;
	fclose(f);
	struct delta_job job = {
		.fetch = fetch,
		.set_sha = argv[3],
		.set_size = strtoull(argv[4], NULL, 10),
		.role = argv[5],
		.root = argv[6],
		.cache = argv[7],
		.output = argv[8],
		.module_directory = argv[9],
	};
	if (getenv("SETDELTA_RESERVE"))
		job.reserve = strtoull(getenv("SETDELTA_RESERVE"), NULL, 10);
	int result = eu_delta_apply(&job, index, (size_t)size);
	printf("result=%d downloaded=%" PRIu64 " cached=%" PRIu64
	    " local=%u patched=%u whole=%u no_space=%d requests=%u\n", result,
	    job.stats.downloaded, job.stats.cached, job.stats.local,
	    job.stats.patched, job.stats.whole, job.stats.no_space, requests);
	free(index);
	return 0;
}
