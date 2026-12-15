# SPDX-License-Identifier: BSD-2-Clause
"""Test the Nouveau firmware DMA32 allocator and its failure paths."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
nvkm = root / "sys/external/bsd/drm2/dist618/drm/nouveau/nvkm"
source = (nvkm / "core/firmware.c").read_text()
start = source.index("static void\nnvkm_firmware_dma32_free_pages(")
end = source.index("\nvoid\nnvkm_firmware_dtor(", start)
pci = (nvkm / "engine/device/pci.c").read_text()
policy = pci.index("if (pci_dev->vendor == 0x10de && pci_dev->device == 0x2c18)",
                   pci.index("\nnvkm_device_pci_new("))
fixture = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#ifndef __NetBSD__
#define __NetBSD__ 1
#endif
#define PAGE_SHIFT 12
#define PAGE_SIZE (1U << PAGE_SHIFT)
#define DIV_ROUND_UP(n, d) (((n) + (d) - 1) / (d))
#define DMA_BIT_MASK(n) ((UINT64_C(1) << (n)) - 1)
enum { GFP_KERNEL = 1, GFP_DMA32 = 2, __GFP_NORETRY = 4, PAGE_KERNEL = 8 };
struct page { int live; };
struct nvkm_device { bool gsp_dma32; };
struct nvkm_firmware {
        struct nvkm_device *device;
        struct page **dma32_pages;
        void *img;
        unsigned int len;
};
struct pci_dev { int vendor, device; };
static int calls, live, fail, mask_error;
static char area;
static int nvkm_pci_set_dma_mask(void *dev, uint64_t mask)
{
        assert(dev && mask == UINT32_MAX);
        calls++;
        return mask_error;
}
static int select_mask(struct pci_dev *pci_dev, struct nvkm_device *device)
{
        void *dev = device;
        int ret;
""" + pci[policy:pci.index("#endif", policy)] + r"""
        return 0;
fail_device:
        return ret;
}
static struct page *alloc_page(unsigned flags)
{
        assert(flags == (GFP_KERNEL | GFP_DMA32 | __GFP_NORETRY));
        if (++calls == fail) return NULL;
        live++;
        return calloc(1, sizeof(struct page));
}
static void __free_page(struct page *page) { assert(page); live--; free(page); }
static void *vmap(struct page **pages, unsigned n, int f, int prot)
{
        assert(n == 3 && !f && prot == PAGE_KERNEL);
        for (unsigned i = 0; i < n; i++) assert(pages[i]);
        return fail == 4 ? NULL : &area;
}
static void vunmap(void *p) { assert(p == &area && live == 3); }
#define kcalloc(n, s, f) (fail == 0 ? NULL : calloc((n), (s)))
#define kfree free
#define vmalloc malloc
#define vfree free
#if defined(__NetBSD__)
""" + source[start:end] + r"""
int main(void)
{
        struct nvkm_device device = {0};
        struct pci_dev pci = {0x10de, 0x2c17};
        struct nvkm_firmware fw = {.device = &device, .len = 2 * PAGE_SIZE + 1};
        assert(!select_mask(&pci, &device) && !calls && !device.gsp_dma32);
        fw.img = nvkm_firmware_sgt_valloc(&fw, 3 * PAGE_SIZE);
        assert(fw.img && !fw.dma32_pages && !calls);
        nvkm_firmware_sgt_vfree(&fw);
        pci.device = 0x2c18;
        mask_error = -1;
        assert(select_mask(&pci, &device) == -1 && !device.gsp_dma32);
        mask_error = 0;
        assert(!select_mask(&pci, &device) && device.gsp_dma32);
        for (fail = 0; fail <= 5; fail++) {
                calls = 0;
                fw.img = nvkm_firmware_sgt_valloc(&fw, 3 * PAGE_SIZE);
                if (fail < 5) assert(!fw.img);
                else {
                        assert(fw.img == &area && live == 3);
                        nvkm_firmware_sgt_vfree(&fw);
                }
                assert(!fw.dma32_pages && !live);
        }
        return 0;
}
"""
with tempfile.TemporaryDirectory() as work:
    binary = Path(work) / "dma32"
    cc = shlex.split(os.environ.get("HOST_CC", "cc"))
    flags = shlex.split(os.environ.get("HOST_CFLAGS", "-O2 -std=c11 -Wall -Wextra -Werror"))
    subprocess.run([*cc, *flags, "-x", "c", "-", "-o", binary],
                   input=fixture, text=True, check=True)
    subprocess.run([binary], check=True, timeout=5)
print("PASS: Nouveau firmware DMA32 selection and allocation unwind")
