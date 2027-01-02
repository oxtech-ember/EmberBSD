/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef EMBER_UPDATE_CONTROL_H
#define EMBER_UPDATE_CONTROL_H
#include <stdbool.h>
#include <signal.h>
#include "catalog.h"
#include "local.h"

#define DATABASE "/var/db/ember-update"
#define OS_SCHEDULE DATABASE "/os-schedule.json"
#define PACKAGE_SCHEDULE DATABASE "/packages-schedule.json"
#define SHARED_PACKAGE_SCHEDULE "/data/.ember-packages-schedule.json"
#define STATE DATABASE "/state.json"
#define ATTEMPT DATABASE "/attempt.json"
#define RECEIPT DATABASE "/os-release.json"
#define LOCAL DATABASE "/local-kernel.json"
#define INSTALLED DATABASE "/installed.json"
/* A rollback writes it: the service waits for the owner. */
#ifndef HOLD
#define HOLD DATABASE "/hold.json"
#endif
#define INCOMING DATABASE "/incoming"
#define DELTA_CACHE "/var/cache/ember-update/delta"
#define PROFILE "/etc/ember-update-profile.json"
#define ANCHOR "/etc/openssl/emberbsd-release-root.pem"
#ifndef ORIGIN
#define ORIGIN "https://emberbsd-pkg.oxteam.me"
#endif
#define HEALTH "/etc/ember-os-health"
#define BOOT "/usr/libexec/ember-os-slot"
#ifndef EMBER_LIBEXECDIR
#define EMBER_LIBEXECDIR "/usr/libexec"
#endif
#define INSTALL EMBER_LIBEXECDIR "/ember-install-slot"
#define PLAN "emberbsd.install-plan.v1"
#define CUSTOM "emberbsd.local-kernel.v1"

extern struct eu_json *ui;
extern bool preview;
extern volatile sig_atomic_t stopping;
struct request {
	const char *root, *pin;
	bool retry_health;
};
struct policy {
	char *channel, *window;
	unsigned int health_timeout;
	bool packages, os, daily_packages;
};
struct checks {
	bool os, packages;
	const char *package_schedule;
};
struct adoption {
	const char *profile;
	char *const *options;
	size_t count;
	bool check_only;
};
enum install_kind { PLAN_SETS, LOCAL_KERNEL, SIGNED_PROFILE };
struct hardware {
	const char *transition, *review;
	const struct adoption *adopt;
	struct eu_json *profile, *receipt;
	const struct eu_json *target;
	const char *name, *commit;
	int64_t generation;
	bool custom, single;
};
struct consent {
	bool yes, foreign;	/* -y and --overwrite-foreign */
	bool automatic;		/* the update service */
	bool overwrite_foreign;	/* pass the option to the installer */
	bool refused;		/* nothing was written */
	const char *command;	/* the command that allows the overwrite */
	const char *reason;	/* why the slot stays unchanged */
};
extern struct consent consent;
struct slots {
	char running[2], confirmed[2], next[2], prepared[2], digest[65];
	bool trial;
};
const char *text_field(const struct eu_json *, const char *);
int64_t int_field(const struct eu_json *, const char *);
struct eu_json *read_record(const char *, bool);
struct eu_json *load_ui(void);
/* Add the revisions of the running kernel and of the recorded modules. */
void add_revision(struct eu_json *);
void report(const char *, const char *);
void history(const char *, const char *);
void fail(const char *) __attribute__((__noreturn__));
void checkpoint(void);
unsigned int health_timeout(const char *);
void trial_health(const char *, unsigned int);
void trusted(const char *, bool);
void read_policy(struct policy *);
bool window_open(const char *, time_t);
bool reboot_policy(const char *, bool, const char *, time_t);
const char *kernel_mode(const struct eu_json *);
bool handoff_inputs(const struct eu_json *, const struct eu_json *,
		    const struct eu_json *, const char *);
void handoff(void);
void load_hardware(struct hardware *);
void slot_status(struct slots *);
bool slot_consent(const struct slots *);
bool profile_consent(const struct release *, const char *,
    const struct eu_json *);
void rollback(const struct slots *, const struct hardware *);
bool rollback_consent(const struct eu_json *, const char *);
bool reconcile(const struct slots *, const struct hardware *, bool, unsigned int);
void slot_healthy(void);
void prepare(const struct slots *, const char *, const char *, enum install_kind, int64_t, bool,
	     const struct request *, const char *);
bool daily_due(const char *, const char *, const char *, time_t);
void daily_checked(const char *, const char *, const char *, time_t);
struct checks schedule_checks(const struct policy *, const struct hardware *,
			      bool, bool, time_t);
void adopt_cycle(const struct policy *, const struct adoption *);
void adopt_install(const struct hardware *);
void release_cycle(const struct slots *, const struct hardware *, const struct policy *,
		   bool, bool, bool, const struct request *);
#endif
