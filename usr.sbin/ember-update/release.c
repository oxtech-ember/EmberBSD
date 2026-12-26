/* SPDX-License-Identifier: BSD-2-Clause */
#include <sys/stat.h>
#include <dirent.h>
#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <unistd.h>
#include "control.h"
#include "package.h"
#include "setdelta.h"
#include "store.h"
#include "verify.h"
#include "transition.h"

static void
persist(const char *name, struct eu_json *doc)
{
	if (!preview && eu_save(name, doc, 0600) < 0)
		fail("cannot store signed release floor");
	eu_json_free(doc);
}

static void
channel_floor(const struct delivery *d)
{
	char path[PATH_MAX];
	if (snprintf(path, sizeof(path), DATABASE "/channel-%s.json", d->channel) >=
	    (int)sizeof(path))
		fail("channel name is too long");
	struct eu_json *seen = read_record(path, true);
	if (seen) {
		int64_t issued = int_field(seen, "issued_at");
		const char *digest = text_field(seen, "sha256");
		if (issued <= 0 || !eu_hash(digest, 64) || d->ref.issued < issued ||
		    (d->ref.issued == issued && !eu_equal(digest, d->ref.sha)))
			fail("signed channel is older than the saved release or "
			     "conflicts with it");
		eu_json_free(seen);
	}
	seen = eu_new(EU_OBJECT);
	eu_put(seen, "issued_at", eu_int(d->ref.issued));
	eu_put(seen, "sha256", eu_text(d->ref.sha));
	persist(path, seen);
}

/* A different profile must start above every floor of the current one. */
static void
switch_floor(const struct hardware *h, int64_t generation)
{
	const char *files[] = {DATABASE "/os-seen.json", DATABASE "/os-bad.json"};
	const char *from = text_field(h->receipt, "profile");
	char path[PATH_MAX];
	if (snprintf(path, sizeof(path), DATABASE "/tried-%s.json", h->name) >=
	    (int)sizeof(path))
		fail("profile name is too long");
	struct eu_json *tried = read_record(path, true);
	if (tried && (!eu_equal(text_field(tried, "profile"), h->name) ||
	    int_field(tried, "generation") < 1 || generation <= int_field(tried, "generation")))
		fail("profile generation already tried from this root");
	eu_json_free(tried);
	/* Recover a trial if the previous controller stopped after EFI arm. */
	struct eu_json *attempt = read_record(ATTEMPT, true);
	if (attempt && eu_get(attempt, "switch_profile") &&
	    eu_equal(h->name, text_field(attempt, "switch_profile")) &&
	    generation <= int_field(attempt, "switch_generation"))
		fail("profile generation already attempted from this root");
	eu_json_free(attempt);
	if (generation <= h->generation)
		fail("profile switch needs a newer signed OS");
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		struct eu_json *v = read_record(files[i], true);
		if (!v)
			continue;
		int64_t last = int_field(v, "generation");
		if (!eu_equal(from, text_field(v, "profile")) || last < 0 ||
		    (i == 0 && !eu_hash(text_field(v, "sha256"), 64)) ||
		    generation <= last)
			fail("profile switch conflicts with a previous OS generation");
		eu_json_free(v);
	}
}

static void
seen_path(const struct hardware *h, char *path, size_t n)
{
	if (snprintf(path, n, DATABASE "/os-seen%s%s.json",
	    h->transition ? "-" : "", h->transition ? h->name : "") >= (int)n)
		fail("OS profile name is too long");
}

static int64_t
os_floor(const struct hardware *h, const struct artifact *head,
	 const struct os_update *u)
{
	char path[PATH_MAX];
	if (h->transition)
		switch_floor(h, u->generation);
	seen_path(h, path, sizeof(path));
	struct eu_json *seen = read_record(path, true);
	char commitment[65], input[(OS_ROLES + 1) * 64 + 1];
	char *end = input;
	memcpy(end, head->sha, 64);
	end += 64;
	for (int i = 0; i < OS_ROLES; i++)
		if (u->member[i]) {
			memcpy(end, u->member[i]->sha, 64);
			end += 64;
		}
	if (eu_digest(input, (size_t)(end - input), commitment) < 0)
		fail("cannot identify signed OS payloads");
	if (u->generation < h->generation)
		fail("signed OS generation precedes the installed OS");
	if (u->generation == h->generation && h->generation > 0) {
		char installed[65];
		if (file_sha(RECEIPT, installed) < 0 || !eu_equal(head->sha, installed))
			fail("published OS descriptor conflicts with the installed "
			     "generation");
	}
	if (seen) {
		int64_t highest = int_field(seen, "generation");
		if (!eu_equal(h->name, text_field(seen, "profile")) ||
		    !eu_hash(text_field(seen, "sha256"), 64) || highest < 1 ||
		    u->generation < highest ||
		    (u->generation == highest &&
		     !eu_equal(text_field(seen, "sha256"), commitment)))
			fail("signed OS set conflicts with the previously observed "
			     "generation");
		eu_json_free(seen);
	}
	seen = eu_new(EU_OBJECT);
	eu_put(seen, "profile", eu_text(h->name));
	eu_put(seen, "generation", eu_int(u->generation));
	eu_put(seen, "sha256", eu_text(commitment));
	persist(path, seen);
	if (h->transition)
		return h->generation;
	struct eu_json *bad = read_record(DATABASE "/os-bad.json", true);
	int64_t floor = h->generation;
	if (bad) {
		int64_t failed = int_field(bad, "generation");
		if (failed < 0 || !eu_equal(text_field(bad, "profile"), h->name))
			fail("invalid rejected OS generation");
		if (failed > floor)
			floor = failed;
		eu_json_free(bad);
	}
	return floor;
}

/* Pin each reviewed file on both sides. A review cannot specify new data. */
static struct eu_json *
read_review(const char *file)
{
	struct eu_json *review = file ? read_record(file, false) : eu_new(EU_OBJECT);
	if (file && !review->child)
		fail("empty configuration review");
	for (const struct eu_json *p = review->child; p; p = p->next) {
		char path[PATH_MAX], digest[65];
		if (strncmp(p->key, "etc/", 4) || strstr(p->key, "//") ||
		    strstr(p->key, "/.") || !eu_fields(p, "local release") ||
		    !eu_hash(text_field(p, "local"), 64) ||
		    !eu_hash(text_field(p, "release"), 64) ||
		    snprintf(path, sizeof(path), "/%s", p->key) >= (int)sizeof(path))
			fail("invalid configuration review");
		trusted(path, false);
		if (file_sha(path, digest) < 0 || !eu_equal(digest, text_field(p, "local")))
			fail("a reviewed configuration file has changed");
	}
	return review;
}

static void
write_descriptor(const unsigned char *raw, size_t n)
{
	const char *path = INCOMING "/update.json";
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (fd < 0)
		fail("cannot create staging OS descriptor");
	for (size_t used = 0; used < n;) {
		ssize_t count = write(fd, raw + used, n - used);
		if (count < 0 && errno == EINTR)
			continue;
		if (count <= 0)
			fail("cannot write staging OS descriptor");
		used += (size_t)count;
	}
	if (fsync(fd) < 0 || close(fd) < 0)
		fail("cannot save staging OS descriptor");
}

static void
drop_stage(void)
{
	const char *args[] = {"/bin/rm", "-rf", INCOMING, NULL};
	(void)eu_run(args, NULL, 0);
}

static void
clean_stage(void)
{
	const char *args[] = {"/bin/rm", "-rf", INCOMING, NULL};
	if (eu_run(args, NULL, 0) < 0)
		fail("cannot remove the previous download stage");
}

static struct eu_json *
make_plan(const struct hardware *h, const struct os_update *u,
	  const struct artifact *head, const struct packages *pkgs)
{
	struct eu_json *plan = eu_new(EU_OBJECT), *target = eu_new(EU_OBJECT),
		       *items = eu_new(EU_ARRAY);
	eu_put(plan, "schema", eu_text(PLAN));
	eu_put(plan, "profile", eu_text(h->name));
	const char *keys[] = {"arch", "triplet", "abi", "runtime"};
	for (size_t i = 0; i < 4; i++)
		eu_put(target, keys[i], eu_text(text_field(h->target, keys[i])));
	eu_put(plan, "target", target);
	eu_put(plan, "os_generation", eu_int(head ? u->generation : h->generation));
	eu_put(plan, "os_commit", eu_text(head ? u->commit : h->commit));
	eu_put(plan, "os_update_sha256", eu_text(head ? head->sha : NULL));
	eu_put(plan, "packages", items);
	for (size_t i = 0; i < pkgs->updates; i++) {
		const struct package *p = pkgs->order[i];
		struct eu_json *item = eu_new(EU_OBJECT);
		eu_put(item, "name", eu_text(p->name));
		if (p->manual)
			eu_put(item, "manual", eu_bool(true));
		eu_put(item, "sha256", eu_text(p->artifact->sha));
		eu_put(item, "size", eu_int(p->artifact->size));
		eu_append(items, item);
	}
	return plan;
}

struct source {
	const struct delivery *delivery;
	const struct artifact *pack;
};

static int
fetch_range(void *cookie, uint64_t offset, uint64_t length,
	    int (*sink)(void *, const unsigned char *, size_t), void *context)
{
	const struct source *s = cookie;
	return eu_range(s->delivery, s->pack, offset, length, sink, context);
}

/* A delta artifact accompanies one set of the same release and target. */
static const struct artifact *
companion(const struct delivery *d, const struct artifact *set, const char *kind)
{
	char id[512];
	if (snprintf(id, sizeof(id), "%s-delta-%s", set->id, kind) >= (int)sizeof(id))
		return NULL;
	const struct artifact *a = eu_artifact(&d->release, id);
	const char *arch = a ? eu_string(eu_get(a->target, "arch")) : NULL;
	if (!a || !eu_equal(a->kind, "os-set") ||
	    !eu_equal(arch, eu_string(eu_get(set->target, "arch"))) ||
	    a->deps->child || a->size <= 0)
		return NULL;
	return a;
}

static struct eu_json *
copy_json(const struct eu_json *v)
{
	struct eu_json *copy = calloc(1, sizeof(*copy)), **end;

	if (copy == NULL)
		fail("out of memory");
	copy->type = v->type;
	copy->integer = v->integer;
	if ((v->key != NULL && (copy->key = strdup(v->key)) == NULL) ||
	    (v->text != NULL && (copy->text = strdup(v->text)) == NULL))
		fail("out of memory");
	end = &copy->child;
	for (const struct eu_json *n = v->child; n != NULL; n = n->next) {
		*end = copy_json(n);
		end = &(*end)->next;
	}
	return copy;
}

/*
 * The slots of the update service are a choice of this machine.  A published
 * profile does not name them, so a profile switch keeps the local list.
 */
static void
keep_service_slots(const struct eu_json *old, struct eu_json *next)
{
	const struct eu_json *list = eu_get(old, "service_slots");
	struct eu_json **end;

	if (list == NULL || next->type != EU_OBJECT ||
	    eu_get(next, "service_slots") != NULL)
		return;
	for (end = &next->child; *end != NULL; end = &(*end)->next)
		continue;
	*end = copy_json(list);
}

/* A delta is optional: an unexpected directory only disables it. */
static bool
private_directory(const char *path)
{
	struct stat st;

	return lstat(path, &st) == 0 && S_ISDIR(st.st_mode) &&
	    st.st_uid == 0 && (st.st_mode & 022) == 0;
}

/* The pack blocks of one release; other releases cannot use them. */
static const char *
delta_cache(const struct artifact *pack)
{
	static char path[PATH_MAX];
	/* The base system does not have /var/cache. */
	const char *dirs[] = {"/var/cache", "/var/cache/ember-update", DELTA_CACHE};
	for (size_t i = 0; i < 3; i++) {
		if (mkdir(dirs[i], i ? 0700 : 0755) < 0 && errno != EEXIST)
			return NULL;
		if (!private_directory(dirs[i]))
			return NULL;
	}
	if (snprintf(path, sizeof(path), DELTA_CACHE "/%s", pack->sha) >=
	    (int)sizeof(path))
		return NULL;
	return path;
}

static void
drop_delta_cache(void)
{
	const char *args[] = {"/bin/rm", "-rf", DELTA_CACHE, NULL};
	(void)eu_run(args, NULL, 0);
}

/* Remove the blocks that this release cannot use; they only take space. */
static void
prune_delta_cache(const struct delivery *d, const struct os_update *os)
{
	char path[PATH_MAX];
	struct dirent *e;
	DIR *dir;

	if (!private_directory(DELTA_CACHE) ||
	    (dir = opendir(DELTA_CACHE)) == NULL)
		return;
	while ((e = readdir(dir)) != NULL) {
		bool wanted = !strcmp(e->d_name, ".") ||
		    !strcmp(e->d_name, "..");
		for (size_t i = 0; !wanted && os != NULL && i < OS_ROLES; i++) {
			const struct artifact *pack = os->member[i] != NULL ?
			    companion(d, os->member[i], "pack") : NULL;
			wanted = pack != NULL && eu_equal(e->d_name, pack->sha);
		}
		if (wanted || snprintf(path, sizeof(path), DELTA_CACHE "/%s",
		    e->d_name) >= (int)sizeof(path))
			continue;
		const char *args[] = {"/bin/rm", "-rf", path, NULL};
		(void)eu_run(args, NULL, 0);
	}
	(void)closedir(dir);
}

/*
 * Rebuild one set from the running system.  False selects the full archive.
 * A transport failure after some data stops the update and keeps the data.
 * LATER is the size of the downloads that follow this set.
 */
static bool
delta_set(const struct delivery *d, const struct hardware *h,
	  const struct artifact *set, const char *role, uint64_t later)
{
	const struct artifact *index = companion(d, set, "index");
	const struct artifact *pack = companion(d, set, "pack");
	struct source source = {d, pack};
	unsigned char *data = NULL;
	char output[PATH_MAX];
	size_t n = 0;

	/* The etc set is small and stays as the record of the defaults. */
	if (!index || !pack || eu_equal(role, "etc") || index->size >= set->size ||
	    index->size > EU_MAX_CONTENT)
		return false;
	const char *cache = delta_cache(pack);
	if (!cache) {
		syslog(LOG_WARNING, "OS set %s: no delta cache; "
		    "fetching the full archive", role);
		return false;
	}
	if (eu_payload(d, index, NULL, &data, &n) < 0) {
		/* The archive reports a lost network itself. */
		checkpoint();
		syslog(LOG_WARNING, "OS set %s: no delta index; "
		    "fetching the full archive", role);
		return false;
	}
	snprintf(output, sizeof(output), INCOMING "/%s.tar.gz", role);
	struct delta_job job = {
		.fetch = fetch_range,
		.context = &source,
		.set_sha = set->sha,
		.set_size = (uint64_t)set->size,
		.role = role,
		.module_directory = eu_string(eu_get(h->profile, "module_directory")),
		.root = "",
		.cache = cache,
		.output = output,
		.stop = &stopping,
		/*
		 * Leave room for the downloads that follow, and for the logs
		 * and state of the running system.
		 */
		.reserve = later + (32U << 20),
	};
	int result = eu_delta_apply(&job, data, n);
	free(data);
	if (result == DELTA_FAILED) {
		checkpoint();
		/* Nothing arrived: the server may never deliver the pack. */
		if (job.stats.downloaded)
			fail("OS delta download failed; "
			    "the next attempt continues it");
	}
	if (result != DELTA_DONE) {
		if (job.stats.no_space) {
			const char *args[] = {"/bin/rm", "-rf", cache, NULL};
			(void)eu_run(args, NULL, 0);
		}
		syslog(LOG_NOTICE, "OS set %s: %s; fetching the full archive", role,
		    job.stats.no_space ? "not enough free space for the delta" :
		    "no usable delta");
		return false;
	}
	syslog(LOG_NOTICE, "OS set %s: received %" PRIu64 " of %" PRId64 " bytes; "
	    "files local %u, patched %u, fetched %u", role,
	    (uint64_t)index->size + job.stats.downloaded, set->size,
	    job.stats.local, job.stats.patched, job.stats.whole);
	return true;
}

static void
stage(const struct delivery *d, const struct hardware *h,
      const struct artifact *head, const unsigned char *raw,
      size_t len, const struct os_update *os, const struct packages *packages)
{
	char path[PATH_MAX];
	uint64_t later = 0;

	prune_delta_cache(d, head ? os : NULL);
	for (size_t i = 0; i < packages->updates; i++)
		later += (uint64_t)packages->order[i]->artifact->size;
	if (head) {
		write_descriptor(raw, len);
		for (size_t i = 0; i < OS_ROLES; i++)
			if (os->member[i])
				later += (uint64_t)os->member[i]->size;
		for (size_t i = 0; i < OS_ROLES; i++) {
			if (!os->member[i])
				continue;
			checkpoint();
			later -= (uint64_t)os->member[i]->size;
			/* A new or single root holds no copy to start from. */
			if (!h->adopt && !h->single &&
			    delta_set(d, h, os->member[i], os_role[i], later))
				continue;
			snprintf(path, sizeof(path), INCOMING "/%s.tar.xz", os_role[i]);
			if (eu_payload(d, os->member[i], path, NULL, NULL) < 0)
				fail("OS set download failed verification");
		}
	}
	if (mkdir(INCOMING "/packages", 0700) < 0)
		fail("cannot create package stage");
	for (size_t i = 0; i < packages->updates; i++) {
		const struct package *p = packages->order[i];
		checkpoint();
		if (snprintf(path, sizeof(path), INCOMING "/packages/%s.tgz",
			     p->name) >= (int)sizeof(path) ||
		    eu_payload(d, p->artifact, path, NULL, NULL) < 0)
			fail("package archive download failed verification");
	}
}

/*
 * True if the signed channel has a newer OS for this profile.  An install does
 * not install an OS; it uses this only to explain a package that it cannot find.
 */
static bool
newer_os(const struct delivery *d, const struct hardware *h)
{
	char id[256];
	struct os_update os = {0};
	unsigned char *raw = NULL;
	struct eu_json *desc = NULL;
	size_t n;
	bool newer = false;

	if (snprintf(id, sizeof(id), "os-update-%s", h->name) >= (int)sizeof(id))
		return false;
	const struct artifact *head = eu_artifact(&d->release, id);
	if (head && eu_equal(head->kind, "os-set") &&
	    eu_target_match(h->target, head->target) && head->size >= 1 &&
	    head->size <= 32768 && eu_payload(d, head, NULL, &raw, &n) >= 0 &&
	    (desc = eu_json_parse(raw, n)) != NULL &&
	    eu_os_update(desc, head, &d->release, h->name, h->target, &os))
		newer = os.generation > os_floor(h, head, &os);
	free(raw);
	eu_json_free(desc);
	return newer;
}

void
release_cycle(const struct slots *s, const struct hardware *h,
	      const struct policy *policy, bool apply, bool reboot,
	      bool automatic, const struct request *request)
{
	struct delivery d;
	struct os_update os = {0};
	struct packages pkgs = {0};
	const struct artifact *head = NULL;
	unsigned char *raw = NULL;
	struct eu_json *desc = NULL;
	size_t n = 0;
	char id[256];
	struct stat st;
	struct checks checks = schedule_checks(policy, h, automatic, request != NULL,
					       time(NULL));
	bool shared = eu_get(h->profile, "shared_data") != NULL;
	struct hardware dest;
	struct eu_json *next_profile = NULL, *review = NULL;
	if (h->transition) {
		if (automatic || request || reboot || h->adopt || !policy->os)
			fail("invalid profile switch operation");
		next_profile = read_record(h->transition, false);
		keep_service_slots(h->profile, next_profile);
		review = read_review(h->review);
		const char *name = text_field(next_profile, "profile");
		if (!eu_slug(name) || strlen(name) > 128 ||
		    !eu_profile_transition(h->profile, next_profile))
			fail("profile switch would change device settings");
		dest = *h;
		dest.name = name;
		dest.profile = next_profile;
		h = &dest;
	}
	if (h->adopt || h->transition) {
		/* A profile change installs only a verified OS. */
		checks.os = true;
		checks.packages = false;
		checks.package_schedule = NULL;
	}
	if (automatic && !checks.os && !checks.packages)
		return;
	if (shared && checks.package_schedule) {
		struct stat root;
		trusted("/data", true);
		if (stat("/", &root) < 0 || stat("/data", &st) < 0 ||
		    root.st_dev == st.st_dev)
			fail("shared package data is not mounted");
	}
	if (apply && lstat(INCOMING, &st) == 0)
		clean_stage();
	trusted(ANCHOR, false);
	checkpoint();
	report("checking", NULL);
	const char *error = eu_snapshot(&d, ORIGIN, policy->channel, ANCHOR);
	if (error != NULL)
		fail(error);
	channel_floor(&d);
	checkpoint();
	if (checks.os) {
		if (snprintf(id, sizeof(id), "os-update-%s", h->name) >=
		    (int)sizeof(id))
			fail("invalid OS profile name");
		head = eu_artifact(&d.release, id);
		if (head) {
			if (!eu_equal(head->kind, "os-set") ||
			    !eu_target_match(h->target, head->target) ||
			    head->size < 1 || head->size > 32768 ||
			    eu_payload(&d, head, NULL, &raw, &n) < 0 ||
			    !(desc = eu_json_parse(raw, n)) ||
			    !eu_os_update(desc, head, &d.release, h->name, h->target,
					  &os))
				fail("OS update descriptor does not match profile or "
				     "signed set roles");
			const struct eu_json *roles = eu_get(h->profile, "sets");
			if (!roles || roles->type != EU_ARRAY)
				fail("device profile has no OS set selection");
			unsigned mask = 0;
			for (const struct eu_json *role = roles->child; role;
			     role = role->next) {
				unsigned i = 0;
				for (; i < OS_ROLES &&
				       !eu_equal(eu_string(role), os_role[i]);
				     i++)
					continue;
				if (i == OS_ROLES || !os.member[i] ||
				    (mask & (1U << i)))
					fail("OS update differs from profile set "
					     "selection");
				mask |= 1U << i;
			}
			for (unsigned i = 0; i < OS_ROLES; i++)
				if (os.member[i] && !(mask & (1U << i)))
					fail("OS update has an unexpected set role");
			if (os.generation <= os_floor(h, head, &os))
				head = NULL;
		}
	}
	/* The signed channel and any applicable descriptor have been checked. */
	if (automatic && checks.os && !head)
		daily_checked(OS_SCHEDULE, policy->channel, h->name, time(NULL));
	/* A workstation boots and confirms its OS before changing store applications. */
	if (checks.packages && !(head && shared)) {
		bool has_catalog = false;
		for (size_t i = 0; i < d.release.count; i++) {
			const struct artifact *a = d.release.items + i;
			if (eu_target_match(a->target, h->target) &&
			    eu_equal(a->kind, "package-index"))
				has_catalog = true;
		}
		if (request && !has_catalog)
			fail("this release has no package catalog for the target");
		if (has_catalog) {
			if (eu_package_index(&d, h->target, &pkgs) < 0)
				fail("signed package catalog or summary is invalid");
			store_cache(&d, h->target, &pkgs);
			if (eu_plan_packages(&pkgs, "/usr/pkg/pkgdb",
					     request ? request->root : NULL,
					     request ? request->pin : NULL) < 0)
				fail(request && !h->single && policy->os &&
				    !h->custom && newer_os(&d, h) ?
				    "the package is not available for the "
				    "installed system, and a newer OS is "
				    "published; run 'ember-update apply', restart, "
				    "then run 'ember-update install' again" :
				    request ? "requested package, version or "
					       "dependency plan is unavailable"
					     : "cannot select compatible installed "
					       "package upgrades");
		}
	}
	struct eu_json *available = eu_new(EU_OBJECT), *names = eu_new(EU_ARRAY);
	eu_put(available, "os_generation",
	       head ? eu_int(os.generation) : eu_new(EU_NULL));
	for (size_t i = 0; i < pkgs.updates; i++)
		eu_append(names, eu_text(pkgs.order[i]->name));
	eu_put(available, "packages", names);
	eu_put(ui, "available", available);
	eu_put(ui, "checked_at", eu_int(time(NULL)));
	eu_put(ui, "release_id", eu_text(d.ref.id));
	if ((h->adopt || h->transition) && !head)
		fail("no signed OS update is available for this profile");
	bool retry = request && request->retry_health;
	if (retry && (head || !pkgs.updates || automatic || h->single ||
	    h->transition || h->adopt || h->custom || reboot))
		fail("health repair requires a manual package installation");
	if (!head && !pkgs.updates) {
		report("idle", NULL);
		goto done;
	}
	report("available", NULL);
	if (!apply)
		goto done;
	checkpoint();
	/*
	 * Refuse and ask before the download and the first write to the slot.
	 * Adoption has its own explicit command.
	 */
	if (!h->single && !h->adopt &&
	    (!profile_consent(&d.release, h->name, h->target) ||
	     !slot_consent(s))) {
		consent.refused = true;
		report("available", consent.reason);
		goto done;
	}
	if (atexit(drop_stage) != 0)
		fail("cannot register staging cleanup");
	if (mkdir(INCOMING, 0700) < 0)
		fail("cannot create download stage");
	if (h->transition) {
		char path[PATH_MAX];
		seen_path(h, path, sizeof(path));
		struct eu_json *seen = read_record(path, false);
		if (eu_save(INCOMING "/profile.json", next_profile, 0644) < 0 ||
		    eu_save(INCOMING "/review.json", review, 0600) < 0 ||
		    eu_save(INCOMING "/os-seen.json", seen, 0600) < 0)
			fail("cannot stage the new profile and signed OS floor");
		eu_json_free(seen);
	}
	struct eu_json *plan = make_plan(h, &os, head, &pkgs);
	if (eu_save(INCOMING "/plan.json", plan, 0600) < 0)
		fail("cannot save verified install plan");
	eu_json_free(plan);
	char digest[65];
	if (file_sha(INCOMING "/plan.json", digest) < 0)
		fail("cannot identify verified install plan");
	struct eu_json *bad = read_record(ATTEMPT, true);
	bool same = bad && eu_equal(text_field(bad, "sha256"), digest);
	if (retry && (!same || !eu_equal(text_field(bad, "phase"), "failed") ||
	    !eu_equal(text_field(bad, "requested_root"), request->root) ||
	    !eu_equal(text_field(bad, "requested_pkgname"), request->pin) ||
	    int_field(bad, "os_generation") != 0))
		fail("health repair requires the exact failed application plan");
	if (same && !retry) {
		if (request)
			fail("this application plan already failed its boot trial");
		if (automatic && head)
			daily_checked(OS_SCHEDULE, policy->channel, h->name, time(NULL));
		report("idle", NULL);
		eu_json_free(bad);
		clean_stage();
		goto done;
	}
	eu_json_free(bad);
	report("preparing", NULL);
	stage(&d, h, head, raw, n, &os, &pkgs);
	if (time(NULL) >= d.ref.expires)
		fail("signed channel expired during download");
	if (h->single) {
		trusted(INSTALL, false);
		checkpoint();
		const char *args[] = {INSTALL, "packages", INCOMING, NULL};
		int status = eu_run(args, NULL, 0);
		for (size_t i = 0; i < pkgs.updates; i++) {
			if (eu_registered("/usr/pkg/pkgdb", pkgs.order[i]->name))
				history("confirmed", pkgs.order[i]->name);
			else
				status = -1;
		}
		if (status < 0)
			fail("package update stopped; the next check resumes from the "
			     "installed package database");
		eu_put(available, "packages", eu_new(EU_ARRAY));
		report("idle", NULL);
	} else if (h->adopt) {
		adopt_install(h);
	} else {
		struct request exact = {0};
		if (request) {
			exact.root = request->root;
			exact.retry_health = retry;
			for (size_t i = 0; i < pkgs.updates; i++)
				if (pkgs.order[i]->manual)
					exact.pin = pkgs.order[i]->name;
			if (!exact.pin)
				fail("cannot identify the requested package in the "
				     "prepared plan");
		}
		prepare(s, INCOMING, digest, h->transition ? SIGNED_PROFILE : PLAN_SETS,
			head ? os.generation : 0, reboot,
			request ? &exact : NULL, automatic && head ? policy->channel : NULL);
		if (head)
			drop_delta_cache();
	}
	/* A cleanup error must not turn an armed trial into a failed install. */
	if (h->transition)
		drop_stage();
	else
		clean_stage();
done:
	eu_json_free(next_profile);
	eu_json_free(review);
	if (checks.package_schedule)
		daily_checked(checks.package_schedule, policy->channel, h->name,
			      time(NULL));
	free(raw);
	eu_json_free(desc);
	eu_packages_free(&pkgs);
	eu_snapshot_free(&d);
}
