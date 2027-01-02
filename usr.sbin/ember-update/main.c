/* SPDX-License-Identifier: BSD-2-Clause */
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <unistd.h>
#include <stdint.h>
#include "control.h"
#include "store.h"

static void
usage(FILE *f)
{
	fprintf(f, "usage: ember-update [-y]\n"
		   "       ember-update status | check | history | catalog | "
		   "kernel-mode\n"
		   "       ember-update apply [-y]\n"
		   "       ember-update rollback [-y]\n"
		   "       ember-update install [-y] PKGPATH [--pkgname FULLNAME [--retry-health]]\n"
		   "       ember-update apply-kernel [-y] DIRECTORY\n"
		   "       ember-update switch-profile [-n] [-r REVIEW] [-y] PROFILE\n"
		   "       ember-update adopt [-fn] [-b ARG] [-c CARRY] [-k KERNEL] "
		   "[-s SIZE] -H HEALTH PROFILE\n"
		   "An update copies the running system over the other slot and "
		   "asks first.\n"
		   "  -y                   overwrite the other slot without a "
		   "question\n"
		   "  --overwrite-foreign  also overwrite a system that "
		   "ember-update did not install\n");
}

static volatile sig_atomic_t worker;
static const struct adoption *adoption;
static const char *review;

static void
stop(int signo)
{
	(void)signo;
	int saved = errno;
	stopping = 1;
	if (worker > 0)
		kill((pid_t)worker, SIGTERM);
	errno = saved;
}

static void
signals(void)
{
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = stop;
	sigemptyset(&sa.sa_mask);
	if (sigaction(SIGINT, &sa, NULL) < 0 || sigaction(SIGTERM, &sa, NULL) < 0)
		err(1, "sigaction");
}

static int
take_lock(const char *name)
{
	int fd = open(name, O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_uid != 0 ||
	    (st.st_mode & 077))
		errx(1, "unsafe update lock: %s", name);
	if (flock(fd, LOCK_EX | LOCK_NB) < 0)
		err(1, "update operation is active");
	return fd;
}

static int
cycle(const char *op, const char *directory, bool immediate,
      const struct request *request)
{
	struct policy policy;
	struct hardware hw;
	struct slots s;
	preview = eu_equal(op, "check-profile");
	if (!preview && mkdir(DATABASE, 0755) < 0 && errno != EEXIST)
		err(1, "%s", DATABASE);
	trusted(DATABASE, true);
	int lock = take_lock("/var/run/ember-update.lock");
	ui = load_ui();
	if (eu_equal(op, "handoff")) {
		handoff();
		close(lock);
		return 0;
	}
	read_policy(&policy);
	if (adoption) {
		adopt_cycle(&policy, adoption);
		close(lock);
		/* Use this cycle's result. Another writer can now change the file. */
		if (puts(text_field(ui, "status")) == EOF || fflush(stdout) < 0)
			err(1, "output");
		free(policy.channel);
		free(policy.window);
		eu_json_free(ui);
		ui = NULL;
		return 0;
	}
	load_hardware(&hw);
	if (!hw.single)
		slot_status(&s);
	else
		memset(&s, 0, sizeof(s));
	bool switching = eu_equal(op, "switch-profile") || eu_equal(op, "check-profile");
	bool mutate = !eu_equal(op, "check") && !eu_equal(op, "check-profile");
	bool boot = eu_equal(op, "boot");
	bool automatic = eu_equal(op, "auto");
	consent.automatic = automatic;
	bool reboot = reboot_policy(op, immediate, policy.window, time(NULL));
	if (request && request->retry_health) {
		/* Do not resume another transaction on a repair request. */
		if (hw.single || hw.custom || !eu_get(hw.profile, "shared_data") ||
		    !eu_equal(s.running, s.confirmed) ||
		    s.next[0] || s.trial || !s.prepared[0] || eu_equal(s.prepared, s.running))
			fail("health repair requires a confirmed system with an inactive trial");
		release_cycle(&s, &hw, &policy, true, false, false, request);
	} else if (eu_equal(op, "rollback")) {
		if (hw.single)
			fail("rollback requires boot slots");
		rollback(&s, &hw);
	} else if (switching) {
		struct eu_json *pending = read_record(ATTEMPT, true);
		if (hw.single || !eu_equal(s.running, s.confirmed) || s.next[0] ||
		    !policy.os || (pending && !eu_equal(text_field(pending, "phase"), "failed")))
			fail("profile switch requires an idle confirmed OS slot");
		eu_json_free(pending);
		hw.transition = directory;
		hw.review = review;
		release_cycle(&s, &hw, &policy, mutate, false, false, NULL);
	} else if (!mutate && (!eu_equal(s.running, s.confirmed) || s.next[0])) {
		/* A check can publish slot state without changing a boot marker. */
		eu_put(ui, "reboot_required", eu_bool(s.next[0] != 0));
		report(!eu_equal(s.running, s.confirmed) ? "trial" : "ready", NULL);
	} else if (hw.single) {
		if (directory)
			fail("local kernel installation requires boot slots");
		if (!boot)
			release_cycle(&s, &hw, &policy, mutate, false, automatic, request);
	} else if (!mutate || !reconcile(&s, &hw, reboot, policy.health_timeout)) {
		if (directory) {
			if (slot_consent(&s))
				prepare(&s, directory, NULL, LOCAL_KERNEL, 0,
				    reboot, NULL, NULL);
			else
				consent.refused = true;
		}
		else if (!boot)
			release_cycle(&s, &hw, &policy, mutate, reboot, automatic, request);
	} else if (request) {
		struct eu_json *a = read_record(ATTEMPT, true);
		if (!eu_equal(text_field(ui, "status"), "ready") ||
		    !eu_equal(text_field(a, "requested_root"), request->root) ||
		    (request->pin &&
		     !eu_equal(request->pin, text_field(a, "requested_pkgname"))))
			errx(1, "finish the active update before installing another "
				"application");
		eu_json_free(a);
	}
	int result = eu_equal(text_field(ui, "status"), "ready") ? 4 : 0;
	free(policy.channel);
	free(policy.window);
	eu_json_free(hw.profile);
	eu_json_free(hw.receipt);
	eu_json_free(ui);
	ui = NULL;
	close(lock);
	return result;
}

/*
 * A profile with a recovery partition counts boots in the loader.  Clear the
 * count only after the local health check passes.
 */
static int
booted(void)
{
	struct eu_json *profile = read_record(PROFILE, false);
	bool counted = eu_get(profile, "recovery") != NULL;

	eu_json_free(profile);
	if (counted)
		slot_healthy();
	return 0;
}

static int
watch(void)
{
	int fd = take_lock("/var/run/ember_update.pid");
	if (daemon(0, 0) < 0 || ftruncate(fd, 0) < 0 ||
	    dprintf(fd, "%ld\n", (long)getpid()) < 0)
		err(1, "start update service");
	openlog("ember-update", LOG_PID, LOG_DAEMON);
	unsigned backoff = 30;
	while (!stopping) {
		pid_t child = fork();
		if (child == 0) {
			close(fd);
			_exit(cycle("auto", NULL, false, NULL));
		}
		int status = 0;
		if (child > 0) {
			worker = child;
			pid_t r;
			do {
				if (stopping)
					(void)kill(child, SIGTERM);
				r = waitpid(child, &status, 0);
			} while (r < 0 && errno == EINTR);
			worker = 0;
			if (r < 0)
				status = -1;
		}
		if (stopping)
			break;
		unsigned delay;
		if (child < 0 || status == -1 || !WIFEXITED(status) ||
		    (WEXITSTATUS(status) != 0 && WEXITSTATUS(status) != 4)) {
			delay = backoff;
			backoff = backoff < 900 ? backoff * 2 : 1800;
			syslog(LOG_WARNING, "Update check failed. Retry in %u seconds.",
			       delay);
		} else {
			delay = WEXITSTATUS(status) == 4 ? 60 : 3600;
			backoff = 30;
		}
		while (delay && !stopping)
			delay = sleep(delay);
	}
	unlink("/var/run/ember_update.pid");
	close(fd);
	return 0;
}

/*
 * Remove the consent options from the arguments.  Keep the command that
 * repeats this one with consent.
 */
static int
consent_options(int argc, char **argv)
{
	static char command[PATH_MAX + 512];
	int out = 1;

	/* Adoption passes its options to the installer. */
	if (argc > 1 && eu_equal(argv[1], "adopt"))
		return argc;
	for (int i = 1; i < argc; i++) {
		if (eu_equal(argv[i], "-y"))
			consent.yes = true;
		else if (eu_equal(argv[i], "--overwrite-foreign"))
			consent.foreign = true;
		else
			argv[out++] = argv[i];
	}
	argv[out] = NULL;
	size_t n = (size_t)snprintf(command, sizeof(command), "ember-update%s%s -y",
	    out > 1 ? " " : "", out > 1 ? argv[1] : "");
	if (consent.foreign && n < sizeof(command))
		n += (size_t)snprintf(command + n, sizeof(command) - n,
		    " --overwrite-foreign");
	for (int i = 2; i < out && n < sizeof(command); i++)
		n += (size_t)snprintf(command + n, sizeof(command) - n, " %s",
		    argv[i]);
	consent.command = command;
	return out;
}

int
main(int argc, char **argv)
{
	if (argc == 2 && eu_equal(argv[1], "--help")) {
		usage(stdout);
		return 0;
	}
	argc = consent_options(argc, argv);
	/* Running the command without arguments consents to an immediate restart. */
	const char *op = argc < 2 ? "apply" : argv[1];
	bool now = argc < 2;
	if (argc == 2 && (eu_equal(op, "status") || eu_equal(op, "history"))) {
		struct eu_json *j = load_ui();
		if (eu_equal(op, "status"))
			add_revision(j);
		const struct eu_json *p =
		    eu_equal(op, "history") ? eu_get(j, "history") : j;
		if (eu_emit(stdout, p) < 0 || putchar('\n') == EOF ||
		    fflush(stdout) < 0)
			err(1, "output");
		eu_json_free(j);
		return 0;
	}
	if (argc == 2 && eu_equal(op, "kernel-mode")) {
		struct eu_json *profile = read_record(PROFILE, false);
		const char *mode = kernel_mode(profile);
		if (!mode)
			errx(1, "invalid kernel installation profile");
		if (puts(mode) == EOF || fflush(stdout) < 0)
			err(1, "output");
		eu_json_free(profile);
		return 0;
	}
	if (argc == 2 && eu_equal(op, "catalog"))
		return store_catalog();
	if (geteuid() != 0)
		errx(1, "this update operation requires root");
	umask(022);
	signals();
	if (eu_equal(op, "install")) {
		bool retry = argc == 6 && eu_equal(argv[5], "--retry-health");
		struct request request = {.root = argc >= 3 ? argv[2] : NULL,
		    .pin = argc >= 5 ? argv[4] : NULL, .retry_health = retry};
		if ((retry && consent.foreign) ||
		    !(argc == 3 || ((argc == 5 || retry) &&
		    eu_equal(argv[3], "--pkgname") && eu_pkgname(request.pin))) ||
		    !eu_pkgroot(request.root)) {
			usage(stderr);
			return 2;
		}
		int result = cycle(op, NULL, false, &request);
		if (consent.refused)
			return 3;
		if (puts(result == 4 ? "ready" : "idle") == EOF || fflush(stdout) < 0)
			err(1, "output");
		return 0;
	}
	if (eu_equal(op, "adopt")) {
		/* Installer options pass through; the last argument is the profile. */
		static struct adoption chosen;

		for (int i = 2; i < argc - 1; i++) {
			const char *o = argv[i];
			bool dash = o[0] == '-' && o[1] != '\0' && o[2] == '\0';
			bool value = dash && strchr("bckHs", o[1]) != NULL;
			bool flag = dash && strchr("fn", o[1]) != NULL;

			if (!value && !flag) {
				usage(stderr);
				return 2;
			}
			if (flag && o[1] == 'n')
				chosen.check_only = true;
			if (value && ++i >= argc - 1) {
				usage(stderr);
				return 2;
			}
		}
		if (argc < 5 || argv[argc - 1][0] != '/') {
			usage(stderr);
			return 2;
		}
		chosen.profile = argv[argc - 1];
		chosen.options = argv + 2;
		chosen.count = (size_t)(argc - 3);
		adoption = &chosen;
		return cycle(op, NULL, false, NULL);
	}
	if (argc == 2 && eu_equal(op, "handoff"))
		return cycle(op, NULL, false, NULL);
	if (argc == 2 && eu_equal(op, "watch"))
		return watch();
	if (argc == 2 && eu_equal(op, "booted"))
		return booted();
	bool switching = eu_equal(op, "switch-profile");
	if (switching && argc >= 4 && eu_equal(argv[2], "-n")) {
		op = "check-profile";
		argv++;
		argc--;
	}
	if (switching && argc == 5 && eu_equal(argv[2], "-r") && argv[3][0] == '/') {
		review = argv[3];
		argv += 2;
		argc -= 2;
	}
	bool local = eu_equal(op, "apply-kernel") || switching;
	if (!(now || (local && argc == 3 && (!switching || argv[2][0] == '/')) ||
	      (argc == 2 && (eu_equal(op, "apply") || eu_equal(op, "check") ||
			     eu_equal(op, "boot") || eu_equal(op, "rollback"))))) {
		usage(stderr);
		return 2;
	}
	int ret = cycle(op, local ? argv[2] : NULL, now, NULL);
	if (consent.refused)
		return 3;
	if (preview) {
		if (puts("available") == EOF || fflush(stdout) < 0)
			err(1, "output");
	} else if (switching) {
		if (puts(ret == 4 ? "ready" : "idle") == EOF || fflush(stdout) < 0)
			err(1, "output");
	} else if (!eu_equal(op, "boot")) {
		struct eu_json *j = load_ui();
		printf("%s\n", text_field(j, "status"));
		eu_json_free(j);
	}
	return ret == 4 ? 0 : ret;
}
