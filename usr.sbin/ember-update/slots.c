/* SPDX-License-Identifier: BSD-2-Clause */
#include <sys/stat.h>
#include <sys/wait.h>
#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "control.h"
#include "verify.h"

#define CONFIRMATION DATABASE "/confirm.json"

static bool
slot(const char *s)
{
	return eu_equal(s, "A") || eu_equal(s, "B");
}

void
slot_status(struct slots *s)
{
	char *raw = NULL;
	const char *args[] = {BOOT, "status", NULL};
	trusted(BOOT, false);
	if (eu_run(args, &raw, 2048) < 0)
		fail("cannot read boot slot status");
	struct eu_json *d = eu_json_parse(raw, strlen(raw));
	free(raw);
	const struct eu_json *p = eu_get(d, "prepared"), *trial = eu_get(d, "trial"),
			     *next = eu_get(d, "next");
	const char *running = text_field(d, "running"),
		   *confirmed = text_field(d, "confirmed");
	const char *n = eu_string(next);
	if (!eu_fields(d, "running confirmed next trial prepared") || !slot(running) ||
	    !slot(confirmed) || trial->type != EU_BOOL ||
	    (next->type != EU_NULL && (!slot(n) || eu_equal(n, confirmed))) ||
	    (!eu_equal(running, confirmed) && (!trial->integer || n)))
		fail("invalid boot slot status");
	memset(s, 0, sizeof(*s));
	s->running[0] = *running;
	s->confirmed[0] = *confirmed;
	if (n)
		s->next[0] = *n;
	s->trial = trial->integer;
	if (p->type != EU_NULL) {
		if (!eu_fields(p, "slot sha256") || !slot(text_field(p, "slot")) ||
		    !eu_hash(text_field(p, "sha256"), 64))
			fail("invalid prepared slot identity");
		s->prepared[0] = *text_field(p, "slot");
		memcpy(s->digest, text_field(p, "sha256"), 65);
	}
	eu_json_free(d);
	eu_put(ui, "running_slot", eu_text(s->running));
	eu_put(ui, "confirmed_slot", eu_text(s->confirmed));
}

static void
boot_command(const char *op, const char *name)
{
	checkpoint();
	const char *args[] = {BOOT, op, name, NULL};
	if (eu_run(args, NULL, 0) < 0)
		fail("boot loader could not perform slot operation");
}

/*
 * Tell the loader that this boot reached a healthy system.  A pending trial
 * belongs to reconcile(): its confirmation clears the count, and a second
 * health check must not run beside it.
 */
void
slot_healthy(void)
{
	struct slots s;

	slot_status(&s);
	if (!eu_equal(s.running, s.confirmed))
		return;
	trial_health(NULL, 30);
	boot_command("booted", NULL);
}

static char *
boot_id(void)
{
	const char *path = "/var/run/ember-update.boot";
	struct stat st;
	if (lstat(path, &st) < 0 && errno == ENOENT) {
		struct eu_json *v = eu_new(EU_OBJECT);
		unsigned char bytes[16];
		char id[33];
		arc4random_buf(bytes, sizeof(bytes));
		for (size_t i = 0; i < sizeof(bytes); i++)
			snprintf(id + 2 * i, 3, "%02x", bytes[i]);
		eu_put(v, "id", eu_text(id));
		if (eu_save(path, v, 0600) < 0)
			fail("cannot record boot session");
		eu_json_free(v);
	}
	struct eu_json *v = read_record(path, false);
	if (!eu_hash(text_field(v, "id"), 32))
		fail("invalid boot session");
	char *id = strdup(text_field(v, "id"));
	if (!id)
		err(1, "boot session");
	eu_json_free(v);
	return id;
}

static struct eu_json *
identity(const char *name, const char *hash)
{
	struct eu_json *o = eu_new(EU_OBJECT);
	eu_put(o, "slot", eu_text(name));
	eu_put(o, "sha256", eu_text(hash));
	return o;
}

static void
ready(bool reboot)
{
	eu_put(ui, "reboot_required", eu_bool(true));
	report("ready", NULL);
	if (reboot) {
		const char *args[] = {"/sbin/shutdown", "-r", "now", NULL};
		checkpoint();
		if (eu_run(args, NULL, 0) < 0)
			fail("system restart request failed");
	}
}

/* Release the records before the failure handler leaves this operation. */
static _Noreturn void
fail_records(const char *detail, struct eu_json *a, struct eu_json *b)
{
	eu_json_free(a);
	eu_json_free(b);
	fail(detail);
}

/* Every trial must identify the exact plan installed on its running root. */
static void
confirm(const struct slots *s, const struct hardware *h, unsigned int timeout)
{
	char digest[65];
	struct eu_json *i = read_record(INSTALLED, false);
	if (!eu_equal(s->prepared, s->running) || file_sha(INSTALLED, digest) < 0 ||
	    !eu_equal(digest, s->digest))
		fail_records("running trial differs from prepared slot receipt", i, NULL);
	if (eu_equal(text_field(i, "schema"), PLAN)) {
		const struct eu_json *os = eu_get(i, "os_update_sha256");
		struct eu_json *local = read_record(LOCAL, true);
		if (!eu_equal(h->name, text_field(i, "profile")) ||
		    !eu_target_match(h->target, eu_get(i, "target")) ||
		    h->generation != int_field(i, "os_generation") ||
		    !eu_equal(h->commit, text_field(i, "os_commit")) ||
		    (h->custom && !local) || !os ||
		    (os->type != EU_NULL &&
		     (h->custom || h->generation < 1 || file_sha(RECEIPT, digest) < 0 ||
		      !eu_equal(digest, eu_string(os)))))
			fail_records("running OS does not match its signed installation plan",
			    i, local);
		eu_json_free(local);
	} else {
		char localhash[65];
		if (!h->custom || !eu_equal(text_field(i, "schema"), CUSTOM) ||
		    file_sha(LOCAL, localhash) < 0 || !eu_equal(localhash, s->digest))
			fail_records("local kernel trial differs from its receipt", i, NULL);
	}
	eu_json_free(i);
	/* Bind any health failure to this verified receipt on this root. */
	eu_put(ui, "attempt", identity(s->running, s->digest));
	report("trial", NULL);
	const char *watchdog = NULL;
	if (timeout > 30 && s->trial && !eu_equal(s->running, s->confirmed)) {
		watchdog = text_field(h->profile, "watchdog");
		if (!watchdog || !*watchdog ||
		    eu_equal(text_field(h->profile, "reset_provider"), "none"))
			fail("extended trial health check requires a hardware watchdog");
	}
	trial_health(watchdog, watchdog ? timeout : 30);
	/* Keep the verified identity on this root until both markers are durable. */
	struct eu_json *pending = identity(s->running, s->digest);
	if (eu_save(CONFIRMATION, pending, 0600) < 0)
		fail_records("cannot record trial confirmation", pending, NULL);
	eu_json_free(pending);
	boot_command("confirm", s->running);
	struct slots after;
	slot_status(&after);
	if (after.next[0] || !eu_equal(after.confirmed, s->running) ||
	    !eu_equal(after.running, s->running))
		fail("boot loader did not confirm the running trial");
	eu_put(ui, "attempt", eu_new(EU_NULL));
	eu_put(ui, "reboot_required", eu_bool(false));
	if (unlink(CONFIRMATION) < 0 && errno != ENOENT)
		fail("cannot clear trial confirmation");
	struct eu_json *available = eu_new(EU_OBJECT);
	eu_put(available, "os_generation", eu_new(EU_NULL));
	eu_put(available, "packages", eu_new(EU_ARRAY));
	eu_put(ui, "available", available);
	history("confirmed", s->running);
	report("idle", NULL);
}

static void
arm_trial(const struct eu_json *attempt, const char *other)
{
	if (!eu_get(attempt, "health_sha256")) {
		boot_command("arm", other);
		return;
	}
	/* Recheck the new probe and receipt under the boot adapter lock. */
	const char *args[] = {INSTALL, "arm-repaired", other, NULL};
	checkpoint();
	trusted(INSTALL, false);
	if (!eu_hash(text_field(attempt, "health_sha256"), 64) ||
	    eu_run(args, NULL, 0) < 0)
		fail("cannot arm the repaired application trial");
}

bool
reconcile(const struct slots *s, const struct hardware *h, bool reboot, unsigned int timeout)
{
	struct eu_json *unfinished =
	    read_record(CONFIRMATION, true);
	bool retry = unfinished && !s->next[0] &&
		     eu_equal(s->prepared, s->running) &&
		     eu_equal(text_field(unfinished, "slot"), s->running) &&
		     eu_equal(text_field(unfinished, "sha256"), s->digest);
	eu_json_free(unfinished);
	if (!eu_equal(s->running, s->confirmed) || retry) {
		confirm(s, h, timeout);
		return true;
	}
	const char *other = *s->running == 'A' ? "B" : "A";
	struct eu_json *a = read_record(ATTEMPT, true);
	if (!a) {
		if (s->next[0])
			fail("boot loader has an unrecognized pending trial");
		eu_put(ui, "attempt", eu_new(EU_NULL));
		eu_put(ui, "reboot_required", eu_bool(false));
		return false;
	}
	const char *hash = text_field(a, "sha256"), *phase = text_field(a, "phase"),
		   *boot = text_field(a, "boot");
	if (!eu_equal(other, text_field(a, "slot")) ||
	    !eu_equal(h->name, text_field(a, "profile")) || !eu_hash(hash, 64) ||
	    !eu_hash(boot, 32) || int_field(a, "os_generation") < 0 ||
	    !(eu_equal(phase, "prepared") || eu_equal(phase, "armed") ||
	      eu_equal(phase, "failed")))
		fail_records("invalid saved update attempt", a, NULL);
	char *id = boot_id();
	bool same = eu_equal(boot, id);
	free(id);
	if (s->next[0] || (same && eu_equal(phase, "prepared"))) {
		if (!eu_equal(other, s->prepared) || !eu_equal(s->digest, hash) ||
		    eu_equal(phase, "failed"))
			fail_records("pending slot has a different installation plan", a, NULL);
		if (!same) {
			boot_command("cancel", other);
			struct slots after;
			slot_status(&after);
			if (after.next[0] || !eu_equal(after.confirmed, s->running))
				fail_records("boot loader did not cancel the stale trial", a, NULL);
		} else {
			if (!s->next[0]) {
				arm_trial(a, other);
				struct slots after;
				slot_status(&after);
				if (!eu_equal(after.next, other) ||
				    !eu_equal(after.digest, hash))
					fail_records("boot loader did not arm the saved "
					    "attempt", a, NULL);
			}
			eu_put(a, "phase", eu_text("armed"));
			if (eu_save(ATTEMPT, a, 0600) < 0)
				fail_records("cannot store armed attempt", a, NULL);
			eu_put(ui, "attempt", identity(other, hash));
			eu_json_free(a);
			ready(reboot);
			return true;
		}
	}
	if (!eu_equal(phase, "failed")) {
		int64_t failed = int_field(a, "os_generation");
		if (failed > 0) {
			struct eu_json *floor =
			    read_record(DATABASE "/os-bad.json", true);
			if (!floor)
				floor = eu_new(EU_OBJECT);
			if (int_field(floor, "generation") < failed) {
				eu_put(floor, "profile", eu_text(h->name));
				eu_put(floor, "generation", eu_int(failed));
				if (eu_save(DATABASE "/os-bad.json", floor, 0600) < 0)
					fail_records("cannot store rejected OS generation",
					    floor, a);
			}
			eu_json_free(floor);
		}
		eu_put(a, "phase", eu_text("failed"));
		if (eu_save(ATTEMPT, a, 0600) < 0)
			fail_records("cannot store rejected attempt", a, NULL);
		history("rolled-back", other);
	}
	eu_put(ui, "attempt", eu_new(EU_NULL));
	eu_put(ui, "reboot_required", eu_bool(false));
	report("idle", NULL);
	eu_json_free(a);
	return false;
}

/* An operator can repair a local probe after a package trial times out.
 * Read the actual inactive root both before the copy and before arm. */
static void
inspect_health(const char *other, const char *plan, const char *health, bool before)
{
	const char *args[] = {INSTALL, "inspect", other, NULL};
	char *raw = NULL;

	trusted(INSTALL, false);
	if (eu_run(args, &raw, 32768) < 0 || !raw)
		fail("cannot inspect the application trial");
	struct eu_json *slot = eu_json_parse(raw, strlen(raw));
	free(raw);
	const char *probe = text_field(slot, "health_sha256");
	const struct eu_json *error = eu_get(slot, "health_timeout");
	const struct eu_json *previous = eu_get(slot, "previous");
	if (!eu_equal(text_field(slot, "slot"), other) ||
	    !eu_equal(text_field(slot, "state"), "own") ||
	    !eu_equal(text_field(slot, "plan_sha256"), plan) ||
	    !previous || previous->type != EU_BOOL || previous->integer ||
	    !error || error->type != EU_BOOL || !eu_hash(probe, 64))
		fail_records("cannot verify the inactive application trial", slot, NULL);
	if (before && (!error->integer || eu_equal(probe, health) ||
	    int_field(slot, "files_only_there") != 0 ||
	    int_field(slot, "packages_only_there") != 0))
		fail_records("repair needs a timed-out trial, a changed health check "
		    "and no unique files or packages", slot, NULL);
	if (!before && (error->integer || !eu_equal(probe, health)))
		fail_records("prepared slot does not have the tested health check",
		    slot, NULL);
	eu_json_free(slot);
}

void
prepare(const struct slots *s, const char *dir, const char *expected, enum install_kind kind,
	int64_t generation, bool reboot, const struct request *request,
	const char *os_channel)
{
	const char *other = *s->running == 'A' ? "B" : "A";
	struct eu_json *profile = read_record(PROFILE, false);
	struct eu_json *old = read_record(ATTEMPT, true);
	char health[65];
	bool retry = request && request->retry_health;
	if (retry) {
		if (!old || !eu_hash(expected, 64) || !eu_hash(text_field(old, "boot"), 32) ||
		    eu_get(old, "switch_profile") || !request->pin || !request->root ||
		    kind != PLAN_SETS || generation || reboot || os_channel ||
		    consent.automatic || consent.foreign || consent.overwrite_foreign ||
		    !eu_equal(s->running, s->confirmed) || s->trial || s->next[0] ||
		    !eu_equal(other, s->prepared) || !eu_equal(s->digest, expected) ||
		    !eu_equal(text_field(old, "sha256"), expected) ||
		    !eu_equal(text_field(old, "slot"), other) ||
		    !eu_equal(text_field(old, "phase"), "failed") ||
		    !eu_equal(text_field(old, "profile"), text_field(profile, "profile")) ||
		    int_field(old, "os_generation") != 0 ||
		    !eu_equal(text_field(old, "requested_root"), request->root) ||
		    !eu_equal(text_field(old, "requested_pkgname"), request->pin))
			fail_records("application does not match the failed trial", profile, old);
		trusted(HEALTH, false);
		if (file_sha(HEALTH, health) < 0)
			fail_records("cannot read the repaired health check", profile, old);
		inspect_health(other, expected, health, true);
		trial_health(NULL, 30);
	} else if (expected && old && eu_equal(text_field(old, "sha256"), expected)) {
		eu_json_free(old);
		eu_json_free(profile);
		report("idle", NULL);
		return;
	}
	eu_json_free(old);
	trusted(INSTALL, false);
	if (kind == SIGNED_PROFILE)
		trusted(EMBER_LIBEXECDIR "/ember-stage-ffs", false);
	checkpoint();
	report("preparing", NULL);
	const char *method = kind == LOCAL_KERNEL ? "prepare-kernel" :
	    kind == SIGNED_PROFILE ? "prepare-profile" : "prepare";
	const char *args[] = {INSTALL, method, other, dir,
	    retry ? "--retry-health" : consent.overwrite_foreign ? "--overwrite-foreign" : NULL,
	    retry ? health : NULL, NULL};
	if (eu_run(args, NULL, 0) < 0)
		fail_records("installation into the inactive slot failed", profile, NULL);
	struct slots result;
	slot_status(&result);
	if (!eu_equal(result.running, s->running) ||
	    !eu_equal(result.confirmed, s->running) || result.next[0] ||
	    !eu_equal(result.prepared, other) || !eu_hash(result.digest, 64) ||
	    (expected && !eu_equal(expected, result.digest)))
		fail_records("inactive slot readback differs from prepared plan", profile, NULL);
	if (retry)
		inspect_health(other, expected, health, false);
	checkpoint();
	struct eu_json *a = identity(other, result.digest);
	char *id = boot_id();
	eu_put(a, "boot", eu_text(id));
	free(id);
	eu_put(a, "profile", eu_text(text_field(profile, "profile")));
	eu_json_free(profile);
	eu_put(a, "phase", eu_text("prepared"));
	struct eu_json *tried = NULL;
	char tried_path[256];
	if (kind == SIGNED_PROFILE) {
		struct eu_json *plan = read_record(INCOMING "/plan.json", false);
		const char *name = text_field(plan, "profile");
		if (!eu_slug(name) || generation < 1 ||
		    snprintf(tried_path, sizeof(tried_path), DATABASE "/tried-%s.json",
			name) >= (int)sizeof(tried_path))
			fail_records("invalid destination profile", plan, a);
		tried = eu_new(EU_OBJECT);
		eu_put(tried, "profile", eu_text(name));
		eu_put(tried, "generation", eu_int(generation));
		/* The original controller must not reject its own OS on rollback. */
		eu_put(a, "switch_profile", eu_text(name));
		eu_put(a, "switch_generation", eu_int(generation));
		eu_json_free(plan);
		generation = 0;
	}
	eu_put(a, "os_generation", eu_int(generation));
	if (request) {
		eu_put(a, "requested_root", eu_text(request->root));
		eu_put(a, "requested_pkgname", eu_text(request->pin));
	}
	if (retry)
		eu_put(a, "health_sha256", eu_text(health));
	if (eu_save(ATTEMPT, a, 0600) < 0)
		fail_records("cannot record prepared slot", tried, a);
	arm_trial(a, other);
	struct slots after;
	slot_status(&after);
	if (!eu_equal(after.next, other) || !eu_equal(after.running, s->running) ||
	    !eu_equal(after.confirmed, s->running) ||
	    !eu_equal(after.prepared, other) || !eu_equal(after.digest, result.digest))
		fail_records("check firmware state before restarting: arm readback failed",
		    tried, a);
	/* The prepared attempt covers recovery until the trial is durable. */
	if (tried && eu_save(tried_path, tried, 0600) < 0)
		fail_records("slot armed: cannot record profile trial", tried, a);
	eu_json_free(tried);
	eu_put(a, "phase", eu_text("armed"));
	if (eu_save(ATTEMPT, a, 0600) < 0)
		fail_records("slot armed: cannot record armed slot", a, NULL);
	if (os_channel)
		daily_checked(OS_SCHEDULE, os_channel, text_field(a, "profile"),
			      time(NULL));
	eu_json_free(a);
	eu_put(ui, "attempt", identity(other, result.digest));
	/* A probe repair must not change the owner's update hold. */
	if (!retry && unlink(HOLD) < 0 && errno != ENOENT)
		fail("cannot release the update hold");
	history("prepared", other);
	ready(reboot);
}

/*
 * Start the other slot again while it still holds the system that made the
 * running one.  It is a trial like any other: it confirms itself, or the
 * loader returns here.
 */
void
rollback(const struct slots *s, const struct hardware *h)
{
	const char *other = *s->running == 'A' ? "B" : "A";
	const char *inspect[] = {INSTALL, "inspect", other, NULL};
	const char *revert[] = {INSTALL, "revert", other, NULL};
	char *text = NULL;

	if (!eu_equal(s->running, s->confirmed) || s->next[0])
		fail("restart and finish the pending update before a rollback");
	trusted(INSTALL, false);
	if (eu_run(inspect, &text, 32768) < 0 || text == NULL)
		fail("cannot inspect the other slot; nothing is changed");
	struct eu_json *slot = eu_json_parse(text, strlen(text));
	free(text);
	const struct eu_json *previous = slot ? eu_get(slot, "previous") : NULL;
	if (previous == NULL || previous->type != EU_BOOL || !previous->integer)
		fail("the other slot does not hold the previous system");
	bool allowed = rollback_consent(slot, s->running);
	eu_json_free(slot);
	if (!allowed) {
		consent.refused = true;
		return;
	}
	checkpoint();
	if (eu_run(revert, NULL, 0) < 0)
		fail("cannot make the previous system ready");
	struct slots result;
	slot_status(&result);
	if (!eu_equal(result.running, s->running) ||
	    !eu_equal(result.confirmed, s->running) || result.next[0] ||
	    !eu_equal(result.prepared, other) || !eu_hash(result.digest, 64))
		fail("the previous system was not recorded for its trial");
	struct eu_json *a = identity(other, result.digest);
	char *id = boot_id();
	eu_put(a, "boot", eu_text(id));
	free(id);
	eu_put(a, "profile", eu_text(h->name));
	/* A failed rollback rejects no generation. */
	eu_put(a, "os_generation", eu_int(0));
	eu_put(a, "phase", eu_text("prepared"));
	if (eu_save(ATTEMPT, a, 0600) < 0)
		fail_records("cannot record the rollback", a, NULL);
	boot_command("arm", other);
	struct slots after;
	slot_status(&after);
	if (!eu_equal(after.next, other) || !eu_equal(after.running, s->running) ||
	    !eu_equal(after.confirmed, s->running))
		fail_records("check firmware state before restarting: arm readback failed",
		    a, NULL);
	eu_put(a, "phase", eu_text("armed"));
	if (eu_save(ATTEMPT, a, 0600) < 0)
		fail_records("slot armed: cannot record armed slot", a, NULL);
	eu_json_free(a);
	eu_put(ui, "attempt", identity(other, result.digest));
	history("rollback", other);
	ready(false);
}
