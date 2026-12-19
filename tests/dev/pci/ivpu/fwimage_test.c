/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Copyright (c) 2026 EmberBSD contributors.
 *
 * Host test of the firmware image checks.  It needs no NPU and no EmberBSD:
 *
 *	cc -Wall -Wextra -idirafter sys -I sys/dev/pci/ivpu \
 *	    tests/dev/pci/ivpu/fwimage_test.c sys/dev/pci/ivpu/ivpu_fwimage.c
 *	./a.out [vpu_37xx_v1.bin]
 *
 * With a firmware file, the test also parses that file and prints it.
 */

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ivpu_fwimage.h"

#define RUNTIME		0x84800000ULL
#define LOAD		(RUNTIME + 0x2000)
#define ENTRY		(LOAD + 0x1000)
#define IMAGE_SIZE	0x2000
#define FILE_SIZE	(IVPU_FW_IMAGE_OFFSET + IMAGE_SIZE)

static unsigned failures, checks;
static uint8_t file[FILE_SIZE];

static void
make_header(struct vpu_firmware_header *h)
{

	memset(h, 0, sizeof(*h));
	h->header_version = VPU_FW_HEADER_VERSION;
	h->image_load_address = LOAD;
	h->image_size = IMAGE_SIZE;
	h->entry_point = ENTRY;
	h->boot_params_load_address = RUNTIME;
	h->api_version[0] = (3u << 16) | 39;
	h->api_version[4] = (3u << 16) | 43;
	h->runtime_size = 4 * 1024 * 1024;
	h->shave_nn_fw_size = 8192;
	h->preemption_buffer_1_size = 65536;
	h->preemption_buffer_2_size = 262144;
}

static void
expect(const char *name, const struct vpu_firmware_header *h, size_t size,
    const char *want)
{
	struct ivpu_fwimage fw;
	const char *got;

	checks++;
	memset(file, 0, sizeof(file));
	memcpy(file, h, sizeof(*h));
	got = ivpu_fwimage_parse(file, size, &fw);
	if ((got == NULL) != (want == NULL) ||
	    (got != NULL && strcmp(got, want) != 0)) {
		failures++;
		printf("FAIL %s: got \"%s\", want \"%s\"\n", name,
		    got ? got : "ok", want ? want : "ok");
	}
}

#define BAD(name, reason, change) do {					\
	struct vpu_firmware_header h_;					\
	make_header(&h_);						\
	change;								\
	expect(name, &h_, FILE_SIZE, reason);				\
} while (0)

static void
test_synthetic(void)
{
	struct vpu_firmware_header h;
	struct ivpu_fwimage fw;

	make_header(&h);
	expect("good", &h, FILE_SIZE, NULL);
	checks++;
	if (ivpu_fwimage_parse(file, FILE_SIZE, &fw) != NULL ||
	    fw.runtime_addr != RUNTIME || fw.image_load_offset != 0x2000 ||
	    fw.entry_point != ENTRY || fw.primary_preempt_size != 65536 ||
	    fw.secondary_preempt_size != 262144 ||
	    fw.jsm_api != ((3u << 16) | 43)) {
		failures++;
		printf("FAIL fields\n");
	}

	expect("empty", &h, 0, "file too short");
	expect("header only", &h, IVPU_FW_IMAGE_OFFSET, "file too short");
	expect("truncated", &h, FILE_SIZE - 1, "image is larger than the file");

	BAD("header version", "unknown header version", h_.header_version = 2);
	BAD("runtime low", "bad runtime address",
	    h_.boot_params_load_address = 0x1000);
	BAD("runtime high", "bad runtime address",
	    h_.boot_params_load_address = IVPU_FW_RUNTIME_END);
	BAD("runtime unaligned", "bad runtime address",
	    h_.boot_params_load_address = RUNTIME + 8);
	BAD("runtime small", "bad runtime size", h_.runtime_size = 4096);
	BAD("runtime large", "bad runtime size",
	    h_.runtime_size = 0x40000000);
	BAD("runtime odd", "bad runtime size", h_.runtime_size += 1);
	BAD("no image", "image is larger than the file", h_.image_size = 0);
	BAD("huge image", "image is larger than the file",
	    h_.image_size = 0xffffffffu);
	BAD("load over boot params",
	    "image load address outside the runtime area",
	    h_.image_load_address = RUNTIME);
	BAD("load past runtime",
	    "image load address outside the runtime area",
	    h_.image_load_address = RUNTIME + 4 * 1024 * 1024 - 4096);
	BAD("load wraps", "image load address outside the runtime area",
	    h_.image_load_address = ~0ULL - 4095);
	BAD("entry before", "entry point outside the image",
	    h_.entry_point = LOAD - 4);
	BAD("entry after", "entry point outside the image",
	    h_.entry_point = LOAD + IMAGE_SIZE);
	BAD("shave", "SHAVE area too large",
	    h_.shave_nn_fw_size = 3 * 1024 * 1024);
	BAD("boot major", "unsupported boot API major version",
	    h_.api_version[0] = 4u << 16);
	BAD("job major", "unsupported job queue API version",
	    h_.api_version[4] = 4u << 16);
	BAD("job too old", "unsupported job queue API version",
	    h_.api_version[4] = (3u << 16) | 23);
	BAD("preempt", "preemption buffer too large",
	    h_.preemption_buffer_2_max_size = 0x8000000);
}

/* Random headers must never be accepted with a range outside the file. */
static void
test_random(void)
{
	struct vpu_firmware_header h;
	struct ivpu_fwimage fw;
	uint8_t *p = (uint8_t *)&h;
	unsigned i, j;

	srand(1);
	for (i = 0; i < 200000; i++) {
		make_header(&h);
		for (j = 0; j < 1 + (unsigned)rand() % 4; j++)
			p[(unsigned)rand() % sizeof(h)] = (uint8_t)rand();
		memcpy(file, &h, sizeof(h));
		if (ivpu_fwimage_parse(file, FILE_SIZE, &fw) != NULL)
			continue;
		checks++;
		if (fw.image_size > FILE_SIZE - IVPU_FW_IMAGE_OFFSET ||
		    fw.image_load_offset + fw.image_size > fw.runtime_size ||
		    fw.image_load_offset < sizeof(struct vpu_boot_params) ||
		    fw.entry_point < fw.runtime_addr ||
		    fw.entry_point >= fw.runtime_addr + fw.runtime_size) {
			failures++;
			printf("FAIL random case %u\n", i);
			return;
		}
	}
}

static void
print_file(const char *path)
{
	struct ivpu_fwimage fw;
	const char *why;
	FILE *f;
	void *data;
	long size;

	checks++;
	f = fopen(path, "rb");
	if (f == NULL || fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) <= 0 ||
	    fseek(f, 0, SEEK_SET) != 0 || (data = malloc(size)) == NULL ||
	    fread(data, 1, size, f) != (size_t)size) {
		perror(path);
		exit(1);
	}
	fclose(f);
	why = ivpu_fwimage_parse(data, size, &fw);
	if (why != NULL) {
		failures++;
		printf("FAIL %s: %s\n", path, why);
	} else {
		printf("%s\n runtime %#llx size %#llx, image at +%#llx "
		    "size %#llx, entry %#llx\n boot API %u.%u, job API %u.%u, "
		    "preemption %u + %u\n", fw.version,
		    (unsigned long long)fw.runtime_addr,
		    (unsigned long long)fw.runtime_size,
		    (unsigned long long)fw.image_load_offset,
		    (unsigned long long)fw.image_size,
		    (unsigned long long)fw.entry_point,
		    fw.boot_api >> 16, fw.boot_api & 0xffff,
		    fw.jsm_api >> 16, fw.jsm_api & 0xffff,
		    fw.primary_preempt_size, fw.secondary_preempt_size);
	}
	free(data);
}

int
main(int argc, char **argv)
{

	test_synthetic();
	test_random();
	if (argc > 1)
		print_file(argv[1]);
	printf("%s: %u checks, %u failures\n",
	    failures == 0 ? "PASS" : "FAIL", checks, failures);
	return failures != 0;
}
