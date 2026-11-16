/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: the calls in dist618/drm/i915 (gem/i915_gem_execbuffer.c,
 * i915_gem.c, i915_query.c, gem/i915_gem_mman.c, gem/i915_gem_dmabuf.c, gem/i915_gem_shmem.c,
 * gem/i915_gem_userptr.c, gem/i915_gemfs.c, gem/i915_gem_ttm.c, i915_mm.h) and what they do with the
 * results, the layer headers, and the shared shmem_fs.h of NetBSD (BSD) for the pager call;
 * the GPL original was not read.
 *
 * The paths of rendering that this system does not have yet (the rendering of the driver is its
 * own work): each function answers as its declaration allows, an error or the answer "nothing",
 * and writes one record on the console (drm618_refused.h).  What is real: the lock of the address
 * space, the release of the pages of a shmem file, the mask of a mapping that asks for nothing.
 *
 *   user memory in atomic context     nothing is copied, the whole length is left (the caller falls
 *                                     back to the copy that may sleep); user_write_access_begin
 *                                     says no
 *   pagefault_disable                 said; there is nothing to disable without those copies
 *   vma_find                          no vma: the iterator of a process is not walked
 *   get_file_active, vma_set_file,
 *   vfs_mmap, remap_io_*              no user mapping of GEM objects: no file, -EOPNOTSUPP
 *   writeback_iter, shmem_writeout,
 *   folio_*, kernel_write             no write out of shmem pages and no writes to a file:
 *                                     nothing to iterate, -EOPNOTSUPP
 *   kern_unmount                      no private tmpfs is mounted (the driver does not ask for one)
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/systm.h>

#include <uvm/uvm_extern.h>
#include <uvm/uvm_map.h>
#include <uvm/uvm_object.h>

#include <linux/errno.h>
#include <linux/fs_context.h>
#include <linux/mm.h>

#include <drm618_mm.h>
#include <drm618_refused.h>
#include <i915drm618_compat.h>
#include <i915drm618_dev.h>

/* ---- user memory --------------------------------------------------------------- */

unsigned long
__copy_from_user_inatomic(void *to __unused, const void *from __unused, unsigned long n)
{

	DRM618_REFUSE("no copy from user memory in atomic context");
	return n;
}

unsigned long
__copy_to_user_inatomic(void *to __unused, const void *from __unused, unsigned long n)
{

	DRM618_REFUSE("no copy to user memory in atomic context");
	return n;
}

unsigned long
copy_from_user_inatomic_nontemporal(void *to __unused, const void *from __unused, unsigned long n)
{

	DRM618_REFUSE("no copy from user memory in atomic context");
	return n;
}

bool
user_write_access_begin(const void *p __unused, size_t len __unused)
{

	DRM618_REFUSE("no unchecked access to user memory");
	return false;
}

void
user_write_access_end(void)
{

	/* it never began: nothing to end */
}

void
pagefault_disable(void)
{

	DRM618_REFUSE("page faults are not controlled");
}

void
pagefault_enable(void)
{

}

/* ---- the address space and the files of a mapping ---------------------------------- */

/* the lock of the map of a process (an mm_struct is its vmspace here) */
void
mmap_read_lock(struct mm_struct *mm)
{

	vm_map_lock_read(&((struct vmspace *)mm)->vm_map);
}

void
mmap_read_unlock(struct mm_struct *mm)
{

	vm_map_unlock_read(&((struct vmspace *)mm)->vm_map);
}

struct vm_area_struct *
vma_find(struct vma_iterator *vmi __unused, unsigned long max __unused)
{

	DRM618_REFUSE("the vmas of a process are not walked");
	return NULL;
}

struct file *
get_file_active(struct file **f __unused)
{

	DRM618_REFUSE("no user mapping of GEM objects: no file");
	return NULL;
}

void
vma_set_file(struct vm_area_struct *vma __unused, struct file *file __unused)
{

	DRM618_REFUSE("no user mapping of GEM objects");
}

int
vfs_mmap(struct file *file __unused, struct vm_area_struct *vma __unused)
{

	DRM618_REFUSE("no user mapping of GEM objects");
	return -EOPNOTSUPP;
}

int
remap_io_mapping(struct vm_area_struct *vma __unused, unsigned long addr __unused,
    unsigned long pfn __unused, unsigned long size __unused, struct io_mapping *iomap __unused)
{

	DRM618_REFUSE("no user mapping of the aperture");
	return -EOPNOTSUPP;
}

int
remap_io_sg(struct vm_area_struct *vma __unused, unsigned long addr __unused,
    unsigned long size __unused, struct scatterlist *sgl __unused, unsigned long offset __unused,
    resource_size_t iobase __unused)
{

	DRM618_REFUSE("no user mapping of the aperture");
	return -EOPNOTSUPP;
}

/* ---- shmem pages: written out, truncated ------------------------------------------- */

struct folio *
writeback_iter(struct address_space *mapping __unused, struct writeback_control *wbc __unused,
    struct folio *folio __unused, int *error)
{

	DRM618_REFUSE("shmem pages are not written out");
	if (error != NULL)
		*error = -EOPNOTSUPP;
	return NULL;
}

int
shmem_writeout(struct folio *folio __unused, struct swap_iocb **plug __unused,
    struct list_head *list __unused)
{

	DRM618_REFUSE("shmem pages are not written out");
	return -EOPNOTSUPP;
}

bool
folio_mapped(struct folio *folio __unused)
{

	DRM618_REFUSE("the user mappings of a page are not known: taken as mapped");
	return true;
}

void
folio_redirty_for_writepage(struct writeback_control *wbc __unused, struct folio *folio __unused)
{

	DRM618_REFUSE("shmem pages are not written out");
}

ssize_t
kernel_write(struct file *file __unused, const void *buf __unused, size_t count __unused,
    loff_t *pos __unused)
{

	DRM618_REFUSE("no write to a file from the kernel");
	return -EOPNOTSUPP;
}

void
kern_unmount(struct vfsmount *mnt)
{

	if (mnt == NULL)
		return;		/* none was mounted */
	DRM618_REFUSE("no private tmpfs: a mount that is not ours cannot be unmounted");
}

/*
 * The mask of the pages of a file says where they may come from.  The pages of a shmem file
 * here come from anywhere: a mask that asks for memory below 4 GiB cannot be kept, and is
 * said once; any other mask changes nothing.
 */
void
mapping_set_gfp_mask(struct address_space *mapping __unused, gfp_t mask)
{

	if ((mask & __GFP_DMA32) != 0)
		DRM618_REFUSE("the pages of a shmem file are not placed below 4 GiB");
}

/*
 * Give the pages of a shmem file back.  Only whole pages in the range go (the partial pages
 * at its ends stay: Linux clears them); a page that is wired stays as long as it is.  The
 * range is [lstart, lend] in bytes, lend of -1 for the end of the file.
 */
void
shmem_truncate_range(struct inode *inode, loff_t lstart, loff_t lend)
{
	struct uvm_object *uobj = inode->i_data.a_uobj;
	voff_t start, end;
	int flags = PGO_FREE;

	if (uobj == NULL) {
		DRM618_REFUSE("an inode without a shmem object");
		return;
	}
	if (lstart == 0 && lend == -1) {
		flags |= PGO_ALLPAGES;
		start = end = 0;
	} else {
		start = ((voff_t)lstart + PAGE_SIZE - 1) & ~((voff_t)PAGE_SIZE - 1);
		end = lend == -1 ? 0 : ((voff_t)lend + 1) & ~((voff_t)PAGE_SIZE - 1);
		if (end != 0 && end <= start)
			return;
	}
	rw_enter(uobj->vmobjlock, RW_WRITER);
	(*uobj->pgops->pgo_put)(uobj, start, end, flags);
}
