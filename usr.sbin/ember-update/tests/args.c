/* SPDX-License-Identifier: BSD-2-Clause */
/* Check which operation and restart consent each command line selects. */
#include <sys/mman.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <assert.h>
#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <unistd.h>
#include "control.h"
#include "store.h"

static int fake_uid;
static uid_t
mock_geteuid(void)
{
	return fake_uid;
}
static int
mock_open(const char *name, int flags, ...)
{
	(void)name;
	return open("/dev/null", flags & ~(O_CREAT | O_NOFOLLOW));
}
static int
mock_fstat(int fd, struct stat *st)
{
	int r = fstat(fd, st);
	st->st_mode = S_IFREG | 0600;
	st->st_uid = 0;
	return r;
}
static int
mock_flock(int fd, int op)
{
	(void)fd;
	(void)op;
	return 0;
}
static int
mock_mkdir(const char *name, mode_t mode)
{
	(void)name;
	(void)mode;
	return 0;
}
static int
mock_daemon(int nochdir, int noclose)
{
	(void)nochdir;
	(void)noclose;
	return -1;
}
#define main client_main
#define daemon mock_daemon
#define geteuid mock_geteuid
#define open mock_open
#define fstat mock_fstat
#define flock mock_flock
#define mkdir mock_mkdir
#include "main.c"
#undef main
#undef geteuid
#undef open
#undef fstat
#undef flock
#undef mkdir
#undef daemon

struct seen {
	int releases, reconciles, prepares, policies, kernel_modes, adopts, adopt_options;
	bool apply, release_reboot, reconcile_reboot, prepare_reboot, immediate, adopt_absolute;
	bool installer_check, prepared_b, ready, available, reboot_required;
	int asks, rollbacks;
	bool yes, foreign, retry_health;
	char root[64], pin[64];
	char command[256];
};
static struct seen *seen;
struct eu_json *ui;
bool preview;
volatile sig_atomic_t stopping;
struct consent consent;
static bool deny;

/* Record what the command line says about the other slot. */
static void
record_consent(void)
{
	seen->yes = consent.yes;
	seen->foreign = consent.foreign;
	snprintf(seen->command, sizeof(seen->command), "%s", consent.command);
}
bool
slot_consent(const struct slots *s)
{
	(void)s;
	seen->asks++;
	record_consent();
	return !deny;
}

void
rollback(const struct slots *s, const struct hardware *h)
{
	(void)s;
	(void)h;
	seen->rollbacks++;
	record_consent();
	consent.refused = deny;
}

const char *
text_field(const struct eu_json *j, const char *key)
{
	return j ? eu_string(eu_get(j, key)) : "";
}
int64_t
int_field(const struct eu_json *j, const char *key)
{
	(void)j;
	(void)key;
	return 0;
}
struct eu_json *
read_record(const char *path, bool optional)
{
	(void)optional;
	if (adoption) {
		const char *s = "{\"profile\":\"test\",\"adapter\":\"efiboot\"}";
		seen->adopt_absolute = path[0] == '/';
		return eu_json_parse(s, strlen(s));
	}
	return NULL;
}
struct eu_json *
load_ui(void)
{
	/* A check must clear a stale restart request. */
	const char *s = adoption ? "{\"status\":\"ready\",\"reboot_required\":true}" :
				   "{\"status\":\"idle\",\"reboot_required\":false}";
	return eu_json_parse(s, strlen(s));
}
void
add_revision(struct eu_json *j)
{
	(void)j;
}

void
report(const char *s, const char *e)
{
	(void)e;
	eu_put(ui, "status", eu_text(s));
	seen->ready = eu_equal(s, "ready");
	seen->available = eu_equal(s, "available");
	seen->reboot_required = eu_get(ui, "reboot_required")->integer != 0;
}
void
history(const char *event, const char *detail)
{
	assert(eu_equal(event, "prepared") && eu_equal(detail, "B"));
	seen->prepared_b = true;
}
void
checkpoint(void)
{
}
int
mock_save(const char *path, const struct eu_json *profile, unsigned mode)
{
	assert(eu_equal(path, INCOMING "/profile.json") && mode == 0644);
	assert(eu_equal(text_field(profile, "profile"), "test"));
	return 0;
}
int
mock_run(const char *const args[], char **output, size_t limit)
{
	assert(eu_equal(args[0], INSTALL) && eu_equal(args[1], "adopt"));
	assert(!output && limit == 0);
	seen->adopts++;
	seen->adopt_options = (int)adoption->count;
	for (size_t i = 0; i < adoption->count; i++)
		assert(eu_equal(args[i + 2], adoption->options[i]));
	seen->installer_check = eu_equal(args[2], "-n");
	return eu_equal(args[adoption->count + 1], "/bad-health") ? -1 : 0;
}
void
fail(const char *s)
{
	errx(1, "%s", s);
}
void
trusted(const char *name, bool dir)
{
	(void)name;
	(void)dir;
}
void
read_policy(struct policy *p)
{
	seen->policies++;
	p->os = true;
	p->health_timeout = 352;
	p->channel = strdup("current");
	p->window = strdup("ask");
}
bool
reboot_policy(const char *op, bool immediate, const char *window, time_t now)
{
	(void)op;
	(void)window;
	(void)now;
	seen->immediate = immediate;
	return immediate;
}
void
load_hardware(struct hardware *h)
{
	memset(h, 0, sizeof(*h));
	h->name = "board";
	h->profile = eu_new(EU_OBJECT);
	eu_put(h->profile, "shared_data", eu_text("workstation-data"));
}
void
slot_status(struct slots *s)
{
	memset(s, 0, sizeof(*s));
	strcpy(s->running, "A");
	strcpy(s->confirmed, "A");
	strcpy(s->prepared, "B");
}
bool
reconcile(const struct slots *s, const struct hardware *h, bool reboot, unsigned int timeout)
{
	(void)s;
	(void)h;
	assert(timeout == 352);
	seen->reconciles++;
	seen->reconcile_reboot = reboot;
	return false;
}
void
release_cycle(const struct slots *s, const struct hardware *h,
	      const struct policy *policy, bool apply, bool reboot, bool automatic,
	      const struct request *request)
{
	(void)s;
	(void)policy;
	(void)automatic;
	if (request) {
		seen->retry_health = request->retry_health;
		snprintf(seen->root, sizeof(seen->root), "%s", request->root);
		if (request->pin)
			snprintf(seen->pin, sizeof(seen->pin), "%s", request->pin);
	}
	if (h->adopt) {
		assert(apply && !reboot && !automatic && !request);
		report("preparing", NULL);
		adopt_install(h);
		return;
	}
	seen->releases++;
	record_consent();
	consent.refused = apply && deny;
	seen->apply = apply;
	seen->release_reboot = reboot;
}
void
prepare(const struct slots *s, const char *dir, const char *expected, enum install_kind kind,
	int64_t generation, bool reboot, const struct request *request,
	const char *os_channel)
{
	(void)s;
	(void)dir;
	(void)expected;
	(void)kind;
	(void)generation;
	(void)request;
	(void)os_channel;
	seen->prepares++;
	seen->prepare_reboot = reboot;
}
void
handoff(void)
{
}
void
slot_healthy(void)
{
}
const char *
kernel_mode(const struct eu_json *profile)
{
	(void)profile;
	seen->kernel_modes++;
	return adoption ? "slots" : "none";
}
bool
eu_pkgroot(const char *s)
{
	return s != NULL;
}
int
store_catalog(void)
{
	return 0;
}

/* Run one command line in a child and return its exit status. */
static int
run(int uid, int argc, ...)
{
	char *argv[16] = {(char *)"ember-update"};
	va_list ap;
	va_start(ap, argc);
	for (int i = 1; i < argc; i++)
		argv[i] = va_arg(ap, char *);
	va_end(ap);
	memset(seen, 0, sizeof(*seen));
	fflush(NULL);
	bool capture = argc > 1 && eu_equal(argv[1], "adopt");
	FILE *out = capture ? tmpfile() : fopen("/dev/null", "w");
	assert(out != NULL);
	pid_t pid = fork();
	assert(pid >= 0);
	if (pid == 0) {
		fake_uid = uid;
		if (dup2(fileno(out), STDOUT_FILENO) < 0 || !freopen("/dev/null", "w", stderr))
			_exit(99);
		_exit(client_main(argc, argv));
	}
	int status;
	assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status));
	if (capture) {
		char line[32];
		const char *expected = WEXITSTATUS(status) ? "" :
		    (seen->available ? "available\n" : "ready\n");
		ssize_t n = pread(fileno(out), line, sizeof(line), 0);
		assert(n == (ssize_t)strlen(expected));
		assert(memcmp(line, expected, (size_t)n) == 0);
	}
	fclose(out);
	return WEXITSTATUS(status);
}

int
main(void)
{
	seen = mmap(NULL, sizeof(*seen), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1,
		    0);
	assert(seen != MAP_FAILED);

	/* No arguments install and restart at once; consent comes from the command. */
	assert(run(0, 1) == 0);
	assert(seen->immediate && seen->reconciles == 1 && seen->reconcile_reboot);
	assert(seen->releases == 1 && seen->apply && seen->release_reboot);
	assert(seen->prepares == 0);

	/* The Store keeps the configured restart policy. */
	assert(run(0, 2, "apply") == 0);
	assert(!seen->immediate && !seen->reconcile_reboot);
	assert(seen->releases == 1 && seen->apply && !seen->release_reboot);

	assert(run(0, 2, "check") == 0);
	assert(seen->releases == 1 && !seen->apply && !seen->release_reboot);
	assert(seen->reconciles == 0);

	assert(run(0, 3, "switch-profile", "/root/profile.json") == 0);
	assert(seen->releases == 1 && seen->apply && !seen->release_reboot);
	assert(run(0, 4, "switch-profile", "-n", "/root/profile.json") == 0);
	assert(seen->releases == 1 && !seen->apply && !seen->release_reboot);
	assert(seen->reconciles == 0);
	assert(run(0, 6, "switch-profile", "-n", "-r", "/root/review", "/root/p") == 0);
	assert(seen->releases == 1 && !seen->apply && !seen->reconciles);
	assert(run(0, 5, "switch-profile", "-r", "relative", "/root/p") == 2);
	assert(run(0, 3, "switch-profile", "relative") == 2);
	assert(run(0, 3, "switch-profile", "-n") == 2);
	assert(run(0, 2, "check-profile") == 2);
	assert(run(0, 3, "apply-kernel", "/tmp/kernel") == 0);
	assert(seen->prepares == 1 && !seen->prepare_reboot && seen->releases == 0);

	/* A rollback neither updates nor restarts, and asks for consent. */
	assert(run(0, 2, "rollback") == 0);
	assert(seen->rollbacks == 1 && !seen->releases && !seen->reconciles &&
	    !seen->prepares && !seen->yes);
	assert(eu_equal(seen->command, "ember-update rollback -y"));
	assert(run(0, 3, "rollback", "-y") == 0 && seen->yes);
	assert(run(0, 3, "rollback", "A") == 2);
	deny = true;
	assert(run(0, 2, "rollback") == 3);
	deny = false;

	/* Without -y no command has consent to overwrite the other slot. */
	assert(run(0, 2, "apply") == 0 && !seen->yes && !seen->foreign);
	assert(eu_equal(seen->command, "ember-update apply -y"));
	assert(run(0, 1) == 0 && !seen->yes);
	assert(eu_equal(seen->command, "ember-update -y"));
	assert(run(0, 2, "-y") == 0 && seen->yes && seen->immediate);
	assert(run(0, 3, "apply", "-y") == 0 && seen->yes && !seen->foreign);
	assert(run(0, 5, "install", "x11/a", "--pkgname", "a-1") == 0);
	assert(!seen->yes && eu_equal(seen->command,
	    "ember-update install -y x11/a --pkgname a-1"));
	assert(!seen->retry_health && eu_equal(seen->root, "x11/a") &&
	    eu_equal(seen->pin, "a-1"));
	assert(run(0, 6, "install", "x11/a", "--pkgname", "a-1", "--retry-health") == 0);
	assert(seen->releases == 1 && seen->retry_health && !seen->yes && !seen->foreign);
	assert(!seen->reconciles && !seen->release_reboot);
	assert(eu_equal(seen->command, "ember-update install -y x11/a --pkgname a-1 --retry-health"));
	assert(eu_equal(seen->root, "x11/a") && eu_equal(seen->pin, "a-1"));
	assert(run(0, 7, "install", "-y", "x11/a", "--pkgname", "a-1", "--retry-health") == 0);
	assert(seen->releases == 1 && seen->retry_health && seen->yes && !seen->foreign);
	assert(run(0, 4, "install", "x11/a", "--retry-health") == 2);
	assert(seen->releases == 0 && seen->reconciles == 0);
	assert(run(0, 7, "install", "x11/a", "--pkgname", "a-1", "--retry-health",
	    "--overwrite-foreign") == 2);
	assert(seen->releases == 0 && seen->reconciles == 0);
	assert(run(0, 4, "install", "-y", "x11/a") == 0 && seen->yes);
	assert(run(0, 4, "install", "x11/a", "--overwrite-foreign") == 0);
	assert(!seen->yes && seen->foreign && eu_equal(seen->command,
	    "ember-update install -y --overwrite-foreign x11/a"));
	assert(run(0, 3, "apply-kernel", "/tmp/kernel") == 0);
	assert(seen->asks == 1 && !seen->yes && seen->prepares == 1);
	/* A refusal prepares nothing and exits 3. */
	deny = true;
	assert(run(0, 3, "apply-kernel", "/tmp/kernel") == 3);
	assert(seen->asks == 1 && seen->prepares == 0);
	assert(run(0, 2, "apply") == 3);
	assert(run(0, 3, "install", "x11/a") == 3);
	assert(run(0, 2, "check") == 0);
	deny = false;

	/* The removed option and malformed lines select no operation. */
	assert(run(0, 2, "--reboot") == 2);
	assert(run(0, 3, "apply", "--reboot") == 2);
	assert(run(0, 4, "apply-kernel", "/tmp/kernel", "--reboot") == 2);
	assert(run(0, 3, "check", "x") == 2);
	assert(run(0, 2, "bogus") == 2);
	assert(run(0, 2, "apply-kernel") == 2);
	assert(seen->releases + seen->prepares + seen->reconciles == 0);

	/* Adoption passes installer options through and names the profile last. */
	assert(run(0, 5, "adopt", "-H", "/h", "/p.json") == 0);
	assert(seen->adopts == 1 && seen->adopt_options == 2 && seen->adopt_absolute);
	assert(seen->prepared_b && seen->ready && seen->reboot_required);
	assert(seen->releases == 0 && seen->reconciles == 0 && seen->prepares == 0);
	assert(run(0, 11, "adopt", "-n", "-f", "-b", "-v", "-s", "64g", "-H", "/h",
	    "/p.json") == 0);
	assert(seen->adopts == 1 && seen->adopt_options == 8);
	assert(seen->installer_check && seen->available && !seen->ready);
	assert(!seen->prepared_b && !seen->reboot_required);
	assert(run(0, 6, "adopt", "-H", "/h", "-n", "/p.json") == 0);
	assert(seen->available && !seen->prepared_b && !seen->reboot_required);
	assert(run(0, 6, "adopt", "-n", "-H", "/bad-health", "/p.json") == 1);
	assert(seen->adopts == 1 && !seen->prepared_b && !seen->ready);
	/* A loader argument is data, even when it looks like an option. */
	assert(run(0, 7, "adopt", "-b", "-n", "-H", "/h", "/p.json") == 0);
	assert(seen->prepared_b && seen->ready && seen->reboot_required);
	assert(run(0, 4, "adopt", "-H", "/h") == 2 && seen->adopts == 0);
	assert(run(0, 5, "adopt", "-x", "/h", "/p.json") == 2 && seen->adopts == 0);
	assert(run(0, 5, "adopt", "-H", "/h", "p.json") == 2 && seen->adopts == 0);
	assert(run(0, 4, "adopt", "-H", "/p.json") == 2 && seen->adopts == 0);
	assert(run(1000, 5, "adopt", "-H", "/h", "/p.json") == 1 && seen->adopts == 0);

	/* An ordinary user changes nothing but may read local state. */
	assert(run(1000, 1) == 1);
	assert(run(1000, 2, "apply") == 1);
	assert(seen->policies + seen->releases + seen->reconciles == 0);
	assert(run(1000, 2, "status") == 0);
	assert(run(1000, 2, "kernel-mode") == 0 && seen->kernel_modes == 1);
	assert(run(0, 2, "--help") == 0);
	return 0;
}
