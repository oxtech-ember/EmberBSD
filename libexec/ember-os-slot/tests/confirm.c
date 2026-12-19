/* SPDX-License-Identifier: BSD-2-Clause */
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <assert.h>
#include <err.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>

static int mock_open(const char *, int, ...);
static int mock_close(int);
static int mock_ioctl(int, unsigned long, ...);
static int mock_stat(const char *, struct stat *);
static _Noreturn void mock_err(int, const char *, ...);

#define main slot_main
#define open mock_open
#define close mock_close
#define ioctl mock_ioctl
#define lstat mock_stat
#define err mock_err
#define errx mock_err
#define eu_json_file mock_json_file
#include "../main.c"
#undef main

#define HASH "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
static jmp_buf failed;
static struct slot disk;
static bool armed, have_record = true, loader_none;
static const char *reset_provider = "fixture-reset";
static int opens, disarms, writes, interrupt_write;

_Noreturn void
mock_err(int code, const char *fmt, ...)
{
	assert(code == 1);
	longjmp(failed, 1);
}

int
mock_open(const char *path, int flags, ...)
{
	assert(strcmp(path, "/dev/watchdog") == 0);
	opens++;
	return 5;
}

int
mock_close(int fd)
{
	assert(fd == 5);
	return 0;
}

int
mock_stat(const char *path, struct stat *st)
{
	assert(strcmp(path, CONFIRMATION) == 0);
	*st = (struct stat){ .st_mode = S_IFREG | 0600, .st_uid = 0 };
	return have_record ? 0 : -1;
}

int
mock_ioctl(int fd, unsigned long request, ...)
{
	va_list ap;
	struct wdog_mode *mode;

	assert(fd == 5);
	va_start(ap, request);
	mode = va_arg(ap, struct wdog_mode *);
	va_end(ap);
	if (request == WDOGIOC_WHICH) {
		if (!armed) {
			errno = ESRCH;
			return -1;
		}
		strcpy(mode->wm_name, "fixture0");
		mode->wm_mode = WDOG_MODE_ETICKLE;
		return 0;
	}
	assert(request == WDOGIOC_SMODE && mode->wm_mode == WDOG_MODE_DISARMED);
	assert(disk.good == 1 && disk.back == 1 && armed);
	armed = false;
	disarms++;
	return 0;
}

struct eu_json *
mock_json_file(const char *path, size_t limit)
{
	static const char json[] = "{\"slot\":\"B\",\"sha256\":\"" HASH "\"}";

	assert(strcmp(path, CONFIRMATION) == 0 && limit == 4096);
	return eu_json_parse(json, sizeof(json) - 1);
}

char *
SHA256_File(const char *path, char *out)
{
	assert(strcmp(path, "/var/db/ember-update/installed.json") == 0);
	return strcpy(out, HASH);
}

const char *
field(const struct eu_json *obj, const char *key)
{
	if (strcmp(key, "reset_provider") == 0)
		return reset_provider;
	assert(strcmp(key, "watchdog") == 0);
	return "fixture0";
}

static unsigned healthy;

void
slot_booted(const struct slot *s)
{
	/* Only a confirmation that wrote both markers clears the count. */
	assert(disk.good == 1 && disk.back == 1);
	/* The trial watchdog is already disarmed. */
	assert(!armed);
	healthy++;
}

int
efi_reset_capable(const char *provider)
{
	assert(strcmp(provider, "none") == 0);
	return loader_none;
}

void
slot_marker(const struct slot *s, const char *name, int dest)
{
	/* A guarded trial writes its markers while the watchdog still runs. */
	assert(dest == 1 && (!s->trial || armed || loader_none ||
	    (disk.good == 1 && disk.back == 1)));
	if (++writes == interrupt_write)
		longjmp(failed, 1);
	if (strcmp(name, "osgood.dat") == 0)
		disk.good = dest;
	else {
		assert(strcmp(name, "osback.dat") == 0 && disk.good == dest);
		disk.back = dest;
	}
}

void slot_layout(struct slot *s) { abort(); }
void slot_lock(void) { abort(); }
void slot_inactive(struct slot *s, int dest) { abort(); }
int slot_id(const char *name) { abort(); }

static void
expect_failure(void)
{
	struct slot s = disk;
	if (setjmp(failed) == 0) {
		confirm(&s, 1);
		assert(false);
	}
}

int
main(void)
{
	disk = (struct slot){
		.trial = 1, .next = -1, .running = 1, .prepared = 1,
		.good = 0, .back = 0, .digest = HASH,
	};
	disk.trial = 0;
	expect_failure(); /* A normal boot cannot promote an unconfirmed root. */
	disk.trial = 1;
	expect_failure(); /* A firmware trial flag without its watchdog. */
	assert(writes == 0 && disarms == 0);

	armed = true;
	interrupt_write = 2;
	expect_failure();
	assert(armed && disk.good == 1 && disk.back == 0 && disarms == 0);

	/* After power loss the loader boots the durable primary marker. */
	armed = false;
	disk.trial = 0;
	have_record = false;
	expect_failure();
	assert(writes == 2 && opens == 2);

	have_record = true;
	struct slot s = disk;
	confirm(&s, 1);
	assert(disk.good == 1 && disk.back == 1 && opens == 2 && disarms == 0);

	disk.trial = 1;
	disk.good = disk.back = 0;
	armed = true;
	s = disk;
	confirm(&s, 1);
	assert(!armed && disk.good == 1 && disk.back == 1 && disarms == 1);

	/* An EFI profile with a watchdog still needs it. */
	disk.efi = 1;
	disk.trial = 1;
	disk.good = disk.back = 0;
	writes = interrupt_write = 0;
	expect_failure();
	assert(writes == 0 && disarms == 1);

	/* "none" confirms only a trial that the loader started as such. */
	reset_provider = "none";
	expect_failure();
	assert(writes == 0 && disk.good == 0);

	loader_none = true;
	int before = opens;
	s = disk;
	confirm(&s, 1);
	assert(disk.good == 1 && disk.back == 1);
	assert(opens == before && disarms == 1 && writes == 2);

	/* A U-Boot profile cannot opt out of its watchdog. */
	disk.efi = 0;
	disk.good = disk.back = 0;
	writes = 0;
	expect_failure();
	assert(writes == 0 && disk.good == 0 && opens == before + 1);
	assert(healthy == 3);
	return 0;
}
