/* SPDX-License-Identifier: BSD-2-Clause */
/* Check who may overwrite the other slot. */
#include <sys/wait.h>

#include <assert.h>
#include <err.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "control.h"

static const char *slot;
static char asked_slot[2], text[8192];
static bool tty;
static jmp_buf on_error;

int
mock_isatty(int fd)
{
	(void)fd;
	return tty;
}
int
mock_run(const char *const argv[], char **output, size_t limit)
{
	assert(eu_equal(argv[0], INSTALL) && eu_equal(argv[1], "inspect"));
	strcpy(asked_slot, argv[2]);
	if (slot == NULL)
		return -1;
	assert(strlen(slot) < limit);
	*output = strdup(slot);
	return 0;
}
const char *
text_field(const struct eu_json *j, const char *key)
{
	return eu_string(eu_get(j, key));
}
void
trusted(const char *name, bool dir)
{
	(void)name;
	(void)dir;
}
void
fail(const char *detail)
{
	(void)detail;
	longjmp(on_error, 1);
}

#define SLOT(state) SERVICE(state, "true")
#define SERVICE(state, service) \
	"{\"slot\":\"B\",\"device\":\"/dev/dk2\",\"label\":\"ota-b\"," \
	"\"state\":\"" state "\",\"service\":" service "," \
	"\"reason\":\"why\",\"size\":4000000000," \
	"\"used\":900000000,\"release\":\"EmberBSD 11.1\"," \
	"\"generation\":7,\"commit\":\"0123456789abcdef\"," \
	"\"packages_only_there\":3,\"files_only_there\":1," \
	"\"examples\":[\"/root/keep.txt\"]}"

/* Run one question.  Keep the messages and the typed answer in files. */
static bool
ask(const char *answer, bool yes, bool foreign, bool automatic)
{
	struct slots s = {.running = "A"};
	static FILE *in, *out;
	int saved_in = dup(STDIN_FILENO), saved_err = dup(STDERR_FILENO);
	bool allowed;
	ssize_t n;

	assert((in = tmpfile()) != NULL && (out = tmpfile()) != NULL);
	assert(write(fileno(in), answer, strlen(answer)) ==
	    (ssize_t)strlen(answer) && lseek(fileno(in), 0, SEEK_SET) == 0);
	assert(dup2(fileno(in), STDIN_FILENO) >= 0 &&
	    dup2(fileno(out), STDERR_FILENO) >= 0);
	/* stdin is unbuffered.  Forget the end of the previous answer. */
	clearerr(stdin);
	consent = (struct consent){.yes = yes, .foreign = foreign,
	    .automatic = automatic, .command = "ember-update apply -y"};
	allowed = slot_consent(&s);
	assert(fflush(stderr) == 0);
	assert(dup2(saved_in, STDIN_FILENO) >= 0 &&
	    dup2(saved_err, STDERR_FILENO) >= 0);
	close(saved_in);
	close(saved_err);
	n = pread(fileno(out), text, sizeof(text) - 1, 0);
	assert(n >= 0);
	text[n] = 0;
	fclose(in);
	fclose(out);
	return allowed;
}

int
main(void)
{
	assert(setvbuf(stdin, NULL, _IONBF, 0) == 0);
	unsetenv("PKEXEC_UID");

	/* Without a terminal and without -y nothing changes. */
	slot = SLOT("own");
	assert(!ask("y\n", false, false, false));
	assert(eu_equal(asked_slot, "B"));
	assert(strstr(text, "Slot B (/dev/dk2, label ota-b, 4000 MB): why."));
	assert(strstr(text, "EmberBSD 11.1, OS generation 7, commit "
	    "0123456789ab, 900 MB in use."));
	assert(strstr(text, "Packages only in this slot: 3."));
	assert(strstr(text, "User files only in this slot: 1\n    /root/keep.txt"));
	assert(strstr(text, "    ember-update apply -y\n"));
	assert(!strstr(text, "[y/N]"));
	assert(ask("", true, false, false) && !consent.overwrite_foreign);

	/* A terminal asks; only yes allows. */
	tty = true;
	assert(ask("y\n", false, false, false) && strstr(text, "[y/N]"));
	assert(ask("yes\n", false, false, false));
	assert(!ask("\n", false, false, false));
	assert(!ask("n\n", false, false, false));
	assert(!ask("", false, false, false));

	/* A foreign system needs its own option, even with -y or a terminal. */
	slot = SLOT("foreign");
	assert(!ask("y\n", false, false, false) && !strstr(text, "[y/N]"));
	assert(strstr(text, "ember-update apply -y --overwrite-foreign\n"));
	assert(!ask("y\n", true, false, false) && !consent.overwrite_foreign);
	assert(ask("y\n", false, true, false) && consent.overwrite_foreign);
	assert(!ask("n\n", false, true, false) && !consent.overwrite_foreign);
	tty = false;
	assert(ask("", true, true, false) && consent.overwrite_foreign);
	assert(!ask("", false, true, false));

	/*
	 * The update service writes only a slot that the program prepared or
	 * that the profile assigns to it, and never a foreign one.
	 */
	assert(!ask("", false, false, true) && text[0] == 0);
	slot = SLOT("own");
	assert(ask("", false, false, true));
	/* A root from an image is ours, but the program did not prepare it. */
	slot = SERVICE("own", "false");
	assert(!ask("", false, false, true));
	assert(strstr(consent.reason, "did not prepare"));
	/* No option of a command line reaches the service. */
	assert(!ask("", true, true, true) && !consent.overwrite_foreign);
	/* The same root asks a user, who can agree. */
	assert(ask("", true, false, false));
	slot = SERVICE("empty", "false");
	assert(!ask("", false, false, true));
	slot = SLOT("empty");
	assert(ask("", false, false, true));
	assert(!ask("", false, false, false));
	/* An inspection without the answer allows nothing. */
	slot = "{\"slot\":\"B\",\"state\":\"own\",\"reason\":\"old\"}";
	assert(!ask("", false, false, true));

	/* The store has authorization from pkexec, not from a terminal. */
	assert(setenv("PKEXEC_UID", "1000", 1) == 0);
	slot = SLOT("own");
	assert(ask("", false, false, false));
	tty = true;
	assert(!ask("n\n", false, false, false));
	tty = false;
	slot = SLOT("foreign");
	assert(!ask("", false, false, false));
	unsetenv("PKEXEC_UID");

	/* A rollback needs -y, the store, or an answer at a terminal. */
	struct eu_json *previous = eu_json_parse(SLOT("own"), strlen(SLOT("own")));
	consent = (struct consent){.command = "ember-update rollback -y"};
	assert(!rollback_consent(previous, "A"));
	consent.yes = true;
	assert(rollback_consent(previous, "A"));
	eu_json_free(previous);

	/* After a rollback the service waits; a user does not. */
	slot = SLOT("own");
	assert(close(open(HOLD, O_CREAT | O_WRONLY, 0600)) == 0);
	assert(!ask("", false, false, true));
	assert(strstr(consent.reason, "held after a rollback"));
	assert(ask("", true, false, false));
	assert(unlink(HOLD) == 0);
	assert(ask("", false, false, true));

	/* A release without an OS for the profile writes no slot. */
	static const char machine[] = "{\"arch\":\"aarch64\","
	    "\"triplet\":\"aarch64--netbsd\",\"abi\":\"netbsd-11\","
	    "\"runtime\":\"libc++\"}";
	struct eu_json *target = eu_json_parse(machine, strlen(machine));
	struct artifact set = {.id = "os-update-board", .kind = "os-set",
	    .target = target};
	struct release release = {.items = &set, .count = 1};

	consent = (struct consent){.yes = true, .foreign = true,
	    .automatic = true};
	assert(target != NULL && profile_consent(&release, "board", target));
	assert(!profile_consent(&release, "board-trial", target));
	assert(strstr(consent.reason, "no OS for profile board-trial;"));
	set.kind = "package";
	assert(!profile_consent(&release, "board", target));
	release.count = 0;
	assert(!profile_consent(&release, "board", target));
	eu_json_free(target);

	/* No inspection means no consent. */
	slot = NULL;
	if (setjmp(on_error) == 0) {
		ask("", true, true, false);
		errx(1, "an uninspected slot was accepted");
	}
	return 0;
}
