/* SPDX-License-Identifier: BSD-2-Clause */
#include <sys/types.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wdog.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <sha2.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "slot.h"

#define CONFIRMATION "/var/db/ember-update/confirm.json"

static const char *
name(int i)
{
	return i < 0 ? "null" : (i == 0 ? "\"A\"" : "\"B\"");
}

/* ember-update writes this record after verifying the plan and health. */
static void
check_confirmation(const struct slot *s, int dest)
{
	struct stat st;
	struct eu_json *record;
	const char *saved_slot, *saved_hash;
	char slot[2] = { 'A' + dest, 0 };

	if (lstat(CONFIRMATION, &st) < 0 || !S_ISREG(st.st_mode) ||
	    st.st_uid != 0 || (st.st_mode & 022))
		errx(1, "missing verified confirmation record");
	record = eu_json_file(CONFIRMATION, 4096);
	saved_slot = eu_string(eu_get(record, "slot"));
	saved_hash = eu_string(eu_get(record, "sha256"));
	if (!saved_slot || !saved_hash || strcmp(slot, saved_slot) ||
	    strcmp(s->digest, saved_hash))
		errx(1, "confirmation record differs from the prepared slot");
	eu_json_free(record);
}

/* The profile accepts trials that only a manual restart can end. */
static bool
unguarded(const struct slot *s)
{
	return s->efi && !strcmp(field(s->profile, "reset_provider"), "none");
}

static void
confirm(struct slot *s, int dest)
{
	struct wdog_mode mode;
	char sha[SHA256_DIGEST_STRING_LENGTH];
	int fd = -1;
	bool armed = false;

	if (s->next >= 0 || s->running != dest || s->prepared != dest ||
	    (!s->trial && s->good != dest) ||
	    SHA256_File("/var/db/ember-update/installed.json", sha) == NULL ||
	    strcmp(sha, s->digest))
		errx(1, "expected the prepared slot on the selected root");
	check_confirmation(s, dest);

	if (s->trial && unguarded(s)) {
		/* No timer runs only if the loader made the same choice. */
		if (!efi_reset_capable("none"))
			errx(1, "loader did not start an unguarded trial");
	} else if (s->trial) {
		fd = open("/dev/watchdog", O_RDWR | O_CLOEXEC);
		if (fd < 0)
			err(1, "open trial watchdog");
		if (ioctl(fd, WDOGIOC_WHICH, &mode) == 0) {
			if (strcmp(mode.wm_name, field(s->profile, "watchdog")) ||
			    (mode.wm_mode & WDOG_MODE_MASK) != WDOG_MODE_ETICKLE)
				errx(1, "trial watchdog is unavailable");
			armed = true;
		} else if (errno != ESRCH || s->good != dest || s->back != dest) {
			errx(1, "trial watchdog is unavailable");
		}
	}

	/* Synchronize both records again if an earlier write failed mid-commit. */
	slot_marker(s, "osgood.dat", dest);
	slot_marker(s, "osback.dat", dest);
	if (armed) {
		mode.wm_mode = WDOG_MODE_DISARMED;
		if (ioctl(fd, WDOGIOC_SMODE, &mode) < 0)
			err(1, "disarm trial watchdog");
	}
	if (fd >= 0)
		close(fd);
	/* Last: a failed write must not leave the trial watchdog armed. */
	slot_booted(s);
}

int
main(int argc, char **argv)
{
	struct slot s;
	int dest, confirmed;

	if (argc < 2 || argc > 3)
		errx(1, "usage: ember-os-slot status|booted | arm|cancel|confirm A|B");
	if (argc == 2 && !strcmp(argv[1], "booted")) {
		if (geteuid() != 0)
			errx(1, "slot changes require root");
		/*
		 * No slot lock: it would make a concurrent confirmation fail.
		 * This writes only the counter, always with the same value.
		 */
		slot_layout(&s);
		/* An unconfirmed trial leaves the count to the confirmation. */
		if (s.running == (s.good >= 0 ? s.good : s.back))
			slot_booted(&s);
		return 0;
	}
	if (argc == 3) {
		if (geteuid() != 0)
			errx(1, "slot changes require root");
		slot_lock();
	}
	slot_layout(&s);
	confirmed = s.good >= 0 ? s.good : s.back;
	if (argc == 2 && !strcmp(argv[1], "status")) {
		printf("{\"running\":%s,\"confirmed\":%s,\"next\":%s,\"trial\":%s,\"prepared\":",
		    name(s.running), name(confirmed), name(s.next), s.trial ? "true" : "false");
		if (s.prepared < 0)
			puts("null}");
		else
			printf("{\"slot\":%s,\"sha256\":\"%s\"}}\n", name(s.prepared), s.digest);
		return 0;
	}
	if (getuid() != 0 || argc != 3)
		errx(1, "slot changes require root and a destination");
	dest = slot_id(argv[2]);
	if (!strcmp(argv[1], "arm")) {
		slot_inactive(&s, dest);
		if (s.prepared != dest || s.good != confirmed || s.back != confirmed)
			errx(1, "incomplete slot preparation");
		slot_marker(&s, "osnext.dat", dest);
	} else if (!strcmp(argv[1], "cancel")) {
		if (s.running != confirmed || s.running == dest || s.next != dest)
			errx(1, "expected a pending trial on the confirmed root");
		slot_marker(&s, "osnext.dat", -1);
	} else if (!strcmp(argv[1], "confirm"))
		confirm(&s, dest);
	else
		errx(1, "unknown boot operation");
	return 0;
}
