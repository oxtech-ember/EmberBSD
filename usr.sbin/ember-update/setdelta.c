/* SPDX-License-Identifier: BSD-2-Clause */
/* See setdelta.h for the format. */
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <openssl/evp.h>
#include <zlib.h>
#include <zstd.h>

#include "setdelta.h"

#define MAGIC "EBSDLT1\n"
#define MAX_INDEX (256U << 20)
#define MAX_FILE (128U << 20)
/*
 * A patch holds the old and the new file in memory.  Larger files come whole.
 * The largest file of the NetBSD 11.1 sets is the 87 MiB Mesa driver.
 */
#define MAX_PATCHED (96U << 20)
#define MIN_BLOCK 512U
#define MAX_BLOCK (1U << 20)
/* Read through a short hole instead of a new HTTP request. */
#define MERGE_GAP (64U << 10)

struct blob {
	uint64_t off;
	uint32_t len;
};

struct candidate {
	const unsigned char *path, *sha;
	size_t path_len;
	struct blob patch;
};

struct record {
	const unsigned char *data;	/* literal bytes, or the member name */
	size_t length;
	const unsigned char *sha;	/* NULL for a literal */
	uint64_t size;
	struct blob whole;
	const unsigned char *others, *others_end;
	unsigned count;
	int source;			/* SELF, WHOLE or a candidate */
};

enum { SELF = -2, WHOLE = -1 };

struct delta {
	struct delta_job *job;
	unsigned char *index;
	const unsigned char *tar_sha, *blocks;
	uint64_t tar_size, pack_size;
	uint32_t block_size, block_count;
	struct record *records;
	size_t count;
	unsigned char *have;		/* one byte for each verified block */
	ZSTD_DCtx *zstd;
	bool transport;			/* a fetch failed, not the data */
};

struct reader {
	const unsigned char *p, *end;
	bool bad;
};

static const unsigned char *
take(struct reader *r, size_t n)
{
	const unsigned char *p = r->p;
	if (r->bad || (size_t)(r->end - r->p) < n) {
		r->bad = true;
		return NULL;
	}
	r->p += n;
	return p;
}

static uint64_t
number(struct reader *r, unsigned bytes)
{
	const unsigned char *p = take(r, bytes);
	uint64_t v = 0;
	for (unsigned i = 0; p && i < bytes; i++)
		v |= (uint64_t)p[i] << (8 * i);
	return v;
}

static struct blob
blob(struct reader *r, const struct delta *d)
{
	struct blob b;
	b.off = number(r, 8);
	b.len = (uint32_t)number(r, 4);
	if (b.off > d->pack_size || b.len > d->pack_size - b.off ||
	    b.len > MAX_FILE + (MAX_FILE >> 8) + 1024)
		r->bad = true;
	return b;
}

static struct candidate
candidate(struct reader *r, const struct delta *d)
{
	struct candidate c;
	c.path_len = (size_t)number(r, 2);
	c.path = take(r, c.path_len);
	c.sha = take(r, 32);
	c.patch = blob(r, d);
	return c;
}

static int
hex_equal(const unsigned char *raw, const char *hex)
{
	static const char digit[] = "0123456789abcdef";
	if (!hex || strlen(hex) != 64)
		return 0;
	for (int i = 0; i < 32; i++)
		if (hex[2 * i] != digit[raw[i] >> 4] ||
		    hex[2 * i + 1] != digit[raw[i] & 15])
			return 0;
	return 1;
}

static int
hash_is(const void *data, size_t n, const unsigned char *want)
{
	unsigned char digest[EVP_MAX_MD_SIZE];
	unsigned len;
	return EVP_Digest(data, n, digest, &len, EVP_sha256(), NULL) == 1 &&
	    len == 32 && memcmp(digest, want, 32) == 0;
}

/* Walk the records once to check the bounds and once to store them. */
static size_t
records(struct delta *d, struct reader r, struct record *out)
{
	size_t n = 0;
	uint64_t total = 0;
	for (;;) {
		const unsigned char *type = take(&r, 1);
		struct record rec = {0};
		if (!type)
			return SIZE_MAX;
		if (*type == 'E')
			break;
		if (*type == 'L') {
			rec.length = (size_t)number(&r, 4);
			rec.data = take(&r, rec.length);
			total += rec.length;
		} else if (*type == 'F') {
			rec.length = (size_t)number(&r, 2);
			rec.data = take(&r, rec.length);
			rec.size = number(&r, 8);
			rec.sha = take(&r, 32);
			rec.whole = blob(&r, d);
			rec.count = (unsigned)number(&r, 1);
			rec.others = r.p;
			for (unsigned i = 0; i < rec.count && !r.bad; i++)
				(void)candidate(&r, d);
			rec.others_end = r.p;
			if (rec.size > MAX_FILE || !rec.whole.len)
				r.bad = true;
			total += rec.size;
		} else
			return SIZE_MAX;
		if (r.bad || total > d->tar_size)
			return SIZE_MAX;
		if (out)
			out[n] = rec;
		n++;
	}
	return r.p == r.end && total == d->tar_size ? n : SIZE_MAX;
}

static int
load_index(struct delta *d, const void *data, size_t size)
{
	unsigned long long content = ZSTD_getFrameContentSize(data, size);
	if (content == ZSTD_CONTENTSIZE_UNKNOWN ||
	    content == ZSTD_CONTENTSIZE_ERROR || content > MAX_INDEX || !content)
		return -1;
	if (!(d->index = malloc((size_t)content)))
		return -1;
	if (ZSTD_decompressDCtx(d->zstd, d->index, (size_t)content, data, size) !=
	    content)
		return -1;
	struct reader r = {d->index, d->index + content, false};
	const unsigned char *magic = take(&r, 8), *set = take(&r, 32);
	d->tar_size = number(&r, 8);
	d->tar_sha = take(&r, 32);
	d->pack_size = number(&r, 8);
	d->block_size = (uint32_t)number(&r, 4);
	d->block_count = (uint32_t)number(&r, 4);
	if (r.bad || memcmp(magic, MAGIC, 8) || !hex_equal(set, d->job->set_sha) ||
	    d->block_size < MIN_BLOCK || d->block_size > MAX_BLOCK ||
	    d->tar_size > (uint64_t)4 << 30 || d->pack_size > (uint64_t)4 << 30 ||
	    d->block_count !=
	    (d->pack_size + d->block_size - 1) / d->block_size)
		return -1;
	d->blocks = take(&r, (size_t)d->block_count * 32);
	if (r.bad || (d->count = records(d, r, NULL)) == SIZE_MAX || !d->count)
		return -1;
	d->records = calloc(d->count, sizeof(*d->records));
	d->have = calloc(d->block_count ? d->block_count : 1, 1);
	if (!d->records || !d->have)
		return -1;
	(void)records(d, r, d->records);
	return 0;
}

/*
 * Turn a member name into the file of the running system.  The boot set
 * keeps modules in one directory; the installed system has one for each.
 */
static int
local_path(const struct delta *d, const unsigned char *name, size_t n,
    char out[PATH_MAX])
{
	const struct delta_job *j = d->job;
	char rel[PATH_MAX];
	int used;
	if (!n || n >= sizeof(rel) || memchr(name, 0, n))
		return -1;
	memcpy(rel, name, n);
	rel[n] = 0;
	char *p = rel;
	while (p[0] == '.' && p[1] == '/')
		p += 2;
	for (const char *q = p;; q++) {
		size_t part = strcspn(q, "/");
		if (!part || (part == 1 && q[0] == '.') ||
		    (part == 2 && q[0] == '.' && q[1] == '.'))
			return -1;
		q += part;
		if (!*q)
			break;
	}
	size_t len = strlen(p);
	if (!strcmp(j->role, "boot") && !strncmp(p, "modules/", 8) && len > 13 &&
	    !strcmp(p + len - 5, ".kmod") && !strchr(p + 8, '/')) {
		if (!j->module_directory)
			return -1;
		used = snprintf(out, PATH_MAX, "%s/%s/%.*s/%s", j->root,
		    j->module_directory, (int)(len - 13), p + 8, p + 8);
	} else
		used = snprintf(out, PATH_MAX, "%s/%s", j->root, p);
	return used > 0 && used < PATH_MAX ? 0 : -1;
}

/* Read a regular file.  The hash tells whether it can be used. */
static unsigned char *
read_file(const char *path, const unsigned char *sha, size_t *size)
{
	struct stat st;
	unsigned char *buf = NULL;
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return NULL;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 0 ||
	    st.st_size > MAX_FILE)
		goto done;
	size_t length = (size_t)st.st_size, used = 0;
	if (!(buf = malloc(length ? length : 1)))
		goto done;
	while (used < length) {
		ssize_t got = read(fd, buf + used, length - used);
		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0)
			break;
		used += (size_t)got;
	}
	if (used != length || !hash_is(buf, length, sha)) {
		free(buf);
		buf = NULL;
	} else
		*size = length;
done:
	close(fd);
	return buf;
}

static unsigned char *
read_local(const struct delta *d, const unsigned char *name, size_t n,
    const unsigned char *sha, size_t *size)
{
	static const char *const image[] = { "netbsd.img", "netbsd.ub" };
	static const char *const slot[] = { "boot", "boot/os-b" };
	const struct delta_job *j = d->job;
	char path[PATH_MAX], plain[PATH_MAX];
	unsigned char *buf;
	if (local_path(d, name, n, path))
		return NULL;
	if ((buf = read_file(path, sha, size)) || strcmp(j->role, "boot"))
		return buf;
	/*
	 * A U-Boot board keeps the kernel image on the ESP, not in its root,
	 * one for each slot.  The hash picks the one of the old release.
	 */
	for (size_t i = 0; i < sizeof(image) / sizeof(image[0]); i++) {
		int used = snprintf(plain, sizeof(plain), "%s/%s", j->root,
		    image[i]);
		if (used < 0 || used >= PATH_MAX || strcmp(path, plain))
			continue;
		for (size_t k = 0; !buf && k < sizeof(slot) / sizeof(slot[0]);
		    k++) {
			used = snprintf(plain, sizeof(plain), "%s/%s/%s",
			    j->root, slot[k], image[i]);
			if (used > 0 && used < PATH_MAX)
				buf = read_file(plain, sha, size);
		}
		break;
	}
	return buf;
}

static size_t
block_length(const struct delta *d, uint32_t b)
{
	uint64_t at = (uint64_t)b * d->block_size;
	uint64_t left = d->pack_size - at;
	return left < d->block_size ? (size_t)left : d->block_size;
}

static int
block_name(const struct delta *d, uint32_t b, const char *suffix,
    char out[PATH_MAX])
{
	int n = snprintf(out, PATH_MAX, "%s/%u%s", d->job->cache, b, suffix);
	return n > 0 && n < PATH_MAX ? 0 : -1;
}

/* Read a cached block and check it.  A torn write reads as absent. */
static int
block_read(const struct delta *d, uint32_t b, unsigned char *buf)
{
	char path[PATH_MAX];
	size_t want = block_length(d, b), used = 0;
	if (block_name(d, b, "", path))
		return -1;
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return -1;
	while (used < want) {
		ssize_t got = read(fd, buf + used, want - used);
		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0)
			break;
		used += (size_t)got;
	}
	close(fd);
	return used == want && hash_is(buf, want, d->blocks + 32 * (size_t)b)
	    ? 0 : -1;
}

static int
block_save(const struct delta *d, uint32_t b, const unsigned char *buf)
{
	char path[PATH_MAX], temp[PATH_MAX];
	size_t want = block_length(d, b);
	if (block_name(d, b, "", path) || block_name(d, b, ".new", temp))
		return -1;
	int fd = open(temp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC,
	    0600);
	if (fd < 0)
		return -1;
	ssize_t wrote = write(fd, buf, want);
	if (close(fd) || wrote != (ssize_t)want || rename(temp, path)) {
		(void)unlink(temp);
		return -1;
	}
	return 0;
}

struct sink {
	struct delta *d;
	unsigned char *buf;
	uint32_t block, end;
	size_t used;
	bool failed;		/* wrong data or no room, not the transport */
};

static int
receive(void *cookie, const unsigned char *data, size_t n)
{
	struct sink *s = cookie;
	struct delta *d = s->d;
	if (d->job->stop && *d->job->stop)
		return -1;
	while (n) {
		if (s->block >= s->end)
			goto failed;
		size_t want = block_length(d, s->block), part = want - s->used;
		if (part > n)
			part = n;
		memcpy(s->buf + s->used, data, part);
		s->used += part;
		data += part;
		n -= part;
		d->job->stats.downloaded += part;
		if (s->used < want)
			continue;
		if (!hash_is(s->buf, want, d->blocks + 32 * (size_t)s->block) ||
		    block_save(d, s->block, s->buf))
			goto failed;
		d->have[s->block++] = 1;
		s->used = 0;
	}
	return 0;
failed:
	s->failed = true;
	return -1;
}

/* Get the blocks [first, end) into the cache. */
static int
download(struct delta *d, uint32_t first, uint32_t end)
{
	struct sink s = {.d = d, .block = first, .end = end};
	uint64_t off = (uint64_t)first * d->block_size;
	uint64_t len = (uint64_t)(end - first - 1) * d->block_size +
	    block_length(d, end - 1);
	if (!(s.buf = malloc(d->block_size)))
		return -1;
	int rc = d->job->fetch(d->job->context, off, len, receive, &s);
	if (rc == 0 && s.block != end)
		rc = -1;
	if (rc && !s.failed)
		d->transport = true;
	free(s.buf);
	return rc;
}

/* Return a frame of the pack. */
static unsigned char *
frame(struct delta *d, struct blob b)
{
	if (!b.len)
		return NULL;
	uint32_t first = (uint32_t)(b.off / d->block_size);
	uint32_t end = (uint32_t)((b.off + b.len - 1) / d->block_size) + 1;
	unsigned char *out = malloc(b.len), *buf = malloc(d->block_size);
	if (!out || !buf)
		goto failed;
	for (uint32_t i = first; i < end; i++) {
		if (block_read(d, i, buf)) {
			d->have[i] = 0;
			if (download(d, i, i + 1) || block_read(d, i, buf))
				goto failed;
		}
		uint64_t at = (uint64_t)i * d->block_size;
		size_t from = b.off > at ? (size_t)(b.off - at) : 0;
		size_t to = block_length(d, i);
		if (at + to > b.off + b.len)
			to = (size_t)(b.off + b.len - at);
		memcpy(out + (at + from - b.off), buf + from, to - from);
	}
	free(buf);
	return out;
failed:
	free(buf);
	free(out);
	return NULL;
}

/* Decompress one frame of exactly SIZE bytes with the required hash. */
static unsigned char *
expand(struct delta *d, struct blob b, const unsigned char *prefix,
    size_t prefix_size, uint64_t size, const unsigned char *sha)
{
	unsigned char *in = frame(d, b), *out = NULL;
	if (!in || !(out = malloc(size ? (size_t)size : 1)))
		goto failed;
	(void)ZSTD_DCtx_reset(d->zstd, ZSTD_reset_session_and_parameters);
	if (prefix && ZSTD_isError(ZSTD_DCtx_refPrefix(d->zstd, prefix,
	    prefix_size)))
		goto failed;
	size_t got = ZSTD_decompressDCtx(d->zstd, out, (size_t)size, in, b.len);
	if (ZSTD_isError(got) || got != size || !hash_is(out, got, sha))
		goto failed;
	free(in);
	return out;
failed:
	free(in);
	free(out);
	return NULL;
}

/* Produce the data of one file from its chosen source, else from the pack. */
static unsigned char *
member(struct delta *d, const struct record *rec)
{
	unsigned char *data = NULL, *old;
	size_t size = 0;
	if (rec->source == SELF) {
		data = read_local(d, rec->data, rec->length, rec->sha, &size);
		if (data && size == rec->size) {
			d->job->stats.local++;
			return data;
		}
		free(data);
	} else if (rec->source >= 0) {
		struct reader r = {rec->others, rec->others_end, false};
		struct candidate c = {0};
		for (int i = 0; i <= rec->source; i++)
			c = candidate(&r, d);
		old = read_local(d, c.path, c.path_len, c.sha, &size);
		if (old && !c.patch.len) {
			if (size == rec->size && !memcmp(c.sha, rec->sha, 32)) {
				d->job->stats.local++;
				return old;
			}
		} else if (old) {
			data = expand(d, c.patch, old, size, rec->size,
			    rec->sha);
			if (data) {
				free(old);
				d->job->stats.patched++;
				return data;
			}
		}
		free(old);
	}
	if (d->transport)
		return NULL;
	data = expand(d, rec->whole, NULL, 0, rec->size, rec->sha);
	if (data)
		d->job->stats.whole++;
	return data;
}

static void
want(const struct delta *d, unsigned char *need, struct blob b)
{
	if (!b.len)
		return;
	for (uint64_t i = b.off / d->block_size;
	    i <= (b.off + b.len - 1) / d->block_size; i++)
		need[i] = 1;
}

/* Choose a source for each file from what the running system holds. */
static void
choose(struct delta *d, unsigned char *need)
{
	for (size_t i = 0; i < d->count; i++) {
		struct record *rec = &d->records[i];
		unsigned char *data;
		size_t size;
		if (!rec->sha || (d->job->stop && *d->job->stop))
			continue;
		data = read_local(d, rec->data, rec->length, rec->sha, &size);
		if (data && size == rec->size) {
			free(data);
			rec->source = SELF;
			continue;
		}
		free(data);
		rec->source = WHOLE;
		struct reader r = {rec->others, rec->others_end, false};
		for (unsigned k = 0; k < rec->count; k++) {
			struct candidate c = candidate(&r, d);
			data = read_local(d, c.path, c.path_len, c.sha, &size);
			if (data) {
				free(data);
				if (c.patch.len && (size > MAX_PATCHED ||
				    rec->size > MAX_PATCHED))
					continue;
				rec->source = (int)k;
				want(d, need, c.patch);
				break;
			}
		}
		if (rec->source == WHOLE)
			want(d, need, rec->whole);
	}
}

/* The bytes that an unprivileged write can still use. */
static uint64_t
available(const char *path)
{
	struct statvfs v;
	if (statvfs(path, &v))
		return 0;
	return (uint64_t)v.f_bavail * (v.f_frsize ? v.f_frsize : v.f_bsize);
}

static bool
holds(const char *path, uint64_t need, uint64_t reserve)
{
	uint64_t left = available(path);
	return left >= reserve && left - reserve >= need;
}

/*
 * Check the space for the new cache blocks and for the rebuilt stream.  The
 * stream is a fast gzip stream of the tar.  The frames of the pack compress
 * better, so their sum and a half of it holds the stream.
 */
static bool
room(const struct delta *d, uint64_t missing)
{
	const char *output = d->job->output, *slash = strrchr(output, '/');
	char dir[PATH_MAX];
	struct stat cache, out;
	uint64_t stream = 0;

	for (size_t i = 0; i < d->count; i++) {
		const struct record *rec = &d->records[i];
		stream += rec->sha ? rec->whole.len : rec->length;
	}
	stream += stream / 2;
	int n = !slash ? snprintf(dir, sizeof(dir), ".") :
	    snprintf(dir, sizeof(dir), "%.*s",
	    slash == output ? 1 : (int)(slash - output), output);
	if (n < 0 || (size_t)n >= sizeof(dir) || stat(dir, &out) ||
	    stat(d->job->cache, &cache))
		return false;
	if (cache.st_dev == out.st_dev)
		return holds(dir, stream + missing, d->job->reserve);
	return holds(d->job->cache, missing, d->job->reserve) &&
	    holds(dir, stream, d->job->reserve);
}

/* Fill the cache with the blocks that the chosen sources need. */
static int
prefetch(struct delta *d, const unsigned char *need, size_t index_size)
{
	unsigned char *buf = malloc(d->block_size);
	uint64_t missing = 0;
	if (!buf)
		return DELTA_FULL;
	for (uint32_t i = 0; i < d->block_count; i++) {
		if (!need[i])
			continue;
		if (block_read(d, i, buf) == 0) {
			d->have[i] = 1;
			d->job->stats.cached += block_length(d, i);
		} else
			missing += block_length(d, i);
	}
	free(buf);
	if (missing + index_size >= d->job->set_size)
		return DELTA_FULL;
	/* The full archive needs less room than the rebuilt stream. */
	if (!room(d, missing)) {
		d->job->stats.no_space = 1;
		return DELTA_FULL;
	}
	uint32_t gap = MERGE_GAP / d->block_size;
	for (uint32_t i = 0; i < d->block_count;) {
		if (!need[i] || d->have[i]) {
			i++;
			continue;
		}
		uint32_t end = i + 1;
		for (uint32_t k = end; k < d->block_count && k - end <= gap; k++)
			if (need[k] && !d->have[k])
				end = k + 1;
		/* Wrong data is found again by the file that needs it. */
		if (download(d, i, end) && d->transport)
			return DELTA_FAILED;
		if (d->job->stop && *d->job->stop)
			return DELTA_FAILED;
		i = end;
	}
	return DELTA_DONE;
}

static int
emit(gzFile out, EVP_MD_CTX *md, const unsigned char *data, size_t n)
{
	if (EVP_DigestUpdate(md, data, n) != 1)
		return -1;
	while (n) {
		unsigned part = n > (1U << 24) ? 1U << 24 : (unsigned)n;
		if (gzwrite(out, data, part) != (int)part)
			return -1;
		data += part;
		n -= part;
	}
	return 0;
}

static int
rebuild(struct delta *d)
{
	unsigned char digest[EVP_MAX_MD_SIZE];
	unsigned len = 0;
	gzFile out = NULL;
	EVP_MD_CTX *md = EVP_MD_CTX_new();
	int result = DELTA_FULL;
	int fd = open(d->job->output,
	    O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0 || !md || EVP_DigestInit_ex(md, EVP_sha256(), NULL) != 1)
		goto done;
	int copy = dup(fd);
	if (copy < 0 || !(out = gzdopen(copy, "wb1"))) {
		if (copy >= 0)
			close(copy);
		goto done;
	}
	for (size_t i = 0; i < d->count; i++) {
		const struct record *rec = &d->records[i];
		if (d->job->stop && *d->job->stop) {
			result = DELTA_FAILED;
			goto done;
		}
		if (!rec->sha) {
			if (emit(out, md, rec->data, rec->length))
				goto done;
			continue;
		}
		unsigned char *data = member(d, rec);
		if (!data) {
			if (d->transport)
				result = DELTA_FAILED;
			goto done;
		}
		int failed = emit(out, md, data, (size_t)rec->size);
		free(data);
		if (failed)
			goto done;
	}
	if (gzclose(out) != Z_OK) {
		out = NULL;
		goto done;
	}
	out = NULL;
	if (fsync(fd) || EVP_DigestFinal_ex(md, digest, &len) != 1 || len != 32 ||
	    memcmp(digest, d->tar_sha, 32))
		goto done;
	result = DELTA_DONE;
done:
	if (out)
		(void)gzclose(out);
	if (fd >= 0) {
		close(fd);
		if (result != DELTA_DONE)
			(void)unlink(d->job->output);
	}
	EVP_MD_CTX_free(md);
	return result;
}

int
eu_delta_apply(struct delta_job *job, const void *index, size_t index_size)
{
	struct delta d = {.job = job};
	unsigned char *need = NULL;
	int result = DELTA_FULL;
	memset(&job->stats, 0, sizeof(job->stats));
	if (!(d.zstd = ZSTD_createDCtx()) || load_index(&d, index, index_size))
		goto done;
	if (mkdir(job->cache, 0700) && errno != EEXIST)
		goto done;
	if (!(need = calloc(d.block_count ? d.block_count : 1, 1)))
		goto done;
	choose(&d, need);
	if (job->stop && *job->stop)
		result = DELTA_FAILED;
	else if ((result = prefetch(&d, need, index_size)) == DELTA_DONE)
		result = rebuild(&d);
done:
	free(need);
	free(d.have);
	free(d.records);
	free(d.index);
	ZSTD_freeDCtx(d.zstd);
	return result;
}
