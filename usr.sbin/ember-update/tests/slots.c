/* SPDX-License-Identifier: BSD-2-Clause */
/* Exercise the controller with firmware that keeps the T flag until restart. */
#include <sys/stat.h>
#include <assert.h>
#include <err.h>
#include <errno.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "control.h"
#include "transition.h"

static int trials;

#define HASH "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define BAD "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
#define BOOTID "0123456789abcdef0123456789abcdef"
#define COMMIT "0123456789012345678901234567890123456789"
#define TARGET                                                                         \
	"{\"arch\":\"aarch64\",\"triplet\":\"aarch64--netbsd\",\"runtime\":\"libc++"   \
	"\",\"abi\":\"netbsd-11\"}"

static const char *status, *after, *attempt, *boot = BOOTID, *hash = HASH;
static const char *installed =
    "{\"schema\":\"" PLAN
    "\",\"os_generation\":5,\"profile\":\"board\",\"target\":" TARGET
    ",\"os_commit\":\"" COMMIT "\",\"os_update_sha256\":\"" HASH "\"}";
static char *confirmation, *recorded, *schedule;
static bool fail_install, fail_attempt, fail_confirmation, scheduled_reboot;
static int healthy = 1, confirms, cancels, restarts, checks, failed, arms;
static jmp_buf on_error;
struct eu_json *ui;
volatile sig_atomic_t stopping;
struct consent consent;
static bool previous = true, agree = true;
static int reverts, holds;
static const char *reverted;

bool
rollback_consent(const struct eu_json *slot, const char *running)
{
	assert(eu_get(slot, "previous") && eu_equal(running, "B"));
	return agree;
}

static struct eu_json *
json(const char *s)
{
	struct eu_json *j = eu_json_parse(s, strlen(s));
	assert(j);
	return j;
}
static char *
emit(const struct eu_json *v)
{
	char *s = NULL;
	size_t n = 0;
	FILE *f = open_memstream(&s, &n);
	if (!f || eu_emit(f, v) || fclose(f))
		err(1, "serialize test record");
	return s;
}
const char *
text_field(const struct eu_json *j, const char *key)
{
	return eu_string(eu_get(j, key));
}
int64_t
int_field(const struct eu_json *j, const char *key)
{
	const struct eu_json *p = eu_get(j, key);
	return p && p->type == EU_INTEGER ? p->integer : -1;
}
void
trusted(const char *name, bool dir)
{
	(void)name;
	(void)dir;
}
void
checkpoint(void)
{
	if (stopping)
		longjmp(on_error, 2);
}
void
trial_health(void)
{
	checks++;
	if (!healthy)
		fail("health");
}
void
history(const char *kind, const char *detail)
{
	(void)kind;
	(void)detail;
}
void
report(const char *s, const char *err)
{
	(void)err;
	eu_put(ui, "status", eu_text(s));
}
void
fail(const char *s)
{
	(void)s;
	failed++;
	longjmp(on_error, 1);
}
int
mock_stat(const char *s, struct stat *st)
{
	(void)st;
	assert(strstr(s, "ember-update.boot"));
	return 0;
}
int
mock_unlink(const char *s)
{
	if (strstr(s, "/hold.json")) {
		holds++;
		return 0;
	}
	assert(strstr(s, "/confirm.json"));
	free(confirmation);
	confirmation = NULL;
	return 0;
}
int
file_sha(const char *path, char digest[65])
{
	strcpy(digest, strcmp(path, INSTALLED) == 0 ? hash : HASH);
	return 0;
}
struct eu_json *
read_record(const char *path, bool optional)
{
	if (!strcmp(path, ATTEMPT))
		return attempt ? json(attempt) : NULL;
	if (!strcmp(path, DATABASE "/os-schedule.json"))
		return schedule ? json(schedule) : NULL;
	if (!strcmp(path, INSTALLED))
		return json(installed);
	if (!strcmp(path, INCOMING "/plan.json"))
		return json("{\"profile\":\"destination\"}");
	if (!strcmp(path, PROFILE))
		return json("{\"profile\":\"board\"}");
	if (strstr(path, "ember-update.boot")) {
		struct eu_json *j = eu_new(EU_OBJECT);
		eu_put(j, "id", eu_text(boot));
		return j;
	}
	if (strstr(path, "/confirm.json"))
		return confirmation ? json(confirmation) : NULL;
	assert(optional);
	return NULL;
}
int
mock_save(const char *path, const struct eu_json *j, unsigned mode)
{
	assert(mode == 0600);
	if (strstr(path, "/confirm.json")) {
		free(confirmation);
		confirmation = emit(j);
	} else if (!strcmp(path, ATTEMPT)) {
		if (fail_attempt)
			return -1;
		char *tmp = emit(j);
		free(recorded);
		recorded = tmp;
		attempt = recorded;
	} else if (!strcmp(path, DATABASE "/tried-destination.json")) {
		assert(arms && attempt && int_field(j, "generation") == 7);
		trials++;
	} else if (!strcmp(path, DATABASE "/os-schedule.json")) {
		struct eu_json *saved = json(attempt);
		assert(eu_equal(text_field(saved, "phase"), "armed"));
		eu_json_free(saved);
		free(schedule);
		schedule = emit(j);
	}
	return 0;
}
int
mock_run(const char *const args[], char **output, size_t limit)
{
	(void)limit;
	if (!strcmp(args[0], "/sbin/shutdown")) {
		if (scheduled_reboot)
			assert(schedule);
		restarts++;
		return 0;
	}
	if (!strcmp(args[0], INSTALL)) {
		if (!strcmp(args[1], "inspect")) {
			assert(!strcmp(args[2], "A"));
			*output = strdup(previous ?
			    "{\"slot\":\"A\",\"previous\":true}" :
			    "{\"slot\":\"A\",\"previous\":false}");
			return 0;
		}
		if (!strcmp(args[1], "revert")) {
			assert(!strcmp(args[2], "A"));
			reverts++;
			status = reverted;
			return 0;
		}
		return fail_install ? -1 : 0;
	}
	assert(!strcmp(args[0], BOOT));
	if (!strcmp(args[1], "status")) {
		*output = strdup(status);
		return 0;
	}
	if (!strcmp(args[1], "confirm")) {
		assert(confirmation && !strcmp(args[2], "B"));
		confirms++;
		if (fail_confirmation) {
			status = after;
			return -1;
		}
	} else if (!strcmp(args[1], "cancel"))
		cancels++;
	else if (!strcmp(args[1], "arm"))
		arms++;
	else
		assert(0);
	status = after;
	return 0;
}
static const char trial[] =
    "{\"running\":\"B\",\"confirmed\":\"A\",\"next\":null,\"trial\":true,\"prepared\":{"
    "\"slot\":\"B\",\"sha256\":\"" HASH "\"}}";
static const char confirmed[] =
    "{\"running\":\"B\",\"confirmed\":\"B\",\"next\":null,\"trial\":true,\"prepared\":{"
    "\"slot\":\"B\",\"sha256\":\"" HASH "\"}}";
static const char restarted[] =
    "{\"running\":\"B\",\"confirmed\":\"B\",\"next\":null,\"trial\":false,\"prepared\":{"
    "\"slot\":\"B\",\"sha256\":\"" HASH "\"}}";
static const char armed[] =
    "{\"running\":\"A\",\"confirmed\":\"A\",\"next\":\"B\",\"trial\":false,"
    "\"prepared\":{\"slot\":\"B\",\"sha256\":\"" HASH "\"}}";
static const char unarmed[] =
    "{\"running\":\"A\",\"confirmed\":\"A\",\"next\":null,\"trial\":false,\"prepared\":"
    "{\"slot\":\"B\",\"sha256\":\"" HASH "\"}}";
static const char persisted[] =
    "{\"slot\":\"B\",\"sha256\":\"" HASH "\",\"boot\":\"" BOOTID
    "\",\"profile\":\"board\",\"phase\":\"armed\",\"os_generation\":5}";
static void
test_transition(void)
{
#define SAMPLE(a, b, c, d, e)								\
	"{\"storage\":\"ffs\",\"adapter\":\"efiboot\",\"profile\":\"" a		\
	"\",\"kernel\":\"(" b ")\",\"module_directory\":\"stand/" c		\
	"/modules\",\"modules\":[" d "],\"shared_data\":{\"label\":\"" e "\"}}"
	struct eu_json *old = json(SAMPLE("old", "OLD", "amd64/11.1", "\"one\"", "data"));
	const char *cases[] = {
	    SAMPLE("new", "GENERIC", "amd64/11.2", "\"one\",\"two\"", "data"),
	    SAMPLE("old", "GENERIC", "amd64/11.2", "\"one\"", "data"),
	    SAMPLE("new", "GENERIC", "amd64/11.2", "\"one\"", "other"),
	    SAMPLE("new", "GENERIC", "aarch64/11.2", "\"one\"", "data"),
	    SAMPLE("new", "GENERIC", "amd64/../etc", "\"one\"", "data"),
	    SAMPLE("new", "GENERIC", "amd64/11.2", "\"one\",\"one\"", "data"),
	    SAMPLE("new", "GENERIC", "amd64/11.2", "\"../two\"", "data"),
	    SAMPLE("new", "GENERIC", "amd64/11.2", "", "data")
	};
#undef SAMPLE
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		struct eu_json *candidate = json(cases[i]);
		assert(eu_profile_transition(old, candidate) == (i == 0));
		eu_json_free(candidate);
	}
	eu_json_free(old);
}

int
main(void)
{
	test_transition();
	struct eu_json *target = json(TARGET);
	struct hardware hw = {
	    .name = "board", .commit = COMMIT, .generation = 5, .target = target};
	struct slots s;
	ui = eu_new(EU_OBJECT);
	status = trial;
	after = confirmed;
	slot_status(&s);
	hash = BAD;
	if (!setjmp(on_error)) {
		reconcile(&s, &hw, true);
		assert(0);
	}
	assert(failed == 1 && checks == 0 && confirms == 0);
	hash = HASH;
	healthy = 0;
	if (!setjmp(on_error)) {
		reconcile(&s, &hw, true);
		assert(0);
	}
	assert(failed == 2 && checks == 1 && confirms == 0);
	healthy = 1;
	assert(reconcile(&s, &hw, true));
	assert(confirms == 1);
	assert(!confirmation);
	slot_status(&s);
	assert(s.trial && !reconcile(&s, &hw, true) && confirms == 1);
	confirmation = strdup("{\"slot\":\"B\",\"sha256\":\"" HASH "\"}");
	assert(reconcile(&s, &hw, false));
	assert(confirms == 2 && !confirmation);
	/* The adapter committed osgood and lost power before osback. */
	status = trial;
	after = confirmed;
	slot_status(&s);
	fail_confirmation = true;
	if (!setjmp(on_error)) {
		reconcile(&s, &hw, false);
		assert(0);
	}
	assert(confirms == 3 && confirmation);
	fail_confirmation = false;
	status = after = restarted;
	slot_status(&s);
	/* A different installed receipt cannot finish the saved commit. */
	hash = BAD;
	if (!setjmp(on_error)) {
		reconcile(&s, &hw, false);
		assert(0);
	}
	assert(confirms == 3 && confirmation);
	hash = HASH;
	assert(!s.trial && reconcile(&s, &hw, false));
	assert(confirms == 4 && !confirmation);
	assert(!reconcile(&s, &hw, false) && confirms == 4);
	status = armed;
	after = unarmed;
	slot_status(&s);
	attempt = persisted;
	assert(reconcile(&s, &hw, false));
	assert(restarts == 0);
	assert(reconcile(&s, &hw, true));
	assert(restarts == 1);
	boot = "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee";
	assert(!reconcile(&s, &hw, true));
	assert(cancels == 1 && restarts == 1);
	slot_status(&s);
	assert(!reconcile(&s, &hw, true));
	/* A different prepared plan never triggers an arm or reboot. */
	status = armed;
	attempt = persisted;
	boot = BOOTID;
	slot_status(&s);
	strcpy(s.digest, BAD);
	if (!setjmp(on_error)) {
		reconcile(&s, &hw, true);
		assert(0);
	}
	assert(failed == 5 && arms == 0 && restarts == 1);

	/* A failed installer or receipt write must not consume the OS interval. */
	attempt = NULL;
	status = unarmed;
	after = armed;
	slot_status(&s);
	fail_install = true;
	if (!setjmp(on_error)) {
		prepare(&s, INCOMING, HASH, PLAN_SETS, 6, true, NULL, "current");
		assert(0);
	}
	assert(failed == 6);
	if (!daily_due(OS_SCHEDULE, "current", "board", time(NULL)))
		errx(1, "failed installation consumed the OS interval");
	assert(!attempt && arms == 0 && restarts == 1);
	fail_install = false;
	fail_attempt = true;
	if (!setjmp(on_error)) {
		prepare(&s, INCOMING, HASH, PLAN_SETS, 6, true, NULL, "current");
		assert(0);
	}
	assert(failed == 7);
	if (!daily_due(OS_SCHEDULE, "current", "board", time(NULL)))
		errx(1, "failed receipt consumed the OS interval");
	assert(!attempt && arms == 0 && restarts == 1);
	fail_attempt = false;
	scheduled_reboot = true;
	prepare(&s, INCOMING, HASH, PLAN_SETS, 6, true, NULL, "current");
	if (daily_due(OS_SCHEDULE, "current", "board", time(NULL)))
		errx(1, "successful installation did not record the OS interval");
	assert(arms == 1 && restarts == 2);
	free(schedule);
	schedule = NULL;
	attempt = NULL;
	status = unarmed;
	after = armed;
	slot_status(&s);
	fail_attempt = true;
	if (!setjmp(on_error)) {
		prepare(&s, INCOMING, HASH, SIGNED_PROFILE, 7, false, NULL, NULL);
		assert(0);
	}
	assert(!trials && !attempt && arms == 1);
	fail_attempt = false;
	prepare(&s, INCOMING, HASH, SIGNED_PROFILE, 7, false, NULL, NULL);
	assert(trials == 1 && arms == 2 && restarts == 2);
	struct eu_json *value = json(attempt);
	assert(int_field(value, "switch_generation") == 7);
	assert(int_field(value, "os_generation") == 0);
	assert(eu_equal(text_field(value, "switch_profile"), "destination"));
	eu_json_free(value);

	/* A rollback arms the other slot; it never writes it anew. */
	static const char stable[] =
	    "{\"running\":\"B\",\"confirmed\":\"B\",\"next\":null,\"trial\":false,"
	    "\"prepared\":{\"slot\":\"B\",\"sha256\":\"" HASH "\"}}";
	static const char ready_a[] =
	    "{\"running\":\"B\",\"confirmed\":\"B\",\"next\":null,\"trial\":false,"
	    "\"prepared\":{\"slot\":\"A\",\"sha256\":\"" BAD "\"}}";
	static const char armed_a[] =
	    "{\"running\":\"B\",\"confirmed\":\"B\",\"next\":\"A\",\"trial\":false,"
	    "\"prepared\":{\"slot\":\"A\",\"sha256\":\"" BAD "\"}}";
	const int armed_before = arms;
	attempt = NULL;
	reverted = ready_a;
	after = armed_a;
	status = stable;
	slot_status(&s);
	previous = false;
	if (!setjmp(on_error)) {
		rollback(&s, &hw);
		assert(0);
	}
	assert(!reverts && arms == armed_before);
	previous = true;
	agree = false;
	rollback(&s, &hw);
	assert(consent.refused && !reverts && arms == armed_before && !attempt);
	agree = true;
	consent.refused = false;
	rollback(&s, &hw);
	assert(reverts == 1 && arms == armed_before + 1 && !consent.refused);
	value = json(attempt);
	assert(eu_equal(text_field(value, "slot"), "A") &&
	    eu_equal(text_field(value, "sha256"), BAD) &&
	    eu_equal(text_field(value, "phase"), "armed") &&
	    int_field(value, "os_generation") == 0);
	eu_json_free(value);
	/* A pending trial must finish first. */
	status = armed_a;
	slot_status(&s);
	if (!setjmp(on_error)) {
		rollback(&s, &hw);
		assert(0);
	}
	assert(reverts == 1);
	/* Each installation above released the update hold. */
	assert(holds > 0);
	eu_json_free(target);
	eu_json_free(ui);
	free(recorded);
	return 0;
}
