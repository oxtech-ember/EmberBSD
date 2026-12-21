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
};
static struct seen *seen;
struct eu_json *ui;
volatile sig_atomic_t stopping;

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
	(void)path;
	(void)optional;
	return NULL;
}
struct eu_json *
load_ui(void)
{
	const char *s = "{\"status\":\"idle\"}";
	return eu_json_parse(s, strlen(s));
}
void
report(const char *s, const char *e)
{
	(void)s;
	(void)e;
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
}
void
slot_status(struct slots *s)
{
	memset(s, 0, sizeof(*s));
	strcpy(s->running, "A");
	strcpy(s->confirmed, "A");
}
bool
reconcile(const struct slots *s, const struct hardware *h, bool reboot)
{
	(void)s;
	(void)h;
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
	(void)h;
	(void)policy;
	(void)automatic;
	(void)request;
	seen->releases++;
	seen->apply = apply;
	seen->release_reboot = reboot;
}
void
prepare(const struct slots *s, const char *dir, const char *expected, bool local,
	int64_t generation, bool reboot, const struct request *request,
	const char *os_channel)
{
	(void)s;
	(void)dir;
	(void)expected;
	(void)local;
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
void
adopt_cycle(const struct policy *policy, const struct adoption *a)
{
	(void)policy;
	seen->adopts++;
	seen->adopt_options = (int)a->count;
	seen->adopt_absolute = a->profile[0] == '/';
}
const char *
kernel_mode(const struct eu_json *profile)
{
	(void)profile;
	seen->kernel_modes++;
	return "none";
}
bool
eu_pkgname(const char *s)
{
	return s != NULL;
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
	pid_t pid = fork();
	assert(pid >= 0);
	if (pid == 0) {
		fake_uid = uid;
		if (!freopen("/dev/null", "w", stdout) || !freopen("/dev/null", "w", stderr))
			_exit(99);
		_exit(client_main(argc, argv));
	}
	int status;
	assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status));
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

	assert(run(0, 3, "apply-kernel", "/tmp/kernel") == 0);
	assert(seen->prepares == 1 && !seen->prepare_reboot && seen->releases == 0);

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
	assert(seen->releases == 0 && seen->reconciles == 0 && seen->prepares == 0);
	assert(run(0, 11, "adopt", "-n", "-f", "-b", "-v", "-s", "64g", "-H", "/h",
	    "/p.json") == 0);
	assert(seen->adopts == 1 && seen->adopt_options == 8);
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
