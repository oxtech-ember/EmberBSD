/* SPDX-License-Identifier: BSD-2-Clause */
/* Serve an archived release to the production verifier without network I/O. */
#include <sys/types.h>

#include <assert.h>
#include <fetch.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "local.h"
#include "package.h"
#include "verify.h"

#define ORIGIN "https://catalog.invalid"
#define REPO "netbsd-amd64"
#define CATALOG REPO "/catalog.json"
#define WITHDRAWALS REPO "/withdrawals.json"

struct fetchIO {
	FILE *file;
};

int fetchTimeout, fetchLastErrCode;
static const char *snapshot;
static const char *catalog_replacement, *withdrawal_replacement;
static time_t archived_time;
static int resume_case, resumes;

time_t
archived_clock(time_t *out)
{
	if (out)
		*out = archived_time;
	return archived_time;
}

fetchIO *
fetchGetURL(const char *url, const char *flags)
{
	assert(eu_equal(flags, "Ad"));
	assert(strncmp(url, ORIGIN "/", sizeof(ORIGIN "/") - 1) == 0);
	const char *leaf = strrchr(url, '/') + 1;
	char *path = NULL;
	FILE *file;

	const char *replacement = eu_equal(leaf, "catalog.json") ? catalog_replacement :
	    eu_equal(leaf, "withdrawals.json") ? withdrawal_replacement : NULL;
	if (eu_equal(leaf, "archive.tgz")) {
		file = tmpfile();
		assert(file && fputs("abc", file) >= 0);
		rewind(file);
	} else if (replacement) {
		file = tmpfile();
		assert(file && fputs(replacement, file) >= 0);
		rewind(file);
	} else {
		bool envelope = eu_equal(leaf, "current.p7m") ||
		    eu_equal(leaf, "release.p7m");
		assert(envelope || eu_equal(leaf, "catalog.json") ||
		    eu_equal(leaf, "pkg_summary.gz") || eu_equal(leaf, "withdrawals.json"));
		assert(asprintf(&path, "%s/%s%s", snapshot,
		    envelope ? "" : REPO "/", leaf) >= 0);
		file = fopen(path, "rb");
		free(path);
		assert(file);
	}
	fetchIO *stream = malloc(sizeof(*stream));
	assert(stream);
	stream->file = file;
	return stream;
}

struct url *
fetchParseURL(const char *url)
{
	assert(strstr(url, "/archive.tgz"));
	return calloc(1, sizeof(struct url));
}

void
fetchFreeURL(struct url *url)
{
	free(url);
}

fetchIO *
fetchXGet(struct url *url, struct url_stat *st, const char *flags)
{
	assert(eu_equal(flags, "Ad") && url->offset == 3 && url->length == 0);
	resumes++;
	if (resume_case == 3 && resumes == 1) {
		fetchLastErrCode = FETCH_TIMEOUT;
		return NULL;
	}
	fetchIO *stream = malloc(sizeof(*stream));
	assert(stream);
	stream->file = tmpfile();
	assert(stream->file);
	assert(fputs(resume_case == 2 ? "xyz" : "def", stream->file) >= 0);
	rewind(stream->file);
	st->size = 6;
	url->length = 3;
	if (resume_case == 1)
		url->offset = 0;
	if (resume_case == 4)
		st->size++;
	if (resume_case == 5)
		url->length++;
	return stream;
}

ssize_t
fetchIO_read(fetchIO *stream, void *buf, size_t len)
{
	size_t n = fread(buf, 1, len, stream->file);
	return ferror(stream->file) ? -1 : (ssize_t)n;
}

void
fetchIO_close(fetchIO *stream)
{
	assert(fclose(stream->file) == 0);
	free(stream);
}

static struct artifact *
at_path(struct delivery *d, const char *path)
{
	for (size_t i = 0; i < d->release.count; i++)
		if (eu_equal(d->release.items[i].path, path))
			return d->release.items + i;
	abort();
}

static bool
includes(const struct packages *p, const char *artifact)
{
	for (size_t i = 0; i < p->count; i++)
		if (eu_equal(p->list[i].artifact->id, artifact))
			return true;
	return false;
}

/* Substitute content in a synthetic fixture beyond the CMS trust boundary. */
static void
replace(struct artifact *artifact, const char *content, char sha[65])
{
	artifact->size = strlen(content);
	assert(eu_digest(content, (size_t)artifact->size, sha) == 0);
	artifact->sha = sha;
}

static void
test_archive(struct delivery *d, const struct artifact *catalog)
{
	char path[] = "./archive.XXXXXX", digest[65];
	struct artifact item = *catalog;
	int fd = mkstemp(path);
	assert(fd != -1 && close(fd) == 0 && unlink(path) == 0);
	item.kind = "target-package";
	item.path = "target/archive.tgz";
	replace(&item, "abcdef", digest);
	for (resume_case = 0; resume_case < 6; resume_case++) {
		resumes = 0;
		int result = eu_payload(d, &item, path, NULL, NULL);
		assert(resumes == (resume_case == 3 ? 2 : 1));
		if (resume_case == 0 || resume_case == 3) {
			char actual[65];
			assert(result == 0 && file_sha(path, actual) == 0);
			assert(eu_equal(actual, digest) && unlink(path) == 0);
		} else {
			assert(result < 0 && access(path, F_OK) == -1);
		}
	}
}

int
main(int argc, char **argv)
{
	assert(argc == 3);
	snapshot = argv[2];
	unsigned char *pointer = malloc(EU_MAX_CMS);
	assert(pointer);
	fetchIO *stream = fetchGetURL(ORIGIN "/current.p7m", "Ad");
	ssize_t len = fetchIO_read(stream, pointer, EU_MAX_CMS);
	assert(len > 0 && len < EU_MAX_CMS);
	fetchIO_close(stream);
	struct eu_json *channel = eu_cms_json(pointer, (size_t)len, argv[1]);
	free(pointer);
	assert(channel);
	archived_time = (time_t)eu_get(channel, "issued_at")->integer;
	eu_json_free(channel);

	struct delivery delivery;
	assert(eu_snapshot(&delivery, ORIGIN, "current", argv[1]) == NULL);
	struct artifact *cat = at_path(&delivery, CATALOG);
	struct artifact *withdrawals = at_path(&delivery, WITHDRAWALS);
	test_archive(&delivery, cat);
	const struct eu_json *target = cat->target;
	struct packages packages;
	assert(eu_package_index(&delivery, target, &packages) == 0);
	assert(eu_equal(eu_string(eu_get(packages.catalog, "schema")),
	    "emberbsd.packages.v1"));
	size_t active_count = packages.count;
	assert(active_count > 0);
	size_t inactive_count = 0;
	for (size_t i = 0; i < delivery.release.count; i++) {
		const struct artifact *item = delivery.release.items + i;
		if (eu_equal(item->kind, "target-package") &&
		    eu_target_match(item->target, target) && !includes(&packages, item->id))
			inactive_count++;
	}
	assert(inactive_count > 0);

	/* Check every authentic withdrawal, including entries omitted from v1. */
	unsigned char *withdrawn_data;
	size_t n;
	assert(eu_payload(&delivery, withdrawals, NULL, &withdrawn_data, &n) == 0);
	struct eu_json *withdrawn = eu_json_parse(withdrawn_data, n);
	assert(withdrawn && eu_get(withdrawn, "artifacts")->child);
	free(withdrawn_data);
	for (const struct eu_json *item = eu_get(withdrawn, "artifacts")->child;
	    item; item = item->next) {
		const char *id = eu_string(eu_get(item, "id"));
		const struct artifact *artifact = eu_artifact(&delivery.release, id);
		if (artifact && eu_equal(artifact->sha, eu_string(eu_get(item, "sha256"))))
			assert(!includes(&packages, id));
	}
	eu_json_free(withdrawn);

	/* Select a real runtime provider and one of its consumers. */
	const struct artifact *consumer = NULL, *provider = NULL;
	for (size_t i = 0; i < packages.count; i++) {
		const struct artifact *item = packages.list[i].artifact;
		if (item->deps->child) {
			consumer = item;
			provider = eu_artifact(&delivery.release, item->deps->child->text);
			break;
		}
	}
	assert(consumer && provider && includes(&packages, provider->id));
	eu_packages_free(&packages);
	printf("Verified signed v1 snapshot: %zu active, %zu outside catalog\n",
	    active_count, inactive_count);

	unsigned char *catalog_data;
	assert(eu_payload(&delivery, cat, NULL, &catalog_data, &n) == 0);
	char *fixture = strndup((char *)catalog_data, n);
	free(catalog_data);
	assert(fixture);
	char *version = strstr(fixture, "emberbsd.packages.v1");
	assert(version);
	version += sizeof("emberbsd.packages.v1") - 2;

	/* A schema edit with the original signed hash cannot reach the decoder. */
	*version = '2';
	catalog_replacement = fixture;
	assert(eu_package_index(&delivery, target, &packages) < 0);

	/* Even authenticated catalog bytes must name a recognized schema. */
	struct artifact original_catalog = *cat;
	char digest[65];
	*version = '3';
	replace(cat, fixture, digest);
	assert(eu_package_index(&delivery, target, &packages) < 0);
	*version = '2';
	replace(cat, fixture, digest);
	assert(eu_package_index(&delivery, target, &packages) == 0);
	assert(packages.count == active_count);
	eu_packages_free(&packages);

	/* Either schema must filter an exact withdrawal and its consumers. */
	char *block = NULL, withdrawal_sha[65];
	assert(asprintf(&block, "{\"schema\":\"emberbsd.withdrawals.v1\",\"artifacts\":["
	    "{\"id\":\"%s\",\"sha256\":\"%s\"}]}", provider->id, provider->sha) >= 0);
	withdrawal_replacement = block;
	assert(eu_package_index(&delivery, target, &packages) < 0);
	const char *unknown_withdrawal =
	    "{\"schema\":\"emberbsd.withdrawals.v2\",\"artifacts\":[]}";
	withdrawal_replacement = unknown_withdrawal;
	replace(withdrawals, unknown_withdrawal, withdrawal_sha);
	assert(eu_package_index(&delivery, target, &packages) < 0);
	withdrawal_replacement = block;
	replace(withdrawals, block, withdrawal_sha);
	for (unsigned version_number = 1; version_number <= 2; version_number++) {
		if (version_number == 1) {
			*cat = original_catalog;
			catalog_replacement = NULL;
		} else {
			catalog_replacement = fixture;
			replace(cat, fixture, digest);
		}
		assert(eu_package_index(&delivery, target, &packages) == 0);
		assert(packages.count < active_count);
		assert(!includes(&packages, provider->id) && !includes(&packages, consumer->id));
		eu_packages_free(&packages);
	}
	free(block);
	free(fixture);
	eu_snapshot_free(&delivery);
	return 0;
}
