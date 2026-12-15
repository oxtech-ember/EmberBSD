# SPDX-License-Identifier: BSD-2-Clause
"""Run the Nouveau VM bind job with successful and failed operations."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = root / "sys/external/bsd/drm2/dist618/drm/nouveau/nouveau_uvmm.c"
text = source.read_text()
a = text.index("static struct dma_fence *\nnouveau_uvmm_bind_job_run(")
fn = text[a:text.index("\n}", a) + 2]
fixture = r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
struct dma_fence { int unused; };
struct nouveau_job { void *cli; };
struct nouveau_uvmm { int unused; };
enum { OP_MAP_SPARSE, OP_MAP, OP_UNMAP_SPARSE, OP_UNMAP };
struct bind_job_op { int op, new, ops; };
struct nouveau_uvmm_bind_job { struct nouveau_job base; struct { struct bind_job_op *v; int n; } ops; };
#define to_uvmm_bind_job(j) ((struct nouveau_uvmm_bind_job *)(j))
#define nouveau_cli_uvmm(cli) ((struct nouveau_uvmm *)(cli))
#define list_for_each_op(op, list) for (int i=0; i<(list)->n && ((op)=&(list)->v[i]); ++i)
#define fallthrough __attribute__((fallthrough))
#define NV_PRINTK(...) ((void)0)
static int result, calls;
static int nouveau_uvmm_sm_map(struct nouveau_uvmm *u, int *n, int p) {
    (void)u; (void)n; (void)p; calls++; return result;
}
static int nouveau_uvmm_sm_unmap(struct nouveau_uvmm *u, int *n, int p) {
    (void)u; (void)n; (void)p; calls++; return result;
}
static void *ERR_PTR(long e) { assert(e < 0); return (void *)(intptr_t)e; }
"""
test = r"""
int main(void) {
    struct nouveau_uvmm u;
    struct bind_job_op ops[] = { { OP_MAP_SPARSE, 0, 0 }, { OP_MAP, 0, 0 }, { OP_UNMAP, 0, 0 } };
    struct nouveau_uvmm_bind_job job = { .base.cli=&u, .ops={ ops, 3 } };
    assert(nouveau_uvmm_bind_job_run(&job.base) == NULL && calls == 2);
    result=-22; calls=0;
    assert((intptr_t)nouveau_uvmm_bind_job_run(&job.base) == -22 && calls == 1);
    ops[1].op=OP_UNMAP_SPARSE; calls=0;
    assert((intptr_t)nouveau_uvmm_bind_job_run(&job.base) == -22 && calls == 1);
    return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src, exe = Path(tmp)/"test.c", Path(tmp)/"test"
    src.write_text(fixture + fn + test)
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) + ["-std=c11", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("PASS: VM bind success and error paths")
