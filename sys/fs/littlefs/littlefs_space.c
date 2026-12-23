/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

/*
 * Space for file data that is only in the page cache.
 *
 * A changed page gets its blocks when it goes to the medium, so each block is
 * written once.  A write must still fail at once if there is no space.  Thus it
 * first reserves the blocks that its file can need until the next complete
 * synchronization.
 *
 * A littlefs file is a chain in which each block points to blocks before it.  To
 * store data at an offset, littlefs makes a new chain from this offset to the
 * end, and gives the old blocks back later.  Pages in sequence make one new
 * chain.  If they are not in sequence, a second chain can exist at the same
 * time.
 */

#include <fs/littlefs/littlefs.h>

/* Blocks that a commit of metadata can take. */
#define LITTLEFS_SPARE_BLOCKS 4

/*
 * Return the blocks for this number of bytes.  A block loses 4 bytes for each
 * pointer, and has two of them on average.  One more block is for the remainder,
 * and one for the copy of a partial block before the data.
 */
static uint32_t
littlefs_blocks(const struct littlefs_mount *lm, uint64_t bytes)
{

	return (uint32_t)(bytes / (lm->cfg.block_size - 8)) + 2;
}

static int
littlefs_mark_block(void *arg, lfs_block_t block)
{
	struct littlefs_mount *lm = arg;

	/*
	 * An open file can have two chains that share most of their blocks.  A
	 * file that was inline until now gives a number outside the medium.
	 */
	if (block < lm->cfg.block_count &&
	    (lm->usedmap[block / 8] & (1U << (block % 8))) == 0) {
		lm->usedmap[block / 8] |= 1U << (block % 8);
		lm->freeblocks--;
	}
	return 0;
}

/* Count the free blocks.  This reads all metadata of the filesystem. */
int
littlefs_count_free(struct littlefs_mount *lm)
{
	int error;

	KASSERT(mutex_owned(&lm->lock));
	memset(lm->usedmap, 0, howmany(lm->cfg.block_count, 8));
	lm->freeblocks = lm->cfg.block_count;
	error = lfs_fs_traverse(&lm->lfs, littlefs_mark_block, lm);
	if (error)
		lm->freeblocks = 0;
	return littlefs_error(error);
}

/*
 * Check that there are this many free blocks.  The number in the mount goes down
 * with each erased block, and does not go up when littlefs gives a block back.
 * So count again only if it is too small.
 */
static int
littlefs_check_free(struct littlefs_mount *lm, uint64_t blocks)
{
	int error;

	if (lm->freeblocks >= blocks)
		return 0;
	error = littlefs_count_free(lm);
	if (error)
		return error;
	return lm->freeblocks >= blocks ? 0 : ENOSPC;
}

/* Check the space for a new name, a directory or a symbolic link. */
int
littlefs_metadata_space(struct littlefs_mount *lm)
{

	KASSERT(mutex_owned(&lm->lock));
	return littlefs_check_free(lm,
	    (uint64_t)lm->reserved + 2 * LITTLEFS_SPARE_BLOCKS);
}

/*
 * Call this after a commit of metadata.  littlefs can then have a new pair of
 * blocks and erase only one of them, so the count would be too high.
 */
void
littlefs_metadata_changed(struct littlefs_mount *lm)
{

	KASSERT(mutex_owned(&lm->lock));
	if (lm->freeblocks != 0)
		lm->freeblocks--;
}

static void
littlefs_set_reserved(struct littlefs_node *node, uint32_t changes,
    uint32_t chain)
{

	node->mount->reserved += changes + chain - node->reserved;
	node->reserved = changes + chain;
	node->chain = chain;
}

/*
 * Reserve the space for a change of the bytes from "start" to "end", before it
 * goes into the page cache.  "size" is the size of the file after it.  The caller
 * holds the vnode lock, so only one change is in progress.
 */
int
littlefs_reserve(struct littlefs_node *node, uint64_t start, uint64_t end,
    uint64_t size)
{
	struct littlefs_mount *lm = node->mount;
	const lfs_soff_t stored = lfs_file_size(&lm->lfs, &node->file);
	uint64_t low = trunc_page(MIN(start, (uint64_t)MAX(stored, 0)));
	const uint32_t changes = node->reserved - node->chain;
	bool sequence = true;
	uint32_t blocks;
	int error;

	KASSERT(mutex_owned(&lm->lock));
	if (stored < 0)
		return littlefs_error(stored);
	if (changes != 0) {
		/* A change after all others only makes the chain longer. */
		sequence = node->sequence &&
		    (start == node->next || start >= node->pendingsize);
		low = MIN(low, node->low);
	}
	blocks = littlefs_blocks(lm, size - low);
	if (!sequence)
		blocks *= 2;
	if (blocks > changes) {
		error = littlefs_check_free(lm, (uint64_t)lm->reserved -
		    changes + blocks + LITTLEFS_SPARE_BLOCKS);
		if (error)
			return error;
		littlefs_set_reserved(node, blocks, node->chain);
	}
	node->low = low;
	node->next = end;
	node->pendingsize = size;
	node->sequence = sequence;
	return 0;
}

/* A new chain of blocks does not have the last data of the file yet. */
bool
littlefs_in_chain(const struct littlefs_node *node)
{

	return (node->file.flags & LFS_F_WRITING) != 0 &&
	    node->file.pos < node->file.ctz.size;
}

/*
 * All changed pages before "end" are on the medium.  Keep a reservation only for
 * the data between "end" and the size of the file, and for the rest of a chain
 * that is not complete.
 */
void
littlefs_stored(struct littlefs_node *node, uint64_t end, uint64_t size)
{

	const lfs_file_t *file = &node->file;

	KASSERT(mutex_owned(&node->mount->lock));
	if (node->reserved == 0)
		return;
	if (littlefs_in_chain(node))
		end = MIN(end, file->pos);
	node->pendingsize = size;
	if (end >= size) {
		littlefs_set_reserved(node, 0, 0);
		return;
	}
	node->low = trunc_page(end);
	littlefs_set_reserved(node, littlefs_blocks(node->mount,
	    size - node->low) * (node->sequence ? 1 : 2), 0);
}

/*
 * Check the space for a page that goes to the medium now.  A write reserved the
 * blocks to store its pages in sequence, which only fsync and write-behind do.
 * Any other store must not take reserved blocks, also not those of this file: a
 * page out of sequence, or a page that changed through a mapping.
 */
int
littlefs_store_space(struct littlefs_node *node, uint64_t start, size_t len,
    bool sequence)
{
	struct littlefs_mount *lm = node->mount;
	const lfs_file_t *file = &node->file;
	const lfs_soff_t stored = lfs_file_size(&lm->lfs, &node->file);
	const uint64_t from = MIN(start, (uint64_t)MAX(stored, 0));
	const uint64_t to = MAX(start + len, (uint64_t)MAX(stored, 0));
	uint32_t blocks;
	int error;

	KASSERT(mutex_owned(&lm->lock));
	blocks = littlefs_blocks(lm, to - from);
	/* A seek first completes the chain of the page before this one. */
	if (file->pos != start && littlefs_in_chain(node))
		blocks += littlefs_blocks(lm, file->ctz.size - file->pos);
	if (sequence && node->reserved != node->chain &&
	    start >= node->low && start + len <= node->pendingsize)
		return 0;
	/* These blocks include the rest of the chain that is in progress. */
	error = littlefs_check_free(lm,
	    (uint64_t)lm->reserved - node->chain + blocks);
	if (error)
		return error;
	/* The rest of the new chain waits for the next seek or fsync. */
	littlefs_set_reserved(node, node->reserved - node->chain,
	    littlefs_blocks(lm, to - from));
	return 0;
}
