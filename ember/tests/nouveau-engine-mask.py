# SPDX-License-Identifier: BSD-2-Clause
"""Exercise the Nouveau device class iterator with a checked __ffs64."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = root / "sys/external/bsd/drm2/dist618/drm/nouveau/nvkm/engine/device/user.c"
text = source.read_text()
start = text.index("static int\nnvkm_udevice_child_get(")
function = text[start:text.index("\n}", start) + 2]

fixture = r"""
#include <assert.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

typedef uint64_t u64;
enum { NVKM_ENGINE_DMAOBJ = 2, NVKM_ENGINE_FIFO = 39, NVKM_ENGINE_DISP = 61 };
struct nvkm_device_oclass { int base; };
struct unit { struct nvkm_device_oclass user; };
struct nvkm_device { struct unit *mmu, *fault, *vfn; };
struct nvkm_udevice { struct nvkm_device *device; };
#define nvkm_object nvkm_udevice
#define nvkm_udevice(p) (p)
struct nvkm_oclass {
        struct nvkm_engine *engine;
        const struct nvkm_device_oclass *priv;
        int base, ctor;
};
struct ops {
        int (*sclass)(struct nvkm_oclass *, int, const struct nvkm_device_oclass **);
};
struct nvkm_engine { struct engine_ops { struct ops base; } *func; };
static const struct nvkm_device_oclass nvkm_control_oclass, display;
enum { nvkm_udevice_child_new = 1 };
static int scans;

static int
__ffs64(u64 mask)
{
        if (!mask)
                exit(68);
        scans++;
        return __builtin_ctzll(mask);
}

static int
get_display(struct nvkm_oclass *oc, int index, const struct nvkm_device_oclass **out)
{
        (void)oc;
        if (index == 0)
                *out = &display;
        return 1;
}

static struct nvkm_engine *
nvkm_device_engine(struct nvkm_device *dev, int bit, int instance)
{
        static struct engine_ops ops[] = { { { NULL } }, { { get_display } } };
        static struct nvkm_engine engines[] = { { &ops[0] }, { &ops[1] } };
        (void)dev;
        assert(instance == 0);
        assert(scans <= 3);
        if (bit == NVKM_ENGINE_DMAOBJ)
                return NULL;
        if (bit == NVKM_ENGINE_FIFO)
                return &engines[0];
        assert(bit == NVKM_ENGINE_DISP);
        return &engines[1];
}
""" + function + r"""

int
main(void)
{
        struct unit mmu = { 0 };
        struct nvkm_device dev = { .mmu = &mmu };
        struct nvkm_udevice obj = { &dev };
        const struct nvkm_device_oclass *expected[] = {
                &display, &nvkm_control_oclass, &mmu.user
        };
        for (int i = 0; i < 4; i++) {
                struct nvkm_oclass oc = { 0 };
                scans = 0;
                int ret = nvkm_udevice_child_get(&obj, i, &oc);
                assert(scans == 3);
                if (i == 3) {
                        assert(ret == -EINVAL);
                } else {
                        assert(ret == 0 && oc.priv == expected[i]);
                        assert((oc.engine != NULL) == (i == 0));
                }
        }
        return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    binary = Path(tmp) / "engine-mask"
    cc = shlex.split(os.environ["HOST_CC"])
    flags = shlex.split(os.environ.get("HOST_CFLAGS", "-O2 -std=c11 -Wall -Wextra -Werror"))
    subprocess.run([*cc, *flags, "-x", "c", "-", "-o", binary], input=fixture,
                   text=True, check=True)
    status = subprocess.run([binary], timeout=5).returncode
    if status == 68:
        raise SystemExit("Nouveau called __ffs64 with an empty engine mask")
    if status:
        raise SystemExit(f"Engine enumeration failed ({status})")
print("PASS: Nouveau engine and fallback classes")
