/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Rebuild the uncompressed tar stream of a signed OS set from the files of
 * the running system and a small download.
 *
 * A release can publish two artifacts for a set SET:
 *
 *   SET-delta-index  a zstd frame with the description of the tar stream
 *   SET-delta-pack   independent zstd frames: whole files and patches
 *
 * The index, after decompression, is little-endian:
 *
 *   8 bytes   "EBSDLT1\n"
 *   32        SHA-256 of the signed set archive that it describes
 *   u64 32    size and SHA-256 of the uncompressed tar stream
 *   u64       size of the pack
 *   u32 u32   block size and block count of the pack
 *   32 * N    SHA-256 of each pack block
 *   records:
 *     'L' u32 n, n bytes           tar bytes that are not file data
 *     'F' u16 plen, path           member name of a regular file
 *         u64 size, 32 sha256      its data
 *         u64 off, u32 len         whole-file frame in the pack
 *         u8 count, count times:   other sources of the same data
 *           u16 slen, source path  member name of the local file
 *           32 sha256              required content of that file
 *           u64 off, u32 len       patch frame, or len 0 for a copy
 *     'E'
 *
 * A patch is a zstd frame made with the old file as the prefix.  Old and new
 * file of a patch are at most 64 MiB each.  The device checks each file and the
 * whole stream.  It parses no pack data before the signed SHA-256 of its block
 * matches.
 *
 * The format does not depend on how the device stores a release.  The index
 * names each file with the SHA-256 of its data and keeps each tar header, so it
 * holds the owner, mode, flags and links.  A consumer that updates a tree in
 * place can compare these hashes and write only the files that differ.
 */
#ifndef EMBER_SETDELTA_H
#define EMBER_SETDELTA_H

#include <signal.h>
#include <stddef.h>
#include <stdint.h>

enum {
	DELTA_FAILED = -1,	/* transport or stop: keep the cache, retry */
	DELTA_FULL = 0,		/* use the full set archive */
	DELTA_DONE = 1		/* the output holds the verified tar stream */
};

struct delta_stats {
	uint64_t downloaded;	/* pack bytes received by this call */
	uint64_t cached;	/* pack bytes reused from an earlier call */
	unsigned local, patched, whole;	/* files by source */
	int no_space;			/* the delta needs more room */
};

struct delta_job {
	/* Deliver LENGTH pack bytes at OFFSET to the sink, in order.
	 * Return -1 on a transport error or when the sink returns -1. */
	int (*fetch)(void *, uint64_t offset, uint64_t length,
	    int (*sink)(void *, const unsigned char *, size_t), void *);
	void *context;
	const char *set_sha;	/* signed SHA-256 of the full set archive */
	uint64_t set_size;	/* a delta that needs more is not useful */
	const char *role;	/* "boot" maps module names */
	const char *module_directory;
	const char *root;	/* the running system, "" for "/" */
	const char *cache;	/* private directory for pack blocks */
	const char *output;	/* new file, gzip stream of the tar */
	const volatile sig_atomic_t *stop;
	uint64_t reserve;	/* keep these bytes free */
	struct delta_stats stats;
};

int eu_delta_apply(struct delta_job *, const void *index, size_t index_size);

#endif
