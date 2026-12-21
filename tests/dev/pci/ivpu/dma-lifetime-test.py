#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
"""Run the ivpu reset and close paths with controlled kernel and device calls."""

import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile


def functions(path, names):
    source = path.read_text()
    for name in names:
        match = re.search(rf"^(?:static )?(?:int|void)\n{name}\(.*?^}}", source,
                          re.MULTILINE | re.DOTALL)
        if match is None:
            raise RuntimeError(f"{path}: missing function {name}")
        yield match[0]


PREAMBLE = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/queue.h>
#include <time.h>
typedef int kmutex_t, kcondvar_t, vmem_t;
struct file { void *f_data; };
struct ivpu_pt { bool freed; unsigned unmaps; };
struct uvm_object { bool unwired; };

enum { IVPU_STAGE_OFF = 0, IVPU_STAGE_POWER = 2, IVPU_STAGE_MMU = 3,
       IVPU_STAGE_RUN = 4, IVPU_NUM_PRIORITIES = 4, IVPU_RECOVERY_MAX = 3,
       IVPU_SSID_FIRST_USER = 2, IVPU_TIMEOUT_TDR = 2000,
       IVPU_JOB_STATUS_ABORTED = 256 };
enum { VPU_JSM_STATUS_SUCCESS = 0,
       VPU_JSM_STATUS_MVNCI_CONTEXT_VIOLATION_HW = 14 };
#define MMU_CMD_TLBI_NH_ASID 0x11
#define membar_sync() ((void)0)
#define mutex_spin_enter(x) ((void)(x))
#define mutex_spin_exit(x) ((void)(x))
#define cv_signal(x) ((void)(x))

#define KASSERT(e) assert(e)
#ifndef __BIT
#define __BIT(n) (1ULL << (n))
#endif
#define IVPU_ERR(sc, ...) do { (void)(sc); if (false) fprintf(stderr, __VA_ARGS__); } while (0)
#define mutex_enter(x) ((void)(x))
#define mutex_exit(x) ((void)(x))
#define mutex_owned(x) ((void)(x), true)
#define cv_broadcast(x) ((void)(x))
#define mstohz(x) (x)
#define kmem_free(obj, size) ((void)(obj), (void)(size))

struct ivpu_gbuf { bool freed; };
"""


DRIVER_DOUBLES = r"""
struct ivpu_softc {
    LIST_HEAD(, ivpu_ctx) sc_ctxs;
    LIST_HEAD(, ivpu_bo) sc_retained_bos;
    TAILQ_HEAD(, ivpu_job) sc_jobs;
    uint64_t sc_db_map[4], sc_ssid_map[2];
    unsigned sc_nopen, sc_jobs_done, sc_recoveries, sc_failures;
    kmutex_t sc_lock;
    kcondvar_t sc_job_cv;
    int sc_stage;
    bool sc_dead;
    bool reset_fails;
    bool bus_master_enabled;
    struct { bool on; } sc_mmu;
    bool sc_restart, sc_work_pending;
    long sc_idle_since_ms;
    kmutex_t sc_intr_lock;
    kcondvar_t sc_work_cv;
};

enum { VPU_IPC_MSG_UNREGISTER_DB, VPU_IPC_MSG_UNREGISTER_DB_DONE,
       VPU_IPC_MSG_DESTROY_CMD_QUEUE, VPU_IPC_MSG_DESTROY_CMD_QUEUE_RSP };
struct vpu_ipc_msg {
    uint32_t type;
    union {
        struct { uint32_t db_idx; } unregister_db;
        struct { uint32_t host_ssid, cmdq_id; } hws_destroy_cmdq;
    } payload;
};

static long clock_ms;
static long ivpu_uptime_ms(void) { return clock_ms; }
static int cv_timedwait(kcondvar_t *cv, kmutex_t *lock, int delay)
{ (void)cv; (void)lock; clock_ms += delay; return 0; }
static void ivpu_irq_off(struct ivpu_softc *sc) { (void)sc; }
static int ivpu_hw_power_down(struct ivpu_softc *sc) { return sc->reset_fails; }
static int ivpu_mmu_event(struct ivpu_softc *sc, bool *global)
{ (void)sc; *global = false; return 0; }
static void ivpu_mmu_disable(struct ivpu_softc *sc) { sc->sc_mmu.on = false; }
static bool sync_fails;
static void ivpu_mmu_cmd(struct ivpu_softc *sc, uint64_t d0, uint64_t d1)
{ (void)sc; (void)d0; (void)d1; }
static int ivpu_mmu_sync(struct ivpu_softc *sc)
{ (void)sc; return sync_fails ? 5 : 0; }
void ivpu_mmu_broken(struct ivpu_softc *);
static void ivpu_bus_master(struct ivpu_softc *sc, bool enabled)
{ sc->bus_master_enabled = enabled; }
static int ivpu_set_stage(struct ivpu_softc *sc, int stage)
{ if (!sc->sc_dead) sc->sc_stage = stage; return sc->sc_dead; }
static int ivpu_ipc_call(struct ivpu_softc *sc, struct vpu_ipc_msg *req,
    uint32_t type, void *reply)
{ (void)sc; (void)req; (void)type; (void)reply; return 0; }

static void ivpu_mmu_unmap(struct ivpu_softc *sc, struct ivpu_pt *pgd,
    uint64_t addr, size_t size)
{ (void)sc; (void)addr; (void)size; pgd->unmaps++; }
static void uvm_obj_unwirepages(struct uvm_object *obj, size_t start, size_t size)
{ (void)start; (void)size; obj->unwired = true; }
static void uao_detach(struct uvm_object *obj) { (void)obj; }
static void ivpu_mmu_ctx_free(struct ivpu_softc *sc, uint32_t ssid,
    struct ivpu_pt *pgd)
{ (void)sc; (void)ssid; pgd->freed = true; }
static void vmem_free(vmem_t *arena, uint64_t addr, size_t length)
{ (void)arena; (void)addr; (void)length; }
static void vmem_destroy(vmem_t *arena) { (void)arena; }
static void ivpu_gbuf_free(struct ivpu_softc *sc, struct ivpu_gbuf *buffer)
{ (void)sc; buffer->freed = true; }
"""


TESTS = r"""
#define CHECK(predicate, message) do { \
    if (!(predicate)) { fputs("FAIL: " message "\n", stderr); failures++; } \
} while (0)

static unsigned failures;

/* The MMU does not confirm the invalidation when a finished job frees pages. */
static void
exercise_invalidation(bool reset_fails)
{
    struct ivpu_softc sc = {
        .sc_stage = IVPU_STAGE_RUN, .sc_nopen = 1,
        .reset_fails = reset_fails, .bus_master_enabled = true,
        .sc_mmu = { .on = true },
    };
    struct ivpu_pt pgd = { 0 };
    struct ivpu_ctx ctx = { .sc = &sc, .ssid = 2, .pgd = &pgd,
        .njobs = 1, .nbos = 1 };
    struct uvm_object object = { 0 };
    struct ivpu_bo data = { .uobj = &object, .refs = 2, .busy = 1 };
    struct ivpu_bo *buffers[] = { &data };
    struct ivpu_job job = { .ctx = &ctx, .id = 7, .nbos = 1, .bos = buffers };

    LIST_INIT(&sc.sc_ctxs);
    LIST_INIT(&sc.sc_retained_bos);
    LIST_INIT(&ctx.bos);
    LIST_INSERT_HEAD(&sc.sc_ctxs, &ctx, link);
    LIST_INSERT_HEAD(&ctx.bos, &data, link);
    TAILQ_INIT(&sc.sc_jobs);
    TAILQ_INSERT_HEAD(&sc.sc_jobs, &job, link);
    ivpu_bo_close(&sc, &ctx, &data);

    sync_fails = true;
    ivpu_job_complete(&sc, 7, VPU_JSM_STATUS_SUCCESS);
    sync_fails = false;

    CHECK(sc.sc_stage == IVPU_STAGE_OFF && !sc.sc_mmu.on &&
        !sc.bus_master_enabled, "a failed invalidation stops the device");
    CHECK(object.unwired == !reset_fails,
        "pages go only after a successful reset");
    CHECK(sc.sc_restart == !reset_fails, "restart after a successful reset");
    if (reset_fails) {
        CHECK(sc.sc_dead && LIST_FIRST(&sc.sc_retained_bos) == &data,
            "a dead device keeps the buffer");
    }
}

/* The context of the job that violated its context cannot submit again. */
static void
exercise_violation(uint32_t status, bool faulty)
{
    struct ivpu_softc sc = { .sc_stage = IVPU_STAGE_RUN };
    struct ivpu_ctx ctx = { .sc = &sc, .njobs = 1 };
    struct ivpu_bo command = { .refs = 2, .busy = 1 };
    struct ivpu_bo *buffers[] = { &command };
    struct ivpu_job job = { .ctx = &ctx, .id = 9, .nbos = 1, .bos = buffers };

    TAILQ_INIT(&sc.sc_jobs);
    TAILQ_INSERT_HEAD(&sc.sc_jobs, &job, link);
    ivpu_job_complete(&sc, 9, status);
    CHECK(ctx.faulty == faulty, "faulty mark of the context");
    CHECK(command.job_status == status, "status of the job");
}

static void
exercise(bool reset_fails, bool close_triggers_reset)
{
    struct ivpu_softc sc = {
        .sc_stage = IVPU_STAGE_RUN, .sc_nopen = 1,
        .reset_fails = reset_fails, .bus_master_enabled = true,
    };
    struct ivpu_pt pgd = { 0 };
    struct ivpu_ctx ctx = { .sc = &sc, .ssid = 2, .pgd = &pgd,
        .njobs = 1, .nbos = 2 };
    struct uvm_object command_object = { 0 }, retained_object = { 0 };
    struct ivpu_bo command = { .uobj = &command_object, .refs = 2, .busy = 1 };
    struct ivpu_bo data = { .uobj = &retained_object, .refs = 2, .busy = 1 };
    struct ivpu_bo *buffers[] = { &command, &data };
    struct ivpu_job job = { .ctx = &ctx, .nbos = 2, .bos = buffers };
    struct file fp = { .f_data = &ctx };

    LIST_INIT(&sc.sc_ctxs);
    LIST_INIT(&sc.sc_retained_bos);
    LIST_INIT(&ctx.bos);
    LIST_INSERT_HEAD(&sc.sc_ctxs, &ctx, link);
    LIST_INSERT_HEAD(&ctx.bos, &command, link);
    LIST_INSERT_HEAD(&ctx.bos, &data, link);
    TAILQ_INIT(&sc.sc_jobs);
    TAILQ_INSERT_HEAD(&sc.sc_jobs, &job, link);
    ctx.cmdq[0].allocated = true;
    ctx.cmdq[0].registered = true;

    /* The job is the last owner of this mapped buffer. */
    ivpu_bo_close(&sc, &ctx, &data);
    CHECK(!retained_object.unwired, "closed handle leaves running job's data wired");
    CHECK(pgd.unmaps == 0, "closed handle leaves running job's data mapped");
    if (!close_triggers_reset) {
        ivpu_power_off(&sc);
        CHECK(command.job_status == 256, "pending command returns ABORTED");
        if (reset_fails) {
            CHECK(LIST_FIRST(&sc.sc_retained_bos) == &data,
                "job-only buffer must retain an owner");
            ivpu_bo_close(&sc, &ctx, &command);
            CHECK(LIST_FIRST(&sc.sc_retained_bos) == &command,
                "explicit buffer close must retain an owner after failed reset");
        }
    }
    CHECK(ivpu_close(&fp) == 0 && sc.sc_nopen == 0 && fp.f_data == NULL,
        "close must release the file descriptor");
    CHECK(!sc.bus_master_enabled, "must clear bus mastering on stop");
    CHECK(TAILQ_EMPTY(&sc.sc_jobs) && command.busy == 0 && data.busy == 0,
        "abort must complete in-flight jobs");
    CHECK(command.job_status == 256, "command completed with ABORTED");
    if (reset_fails) {
        CHECK(sc.sc_dead && sc.sc_stage == IVPU_STAGE_OFF, "failure leaves device dead");
        CHECK(!retained_object.unwired, "job-only data freed after failed reset");
        CHECK(!command_object.unwired, "command buffer freed after failed reset");
        CHECK(pgd.unmaps == 0, "DMA mapping removed after failed reset");
        CHECK(!pgd.freed, "context page tables freed after failed reset");
        CHECK(ctx.cmdq[0].allocated, "command queue freed after failed reset");
        CHECK(LIST_FIRST(&sc.sc_ctxs) == &ctx, "closed context must retain an owner");
        if (close_triggers_reset) {
            CHECK(LIST_FIRST(&sc.sc_retained_bos) == &data,
                "job-only buffer must retain an owner");
        }
    } else {
        CHECK(!sc.sc_dead && sc.sc_stage == IVPU_STAGE_OFF, "healthy stop reached OFF");
        CHECK(command_object.unwired && retained_object.unwired && pgd.freed,
            "normal stop and close must free DMA mappings");
        CHECK(pgd.unmaps == 2, "normal stop and close must remove both mappings");
        CHECK(!ctx.cmdq[0].allocated && LIST_EMPTY(&sc.sc_ctxs) &&
            LIST_EMPTY(&sc.sc_retained_bos), "normal close must reclaim the context");
    }
}

int
main(void)
{
    exercise(false, false);
    exercise(true, false);
    exercise(true, true);
    exercise_invalidation(false);
    exercise_invalidation(true);
    exercise_violation(VPU_JSM_STATUS_MVNCI_CONTEXT_VIOLATION_HW, true);
    exercise_violation(VPU_JSM_STATUS_SUCCESS, false);
    if (failures != 0) {
        fprintf(stderr, "%u failed checks\n", failures);
        return 1;
    }
    puts("7 DMA lifecycle scenarios passed");
    return 0;
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=Path(__file__).resolve().parents[4],
                        help="EmberBSD checkout to test (default: this tree)")
    parser.add_argument("--sanitize", action="store_true", help="enable ASan and UBSan")
    args = parser.parse_args()
    driver = args.source / "sys/dev/pci/ivpu"
    header = (driver / "ivpuvar.h").read_text()
    types = [re.search(rf"^struct {name} {{.*?^}};", header,
                       re.MULTILINE | re.DOTALL)[0]
             for name in ("ivpu_bo", "ivpu_cmdq", "ivpu_ctx", "ivpu_job")]
    mem = functions(driver / "ivpu_mem.c",
                    ("ivpu_bo_rele", "ivpu_bo_close", "ivpu_ctx_destroy"))
    job = functions(driver / "ivpu_job.c", ("ivpu_db_free", "ivpu_cmdq_free",
                    "ivpu_job_finish", "ivpu_job_complete", "ivpu_job_abort_all",
                    "ivpu_job_reset_queues"))
    mmu = functions(driver / "ivpu_mmu.c",
                    ("ivpu_mmu_confirm", "ivpu_mmu_flush"))
    power = functions(driver / "ivpu.c", ("ivpu_power_off", "ivpu_restart",
                      "ivpu_mmu_broken", "ivpu_recover"))
    release = functions(driver / "ivpu_job.c",
                        ("ivpu_cmdq_remove", "ivpu_job_ctx_release"))
    close = functions(driver / "ivpu.c", ("ivpu_close",))
    program = "\n".join((PREAMBLE, *types, DRIVER_DOUBLES, *mmu, *mem, *job,
                         *power, *release, *close, TESTS))
    with tempfile.TemporaryDirectory(prefix="ivpu-dma-") as scratch:
        source = Path(scratch) / "dma.c"
        result = Path(scratch) / "dma"
        source.write_text(program)
        cc = [os.environ.get("CC", "clang"), "-Wall", "-Wextra", "-Werror"]
        if args.sanitize:
            cc.append("-fsanitize=address,undefined")
        subprocess.run([*cc, str(source), "-o", str(result)], check=True)
        return subprocess.run([result], check=False).returncode


if __name__ == "__main__":
    raise SystemExit(main())
