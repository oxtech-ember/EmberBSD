# SPDX-License-Identifier: BSD-2-Clause
"""Exercise both Nouveau scheduler teardown orders."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
directory = root / "sys/external/bsd/drm2/dist618/drm/nouveau"
text = (directory / "nouveau_sched.c").read_text()
def function(name):
    start = text.index(name + "(")
    start = text.rfind("\n", 0, start) + 1
    end = text.index("\n}", start) + 2
    return text[start:end]
abi = (directory / "nouveau_abi16.c").read_text()
begin = abi.index("nouveau_abi16_chan_fini(")
fragment = abi[begin:abi.index("/* cleanup notifier state */", begin)]
assert fragment.index("nouveau_sched_entity_fini(chan->sched)") < fragment.index("nouveau_channel_idle(chan->chan)") < fragment.index("nouveau_sched_destroy(&chan->sched)")
fixture = r"""
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
struct drm_sched_entity { bool alive; };
struct drm_gpu_scheduler { int unused; };
struct nouveau_sched {
    struct drm_gpu_scheduler base;
    struct drm_sched_entity entity;
    bool entity_finalized;
    void *wq;
    struct { int wq; } job;
};
static int finished, sched_finished;
static void drm_sched_entity_fini(struct drm_sched_entity *entity) {
    assert(entity->alive);
    entity->alive = false;
    finished++;
}
static void drm_sched_fini(struct drm_gpu_scheduler *sched) {
    (void)sched; sched_finished++;
}
static void destroy_workqueue(void *p) { (void)p; }
#define wait_event(q, e) do { (void)(q); (void)(e); } while (0)
#define nouveau_sched_job_list_empty(sched) (true)
#define kfree_rcu(sched, rcu) ((void)(sched))
"""
test = r"""
int main(void) {
    struct nouveau_sched chan = { .entity.alive = true };
    struct nouveau_sched *p = &chan;
    nouveau_sched_entity_fini(p);
    assert(finished == 1);
    nouveau_sched_destroy(&p);
    assert(!p && finished == 1 && sched_finished == 1);
    struct nouveau_sched cli = { .entity.alive = true };
    p = &cli;
    nouveau_sched_destroy(&p);
    assert(!p && finished == 2 && sched_finished == 2);
    return 0;
}
"""
code = fixture + "\nvoid\n" + function("nouveau_sched_entity_fini") + "\nstatic void\n" + function("nouveau_sched_fini") + "\nvoid\n" + function("nouveau_sched_destroy") + test
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "test.c"
    src.write_text(code)
    binary = Path(tmp) / "test"
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) + ["-std=c11", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print("PASS: channel and client scheduler teardown")
