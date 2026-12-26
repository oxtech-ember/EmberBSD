/* SPDX-License-Identifier: BSD-2-Clause */
/* Origin: EmberBSD, AI-assisted.  See pvr-bo-walk.c. */
struct walk_segment {
	unsigned long address;
	size_t length;
};

/* count pages: free_run free pages, then busy_run busy ones, and so on. */
void walk_reset(unsigned long count, unsigned free_run, unsigned busy_run);
int walk_free_pages(void);
/* The pages looked at since the last call. */
unsigned long walk_looked(void);
int walk_alloc(size_t size, int max, struct walk_segment *segs, int *nsegs);
void walk_release(unsigned long address, size_t length);
