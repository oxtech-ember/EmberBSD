/* SPDX-License-Identifier: BSD-2-Clause */
/* Boot-lifecycle interface for the bounded, exclusive CIX retirement profile. */
#ifndef _DEV_IC_CIXVPU_RETIRE_PRIVATE_H_
#define _DEV_IC_CIXVPU_RETIRE_PRIVATE_H_

#include <sys/types.h>
#include <sys/stdbool.h>

struct cixvpu_prepared;
struct cixvpu_retire_key;
typedef bool (*cixvpu_retire_authority)(struct cixvpu_retire_key *,
    const struct cixvpu_prepared *, const struct cixvpu_prepared *, bool);
int cixvpu_prepared_bind_retirement(struct cixvpu_prepared *, struct cixvpu_retire_key *,
    cixvpu_retire_authority);

/* The exclusive hardware backend must validate the exact normal completion
 * of each specific owner under its slot lock. RAW/timeout paths retain RAM.
 * Arm the first returned CAPTURE payload before a disjoint hardware session. */
int cixvpu_prepared_stream_returned(struct cixvpu_prepared *);
int cixvpu_prepared_stopped_canary(struct cixvpu_prepared *, bool);
struct cixvpu_stopped_pair {
	int error;
	uint32_t pages[2];
};
struct cixvpu_stopped_pair cixvpu_prepared_stopped_pair_check(
    struct cixvpu_prepared *, struct cixvpu_prepared *);
struct cixvpu_stopped_owner {
	int error;
	uint32_t pages;
};
struct cixvpu_stopped_owner cixvpu_prepared_stopped_release_one(struct cixvpu_prepared **,
    struct cixvpu_retire_key *);
int cixvpu_prepared_stopped_release_pair(struct cixvpu_prepared **, struct cixvpu_prepared **,
    struct cixvpu_retire_key *);

#endif
