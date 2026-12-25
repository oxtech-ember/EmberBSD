/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Ask before the other slot is overwritten.
 *
 * Each slot update copies the running system over the other slot.  The user
 * must see what is there and agree.  The update service acts for the owner who
 * enabled it, but only on a slot that the program prepared earlier or that the
 * profile assigns to it.
 */
#include <sys/param.h>

#include <err.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#include "control.h"

struct consent consent;

static uint64_t
number(const struct eu_json *j, const char *key)
{
	const struct eu_json *v = eu_get(j, key);

	return v != NULL && v->type == EU_INTEGER && v->integer > 0 ?
	    (uint64_t)v->integer : 0;
}

static void
describe(FILE *f, const struct eu_json *slot)
{
	const char *release = text_field(slot, "release");
	const char *commit = text_field(slot, "commit");

	fprintf(f, "Slot %s (%s, label %s, %" PRIu64 " MB): %s.\n",
	    text_field(slot, "slot"), text_field(slot, "device"),
	    text_field(slot, "label"), number(slot, "size") / 1000000,
	    text_field(slot, "reason"));
	if (eu_equal(text_field(slot, "state"), "empty"))
		return;
	if (release != NULL && *release)
		fprintf(f, "  %s", release);
	else
		fprintf(f, "  Unknown release");
	if (number(slot, "generation"))
		fprintf(f, ", OS generation %" PRIu64, number(slot, "generation"));
	if (commit != NULL && *commit)
		fprintf(f, ", commit %.12s", commit);
	fprintf(f, ", %" PRIu64 " MB in use.\n", number(slot, "used") / 1000000);
	if (number(slot, "packages_only_there"))
		fprintf(f, "  Packages only in this slot: %" PRIu64 ".\n",
		    number(slot, "packages_only_there"));
	if (number(slot, "files_only_there")) {
		fprintf(f, "  User files only in this slot: %" PRIu64 "\n",
		    number(slot, "files_only_there"));
		const struct eu_json *names = eu_get(slot, "examples");
		for (const struct eu_json *n = names ? names->child : NULL; n;
		     n = n->next)
			fprintf(f, "    %s\n", eu_string(n));
	}
}

static bool
asked(const char *slot)
{
	char answer[8];

	fprintf(stderr, "Overwrite slot %s? [y/N] ", slot);
	if (fflush(stderr) || fgets(answer, sizeof(answer), stdin) == NULL)
		return false;
	answer[strcspn(answer, "\r\n")] = 0;
	return !strcasecmp(answer, "y") || !strcasecmp(answer, "yes");
}

/*
 * True allows the installer to overwrite the other slot.  A refusal prints
 * what is there and the command that allows it, and changes nothing.
 */
/*
 * Start the previous system.  Nothing is lost, but the computer changes what
 * it runs, so a user must agree.
 */
bool
rollback_consent(const struct eu_json *slot, const char *running)
{
	const char *name = text_field(slot, "slot");
	time_t when = (time_t)number(slot, "date");
	struct tm tm;
	char date[16];
	bool allowed;

	describe(stderr, slot);
	if (!when || localtime_r(&when, &tm) == NULL ||
	    !strftime(date, sizeof(date), "%Y-%m-%d", &tm))
		strlcpy(date, "that time", sizeof(date));
	fprintf(stderr,
	    "The computer restarts into slot %s as a trial.  If its health "
	    "check fails, slot %s returns.\n"
	    "That system has its own /etc, /var and programs; it was installed "
	    "on %s.\n"
	    "Changes made since the update stay in slot %s until an update "
	    "writes it.  'ember-update rollback' on the previous system "
	    "returns to them, if that system has the command.\n",
	    name, running, date, running);
	allowed = consent.yes ||
	    (getenv("PKEXEC_UID") != NULL && !isatty(STDIN_FILENO));
	if (!allowed && isatty(STDIN_FILENO) && isatty(STDERR_FILENO)) {
		char answer[8];

		fprintf(stderr, "Roll back to slot %s? [y/N] ", name);
		if (fflush(stderr) == 0 &&
		    fgets(answer, sizeof(answer), stdin) != NULL) {
			answer[strcspn(answer, "\r\n")] = 0;
			allowed = !strcasecmp(answer, "y") ||
			    !strcasecmp(answer, "yes");
		}
	}
	if (!allowed)
		fprintf(stderr, "Nothing is changed.  To roll back, run:\n"
		    "    %s\n", consent.command);
	return allowed;
}

/*
 * A slot update writes a whole system.  A release without an OS for the
 * profile does not support the device, also for packages alone.
 */
bool
profile_consent(const struct release *release, const char *profile,
    const struct eu_json *target)
{
	static char why[256];
	const struct artifact *a = NULL;
	char id[256];

	if (snprintf(id, sizeof(id), "os-update-%s", profile) < (int)sizeof(id))
		a = eu_artifact(release, id);
	if (a != NULL && eu_equal(a->kind, "os-set") &&
	    eu_target_match(target, a->target))
		return true;
	(void)snprintf(why, sizeof(why), "the release has no OS for profile "
	    "%s; the other slot is not changed", profile);
	consent.reason = why;
	if (consent.automatic)
		syslog(LOG_WARNING, "%s", why);
	else
		fprintf(stderr, "Nothing is changed: %s.\n", why);
	return false;
}

bool
slot_consent(const struct slots *s)
{
	const char *other = *s->running == 'A' ? "B" : "A";
	const char *args[] = {INSTALL, "inspect", other, NULL};
	char *text = NULL;

	if (consent.automatic && access(HOLD, F_OK) == 0) {
		consent.reason = "updates are held after a rollback; run "
		    "'ember-update apply'";
		syslog(LOG_WARNING, "%s", consent.reason);
		return false;
	}
	trusted(INSTALL, false);
	if (eu_run(args, &text, 32768) < 0 || text == NULL)
		fail("cannot inspect the other slot; it stays unchanged");
	struct eu_json *slot = eu_json_parse(text, strlen(text));
	free(text);
	const char *state = slot ? text_field(slot, "state") : NULL;
	if (state == NULL)
		fail("cannot read the inspection of the other slot");
	bool foreign = !eu_equal(state, "own") && !eu_equal(state, "empty");
	bool allowed;
	/*
	 * The application store runs this command through pkexec without a
	 * terminal, after an administrator authorized it.
	 */
	bool yes = consent.yes ||
	    (getenv("PKEXEC_UID") != NULL && !isatty(STDIN_FILENO));
	consent.reason = "the other slot is not changed";
	if (consent.automatic) {
		const struct eu_json *v = eu_get(slot, "service");
		allowed = !foreign && v != NULL && v->type == EU_BOOL &&
		    v->integer != 0;
		syslog(allowed ? LOG_NOTICE : LOG_WARNING, "slot %s: %s; %s",
		    other, text_field(slot, "reason"), allowed ?
		    "the update service overwrites it" :
		    "the update service does not write it; run "
		    "'ember-update apply', or name the slot in service_slots");
		if (!allowed)
			consent.reason = "the update service did not prepare "
			    "the other slot; run 'ember-update apply'";
	} else {
		describe(stderr, slot);
		fprintf(stderr,
		    "This command copies the running system to slot %s and "
		    "changes the copy.\nAll data in slot %s is lost.\n",
		    other, other);
		if (foreign && !consent.foreign)
			allowed = false;
		else if (yes)
			allowed = true;
		else
			allowed = isatty(STDIN_FILENO) &&
			    isatty(STDERR_FILENO) && asked(other);
		if (!allowed)
			fprintf(stderr, "Slot %s is not changed. To allow it, "
			    "run:\n    %s%s\n", other, consent.command,
			    foreign && !consent.foreign ?
			    " --overwrite-foreign" : "");
	}
	/* The installer refuses a foreign slot without the same option. */
	consent.overwrite_foreign = allowed && foreign;
	eu_json_free(slot);
	return allowed;
}
