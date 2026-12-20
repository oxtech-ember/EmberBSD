/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Copyright (c) 2026 EmberBSD contributors.
 *
 * QEMU model of the parts of the Intel NPU 3720 that the EmberBSD ivpu
 * driver uses.  It is a test double, not an emulator of the NPU: a "job" is
 * a small test command, not a network.
 *
 * The model checks what a real device would depend on.  It reads every byte
 * through the NPU MMU tables that the driver built in guest memory (stream
 * table, context descriptor, four page table levels).  A bad address makes
 * an MMU event, as on hardware.
 *
 * Build: see run.sh.  Properties:
 *   boot-fail=on  the firmware never reports ready
 *   no-reset=on   the reset bit never clears
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "qom/object.h"
#include "hw/pci/pci.h"
#include "hw/pci/pci_device.h"
#include "hw/pci/msi.h"
#include "hw/core/qdev-properties.h"

#define u8 uint8_t
#define u16 uint16_t
#define u32 uint32_t
#define u64 uint64_t
#define s32 int32_t
#include "ivpu-fake-vpu_boot_api.h"
#include "ivpu-fake-vpu_jsm_api.h"
#undef u8
#undef u16
#undef u32
#undef u64
#undef s32

#define TYPE_IVPU_FAKE "ivpu-fake"
OBJECT_DECLARE_SIMPLE_TYPE(IvpuFake, IVPU_FAKE)

#define LOG(...) do { fprintf(stderr, "ivpu-fake: " __VA_ARGS__); \
    fputc('\n', stderr); } while (0)

#define ADDR_MASK	0x000ffffffffff000ULL
#define FIFO_DEPTH	64
#define QUEUES		256
#define PENDING		128
#define RX_SLOTS	32
#define SLOT_HDR	64
#define SLOT_MSG	192

/* Test commands in a job's batch buffer. */
#define FJOB_MAGIC	0x424f4a46	/* "FJOB" */
enum { FJOB_COPY, FJOB_FAULT, FJOB_HANG, FJOB_VIOLATION };

struct fjob {
    uint32_t magic;
    uint32_t op;
    uint64_t src;
    uint64_t dst;
    uint64_t len;
};

struct ipc_hdr {
    uint32_t data_addr;
    uint32_t data_size;
    uint16_t channel;
    uint8_t src_node;
    uint8_t dst_node;
    uint8_t status;
} QEMU_PACKED;

struct queue {
    bool used;
    bool registered;
    uint32_t ssid, db, size;
    uint64_t id, base;
};

struct done {
    uint32_t job_id, status, ssid, db;
    uint64_t cmdq_id;
};

struct IvpuFake {
    PCIDevice pdev;
    MemoryRegion bar0, bar4;
    GHashTable *regs;		/* BAR 0 registers by offset */
    uint32_t btrs[0x1000 / 4];
    uint32_t icb_status, icb_enable;
    uint32_t fifo[FIFO_DEPTH];
    unsigned fifo_head, fifo_len;
    QEMUTimer *boot_timer, *job_timer;
    uint64_t entry;
    bool running, hung;
    uint64_t heartbeat;
    uint64_t rx_base;
    uint32_t rx_size;
    unsigned rx_next;
    struct queue queues[QUEUES];
    struct done pending[PENDING];
    unsigned npending;
    bool boot_fail, no_reset;
};

/* Registers of BAR 0 that have a behavior. */
#define R_HSS_RST_CLR		0x00000098
#define R_NOC_QREQN		0x00000154
#define R_NOC_QACCEPTN		0x00000158
#define R_NOC_QDENY		0x0000015c
#define R_TOP_QREQN		0x00000160
#define R_TOP_QACCEPTN		0x00000164
#define R_TOP_QDENY		0x00000168
#define R_ICB_STATUS0		0x00010210
#define R_ICB_CLEAR0		0x00010220
#define R_ICB_ENABLE0		0x00010240
#define R_IPC_RX_ADDR		0x000200f4
#define R_IPC_RX_STAT		0x000200fc
#define R_ISLAND_EN0		0x00030024
#define R_ISLAND_STATUS0	0x0003002c
#define R_LOADING_LO		0x00041040
#define R_MMU_CR0		0x00200020
#define R_MMU_CR0ACK		0x00200024
#define R_MMU_IRQ_CTRL		0x00200050
#define R_MMU_IRQ_CTRLACK	0x00200054
#define R_MMU_STRTAB		0x00200080
#define R_MMU_CMDQ_BASE		0x00200090
#define R_MMU_CMDQ_PROD		0x00200098
#define R_MMU_CMDQ_CONS		0x0020009c
#define R_MMU_EVTQ_BASE		0x002000a0
#define R_MMU_EVTQ_PROD		0x002100a8
#define R_CPU_IPC_TX		0x060200f0
#define R_DOORBELL		0x06300000

#define ICB_IPC			(1u << 4)
#define ICB_MMU_EVTQ		(1u << 5)

/* Buttress offsets. */
#define B_WP_PAYLOAD1		0x000c
#define B_WP_CMD		0x0014
#define B_FMIN			0x0024
#define B_FMAX			0x0028
#define B_GLOBAL_MASK		0x0034
#define B_PLL_STATUS		0x0040
#define B_STATUS		0x0044
#define B_IP_RESET		0x0050

static uint32_t reg_get(IvpuFake *s, hwaddr off)
{
    return GPOINTER_TO_UINT(g_hash_table_lookup(s->regs,
                                                GUINT_TO_POINTER(off)));
}

static void reg_set(IvpuFake *s, hwaddr off, uint32_t val)
{
    g_hash_table_insert(s->regs, GUINT_TO_POINTER(off),
                        GUINT_TO_POINTER(val));
}

static uint64_t reg64(IvpuFake *s, hwaddr off)
{
    return reg_get(s, off) | (uint64_t)reg_get(s, off + 4) << 32;
}

static void irq_update(IvpuFake *s)
{
    if ((s->icb_status & s->icb_enable) &&
        !(s->btrs[B_GLOBAL_MASK / 4] & 1) && msi_enabled(&s->pdev)) {
        msi_notify(&s->pdev, 0);
    }
}

static void irq_raise(IvpuFake *s, uint32_t bits)
{
    s->icb_status |= bits;
    irq_update(s);
}

/* The NPU MMU. */

static bool phys_read(IvpuFake *s, uint64_t pa, void *buf, size_t len)
{
    return pci_dma_read(&s->pdev, pa, buf, len) == MEMTX_OK;
}

static bool phys_write(IvpuFake *s, uint64_t pa, const void *buf, size_t len)
{
    return pci_dma_write(&s->pdev, pa, buf, len) == MEMTX_OK;
}

static void mmu_fault(IvpuFake *s, uint32_t ssid, uint64_t va,
                      const char *why)
{
    uint64_t base = reg64(s, R_MMU_EVTQ_BASE) & 0x000fffffffffffe0ULL;
    uint32_t prod = reg_get(s, R_MMU_EVTQ_PROD);
    uint32_t evt[8] = { 0 };

    LOG("MMU fault context %u address %#" PRIx64 ": %s", ssid, va, why);
    if (!(reg_get(s, R_MMU_CR0) & (1 << 2))) {
        return;
    }
    evt[0] = 0x10 | (ssid << 12);
    evt[4] = va;
    evt[5] = va >> 32;
    phys_write(s, base + (prod & 15) * 32, evt, sizeof(evt));
    reg_set(s, R_MMU_EVTQ_PROD, (prod + 1) & 31);
    irq_raise(s, ICB_MMU_EVTQ);
}

/* Walk the tables that the driver built.  Return NULL or the reason. */
static const char *mmu_walk(IvpuFake *s, uint32_t ssid, uint64_t va,
                            uint64_t *pa)
{
    uint64_t ste[2], ste3[2], cd[2], e, table;
    uint64_t strtab = reg64(s, R_MMU_STRTAB) & 0x000fffffffffffc0ULL;
    int level;

    if (!(reg_get(s, R_MMU_CR0) & 1)) {
        return "translation is off";
    }
    if (!phys_read(s, strtab, ste, sizeof(ste)) ||
        !phys_read(s, strtab + 3 * 64, ste3, sizeof(ste3))) {
        return "stream table not readable";
    }
    if (ste[0] != ste3[0] || !(ste[0] & 1) || ((ste[0] >> 1) & 7) != 5) {
        return "bad stream table entry";
    }
    if (ssid >= (1u << (ste[0] >> 59))) {
        return "context above the table";
    }
    if (!phys_read(s, (ste[0] & 0x000fffffffffffc0ULL) + ssid * 64, cd,
                   sizeof(cd))) {
        return "context table not readable";
    }
    if (!(cd[0] & (1ULL << 31)) || !(cd[0] & (1ULL << 41)) ||
        (cd[0] & 63) != 16) {
        return "invalid context descriptor";
    }
    table = cd[1] & ADDR_MASK;
    for (level = 0; level < 4; level++) {
        unsigned idx = (va >> (39 - 9 * level)) & 511;

        if (!phys_read(s, table + idx * 8, &e, sizeof(e))) {
            return "page table not readable";
        }
        if ((e & 3) != 3) {
            return "not mapped";
        }
        table = e & ADDR_MASK;
    }
    if (!(e & (1 << 10))) {
        return "access flag clear";
    }
    *pa = table | (va & 0xfff);
    return NULL;
}

static bool va_rw(IvpuFake *s, uint32_t ssid, uint64_t va, void *buf,
                  size_t len, bool write)
{
    uint8_t *p = buf;

    while (len > 0) {
        size_t n = MIN(len, 4096 - (va & 0xfff));
        uint64_t pa;
        const char *why = mmu_walk(s, ssid, va, &pa);

        if (why == NULL &&
            !(write ? phys_write(s, pa, p, n) : phys_read(s, pa, p, n))) {
            why = "bus error";
        }
        if (why != NULL) {
            mmu_fault(s, ssid, va, why);
            return false;
        }
        va += n;
        p += n;
        len -= n;
    }
    return true;
}

#define va_read(s, ssid, va, buf, len)	va_rw(s, ssid, va, buf, len, false)
#define va_write(s, ssid, va, buf, len)	va_rw(s, ssid, va, (void *)(buf), \
                                              len, true)

static void mmu_commands(IvpuFake *s)
{
    uint64_t base = reg64(s, R_MMU_CMDQ_BASE) & 0x000fffffffffffe0ULL;
    uint32_t prod = reg_get(s, R_MMU_CMDQ_PROD) & 31;
    uint32_t cons = reg_get(s, R_MMU_CMDQ_CONS) & 31;

    if (!(reg_get(s, R_MMU_CR0) & (1 << 3))) {
        return;
    }
    while (cons != prod) {
        uint64_t cmd[2];
        uint8_t op;

        if (!phys_read(s, base + (cons & 15) * 16, cmd, sizeof(cmd))) {
            LOG("command queue not readable");
            return;
        }
        op = cmd[0] & 0xff;
        if (op != 0x04 && op != 0x11 && op != 0x30 && op != 0x46) {
            LOG("unknown MMU command %#x", op);
        }
        cons = (cons + 1) & 31;
    }
    reg_set(s, R_MMU_CMDQ_CONS, cons);
}

/* Messages to the host. */

static void fifo_push(IvpuFake *s, uint32_t addr)
{
    if (s->fifo_len == FIFO_DEPTH) {
        LOG("receive FIFO full");
        return;
    }
    s->fifo[(s->fifo_head + s->fifo_len++) % FIFO_DEPTH] = addr;
}

static void ipc_send(IvpuFake *s, uint16_t channel,
                     const struct vpu_ipc_msg *msg)
{
    struct ipc_hdr hdr = { 0 };
    uint64_t hdr_va, msg_va;
    unsigned slot = s->rx_next++ % RX_SLOTS;

    hdr_va = s->rx_base + slot * SLOT_HDR;
    msg_va = s->rx_base + s->rx_size / 2 + slot * SLOT_MSG;
    hdr.src_node = 1;
    hdr.status = 1;
    hdr.channel = channel;
    if (msg == NULL) {
        hdr.data_addr = 0x424f4f54;	/* boot message */
    } else {
        hdr.data_addr = msg_va;
        hdr.data_size = sizeof(*msg);
        if (!va_write(s, 0, msg_va, msg, sizeof(*msg))) {
            return;
        }
    }
    if (!va_write(s, 0, hdr_va, &hdr, sizeof(hdr))) {
        return;
    }
    fifo_push(s, hdr_va);
    irq_raise(s, ICB_IPC);
}

static struct queue *queue_find(IvpuFake *s, uint64_t id)
{
    int i;

    for (i = 0; i < QUEUES; i++) {
        if (s->queues[i].used && s->queues[i].id == id) {
            return &s->queues[i];
        }
    }
    return NULL;
}

static void ipc_receive(IvpuFake *s, uint32_t hdr_va)
{
    struct ipc_hdr hdr;
    struct vpu_ipc_msg req, rsp;
    struct queue *q;
    uint8_t freed = 0;
    int i;

    if (!s->running) {
        LOG("message before the firmware runs");
        return;
    }
    if (!va_read(s, 0, hdr_va, &hdr, sizeof(hdr)) || hdr.status != 1 ||
        !va_read(s, 0, hdr.data_addr, &req, sizeof(req))) {
        LOG("bad message");
        return;
    }
    va_write(s, 0, hdr_va + offsetof(struct ipc_hdr, status), &freed, 1);

    memset(&rsp, 0, sizeof(rsp));
    rsp.request_id = req.request_id;
    rsp.status = VPU_IPC_MSG_ALLOCATED;
    rsp.result = VPU_JSM_STATUS_SUCCESS;

    switch (req.type) {
    case VPU_IPC_MSG_QUERY_ENGINE_HB:
        rsp.type = VPU_IPC_MSG_QUERY_ENGINE_HB_DONE;
        if (!s->hung) {
            s->heartbeat++;
        }
        rsp.payload.query_engine_hb_done.heartbeat = s->heartbeat;
        break;
    case VPU_IPC_MSG_SET_PRIORITY_BAND_SETUP:
        rsp.type = VPU_IPC_MSG_SET_PRIORITY_BAND_SETUP_RSP;
        break;
    case VPU_IPC_MSG_CREATE_CMD_QUEUE:
        rsp.type = VPU_IPC_MSG_CREATE_CMD_QUEUE_RSP;
        for (i = 0; i < QUEUES && s->queues[i].used; i++) {
        }
        if (i == QUEUES || queue_find(s, req.payload.hws_create_cmdq.cmdq_id)) {
            rsp.result = VPU_JSM_STATUS_PROCESSING_ERR;
            break;
        }
        q = &s->queues[i];
        q->used = true;
        q->id = req.payload.hws_create_cmdq.cmdq_id;
        q->ssid = req.payload.hws_create_cmdq.host_ssid;
        q->base = req.payload.hws_create_cmdq.cmdq_base;
        q->size = req.payload.hws_create_cmdq.cmdq_size;
        break;
    case VPU_IPC_MSG_SET_CONTEXT_SCHED_PROPERTIES:
        rsp.type = VPU_IPC_MSG_SET_CONTEXT_SCHED_PROPERTIES_RSP;
        break;
    case VPU_IPC_MSG_HWS_REGISTER_DB:
        rsp.type = VPU_IPC_MSG_REGISTER_DB_DONE;
        q = queue_find(s, req.payload.hws_register_db.cmdq_id);
        if (q == NULL) {
            rsp.result = VPU_JSM_STATUS_PROCESSING_ERR;
            break;
        }
        q->db = req.payload.hws_register_db.db_id;
        q->registered = true;
        break;
    case VPU_IPC_MSG_UNREGISTER_DB:
        rsp.type = VPU_IPC_MSG_UNREGISTER_DB_DONE;
        for (i = 0; i < QUEUES; i++) {
            if (s->queues[i].db == req.payload.unregister_db.db_idx) {
                s->queues[i].registered = false;
            }
        }
        break;
    case VPU_IPC_MSG_DESTROY_CMD_QUEUE:
        rsp.type = VPU_IPC_MSG_DESTROY_CMD_QUEUE_RSP;
        q = queue_find(s, req.payload.hws_destroy_cmdq.cmdq_id);
        if (q == NULL) {
            rsp.result = VPU_JSM_STATUS_PROCESSING_ERR;
        } else {
            memset(q, 0, sizeof(*q));
        }
        break;
    case VPU_IPC_MSG_SSID_RELEASE:
        /* As the 37XX firmware: it rejects this with hardware scheduling. */
        rsp.type = VPU_IPC_MSG_SSID_RELEASE_DONE;
        rsp.result = VPU_JSM_STATUS_PROCESSING_ERR;
        break;
    default:
        LOG("unknown message %#x", req.type);
        return;
    }
    ipc_send(s, hdr.channel, &rsp);
}

/* Jobs. */

static void job_timer(void *opaque)
{
    IvpuFake *s = opaque;
    unsigned i;

    for (i = 0; i < s->npending; i++) {
        struct vpu_ipc_msg msg;

        memset(&msg, 0, sizeof(msg));
        msg.type = VPU_IPC_MSG_JOB_DONE;
        msg.status = VPU_IPC_MSG_ALLOCATED;
        msg.payload.job_done.db_idx = s->pending[i].db;
        msg.payload.job_done.job_id = s->pending[i].job_id;
        msg.payload.job_done.job_status = s->pending[i].status;
        msg.payload.job_done.host_ssid = s->pending[i].ssid;
        msg.payload.job_done.cmdq_id = s->pending[i].cmdq_id;
        ipc_send(s, VPU_IPC_CHAN_JOB_RET, &msg);
    }
    s->npending = 0;
}

/*
 * A command buffer as user space builds it for a network, firmware job
 * interface 4.
 */
struct batch_header {
    uint32_t size;              /* of this header and the commands */
    uint32_t first;             /* offset of the first command */
    uint32_t api_version;
    uint32_t reserved;
    uint64_t descriptor_heap;
    uint64_t timestamp;
    uint64_t fence_heap;
    uint64_t context_save_area;
};

struct batch_command {
    uint16_t type;
    uint16_t size;
    uint32_t reserved;
    uint64_t inference_id;
    uint64_t address;           /* of the host mapped inference */
    uint32_t width;
    uint32_t reserved2;
};

#define CMD_NOP         0x0001
#define CMD_INFERENCE   0x0306
#define BATCH_SIZE_MAX  0x1000

/*
 * Check such a buffer.  The model computes nothing: it succeeds if the NPU
 * could reach the context save area and the descriptor of each inference.
 * Return false after an MMU fault.
 */
static bool batch_run(IvpuFake *s, uint32_t ssid, const struct vpu_job *job,
                      uint32_t *status)
{
    struct batch_header h;
    unsigned inferences = 0;
    uint8_t area[64];
    uint32_t off;

    *status = VPU_JSM_STATUS_PARSING_ERR;
    if (!va_read(s, ssid, job->batch_buf_addr, &h, sizeof(h))) {
        return false;
    }
    if (h.api_version >> 16 != 4 || h.first < sizeof(h) ||
        h.size > BATCH_SIZE_MAX || h.first > h.size) {
        LOG("job %#x: not a command buffer", job->job_id);
        return true;
    }
    if (!va_write(s, ssid, h.context_save_area, memset(area, 0, sizeof(area)),
                  sizeof(area))) {
        return false;
    }
    for (off = h.first; off < h.size;) {
        struct batch_command c = { 0 };
        uint64_t va = job->batch_buf_addr + off;

        if (!va_read(s, ssid, va, &c, 4)) {
            return false;
        }
        if (c.size < 4 || (c.size & 3) != 0 || c.size > h.size - off) {
            LOG("job %#x: bad command size %u", job->job_id, c.size);
            return true;
        }
        if (c.type == CMD_INFERENCE) {
            g_autofree uint8_t *descriptor = NULL;

            if (c.size != sizeof(c) || !va_read(s, ssid, va, &c, sizeof(c))) {
                return c.size != sizeof(c);
            }
            if (c.width == 0 || c.width > MiB) {
                LOG("job %#x: bad descriptor size %u", job->job_id, c.width);
                return true;
            }
            descriptor = g_malloc(c.width);
            if (!va_read(s, ssid, c.address, descriptor, c.width)) {
                return false;
            }
            LOG("job %#x: inference, descriptor of %u bytes", job->job_id,
                c.width);
            inferences++;
        } else if (c.type != CMD_NOP) {
            LOG("job %#x: command %#x", job->job_id, c.type);
            return true;
        }
        off += c.size;
    }
    if (inferences > 0) {
        *status = VPU_JSM_STATUS_SUCCESS;
    }
    return true;
}

static void job_run(IvpuFake *s, struct queue *q, const struct vpu_job *job)
{
    struct fjob cmd;
    struct done d = {
        .job_id = job->job_id, .status = VPU_JSM_STATUS_SUCCESS,
        .ssid = q->ssid, .db = q->db, .cmdq_id = q->id,
    };
    uint8_t byte = 0;
    g_autofree uint8_t *data = NULL;

    /* The preemption buffers must be writable in the job's context. */
    if (job->primary_preempt_buf_size != 0 &&
        !va_write(s, q->ssid, job->primary_preempt_buf_addr +
                  job->primary_preempt_buf_size - 1, &byte, 1)) {
        return;
    }
    if (job->secondary_preempt_buf_size != 0 &&
        !va_write(s, q->ssid, job->secondary_preempt_buf_addr, &byte, 1)) {
        return;
    }
    if (!va_read(s, q->ssid, job->batch_buf_addr, &cmd, sizeof(cmd))) {
        return;
    }
    if (cmd.magic != FJOB_MAGIC) {
        if (!batch_run(s, q->ssid, job, &d.status)) {
            return;
        }
    } else if (cmd.op == FJOB_COPY && cmd.len <= 16 * MiB) {
        data = g_malloc(cmd.len);
        if (!va_read(s, q->ssid, cmd.src, data, cmd.len) ||
            !va_write(s, q->ssid, cmd.dst, data, cmd.len)) {
            return;
        }
    } else if (cmd.op == FJOB_FAULT) {
        va_read(s, q->ssid, cmd.src, &byte, 1);
        return;
    } else if (cmd.op == FJOB_HANG) {
        LOG("job %#x: hang", job->job_id);
        s->hung = true;
        return;
    } else if (cmd.op == FJOB_VIOLATION) {
        d.status = VPU_JSM_STATUS_MVNCI_CONTEXT_VIOLATION_HW;
    } else {
        d.status = VPU_JSM_STATUS_PARSING_ERR;
    }
    if (s->npending == PENDING) {
        LOG("too many finished jobs");
        return;
    }
    s->pending[s->npending++] = d;
    timer_mod(s->job_timer, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 2);
}

static void doorbell(IvpuFake *s, unsigned db)
{
    const uint32_t slots = (4096 - sizeof(struct vpu_job_queue_header)) /
        sizeof(union vpu_jobq_slot);
    struct queue *q = NULL;
    struct vpu_job_queue_header h;
    int i;

    for (i = 0; i < QUEUES; i++) {
        if (s->queues[i].used && s->queues[i].registered &&
            s->queues[i].db == db) {
            q = &s->queues[i];
        }
    }
    if (q == NULL || s->hung) {
        LOG("doorbell %u ignored", db);
        return;
    }
    if (!va_read(s, 0, q->base, &h, sizeof(h))) {
        return;
    }
    while (h.head != h.tail && h.head < slots && h.tail < slots && !s->hung) {
        union vpu_jobq_slot slot;

        if (!va_read(s, 0, q->base + sizeof(h) + h.head * sizeof(slot),
                     &slot, sizeof(slot))) {
            return;
        }
        h.head = (h.head + 1) % slots;
        va_write(s, 0, q->base + offsetof(struct vpu_job_queue_header, head),
                 &h.head, sizeof(h.head));
        job_run(s, q, &slot.job);
    }
}

/* Firmware start. */

static void boot_timer(void *opaque)
{
    IvpuFake *s = opaque;
    struct vpu_boot_params bp;
    uint64_t desc[2], bp_va = 0x84800000;

    if (!va_read(s, 0, s->entry, desc, sizeof(desc))) {
        LOG("entry point not mapped");
        return;
    }
    if (memcmp(&desc[0], "IVPUFAKE", 8) == 0) {
        bp_va = desc[1];
    }
    if (!va_read(s, 0, bp_va, &bp, sizeof(bp))) {
        return;
    }
    if (bp.magic != VPU_BOOT_PARAMS_MAGIC ||
        bp.vpu_scheduling_mode != VPU_SCHEDULING_MODE_HW ||
        bp.ipc_header_area_size < RX_SLOTS * SLOT_HDR ||
        bp.ipc_payload_area_size < RX_SLOTS * SLOT_MSG ||
        bp.ipc_payload_area_start !=
        bp.ipc_header_area_start + bp.ipc_header_area_size ||
        bp.ipc_header_area_start < bp.shared_region_base ||
        bp.min_freq_pll_ratio == 0 || bp.watchdog_irq_mss != 32) {
        LOG("bad boot parameters");
        return;
    }
    s->rx_base = bp.ipc_header_area_start;
    s->rx_size = bp.ipc_header_area_size + bp.ipc_payload_area_size;
    s->running = true;
    LOG("firmware started, entry %#" PRIx64, s->entry);
    ipc_send(s, 0x3ff, NULL);
}

static void device_state_reset(IvpuFake *s)
{
    g_hash_table_remove_all(s->regs);
    s->icb_status = s->icb_enable = 0;
    s->fifo_head = s->fifo_len = 0;
    s->running = s->hung = false;
    s->heartbeat = 0;
    s->rx_next = 0;
    s->npending = 0;
    memset(s->queues, 0, sizeof(s->queues));
    timer_del(s->boot_timer);
    timer_del(s->job_timer);
    s->btrs[B_GLOBAL_MASK / 4] = 1;
}

/* BAR 0. */

static uint64_t bar0_read(void *opaque, hwaddr off, unsigned size)
{
    IvpuFake *s = opaque;
    uint32_t val;

    if (size == 8) {
        return bar0_read(opaque, off, 4) |
            bar0_read(opaque, off + 4, 4) << 32;
    }
    switch (off) {
    case R_HSS_RST_CLR:
    case R_NOC_QDENY:
    case R_TOP_QDENY:
        return 0;
    case R_NOC_QACCEPTN:
        return reg_get(s, R_NOC_QREQN);
    case R_TOP_QACCEPTN:
        return reg_get(s, R_TOP_QREQN);
    case R_ISLAND_STATUS0:
        return reg_get(s, R_ISLAND_EN0);
    case R_ICB_STATUS0:
        return s->icb_status;
    case R_IPC_RX_STAT:
        return MIN(s->fifo_len, 255) << 16;
    case R_IPC_RX_ADDR:
        if (s->fifo_len == 0) {
            return 0;
        }
        val = s->fifo[s->fifo_head];
        s->fifo_head = (s->fifo_head + 1) % FIFO_DEPTH;
        s->fifo_len--;
        return val;
    case R_MMU_CR0ACK:
        return reg_get(s, R_MMU_CR0);
    case R_MMU_IRQ_CTRLACK:
        return reg_get(s, R_MMU_IRQ_CTRL);
    default:
        return reg_get(s, off);
    }
}

static void bar0_write(void *opaque, hwaddr off, uint64_t val, unsigned size)
{
    IvpuFake *s = opaque;

    if (size == 8) {
        bar0_write(opaque, off, val & 0xffffffff, 4);
        bar0_write(opaque, off + 4, val >> 32, 4);
        return;
    }
    if (off >= R_DOORBELL && off < R_DOORBELL + 256 * 0x1000) {
        if (val & 1) {
            doorbell(s, (off - R_DOORBELL) / 0x1000);
        }
        return;
    }
    switch (off) {
    case R_ICB_CLEAR0:
        s->icb_status &= ~val;
        return;
    case R_ICB_ENABLE0:
        s->icb_enable = val;
        irq_update(s);
        return;
    case R_CPU_IPC_TX:
        ipc_receive(s, val);
        return;
    }
    reg_set(s, off, val);
    if (off == R_MMU_CMDQ_PROD) {
        mmu_commands(s);
    } else if (off == R_LOADING_LO && (val & 1)) {
        s->entry = (uint64_t)(val & ~1ULL) << 9;
        if (!s->boot_fail) {
            timer_mod(s->boot_timer,
                      qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 20);
        }
    }
}

static const MemoryRegionOps bar0_ops = {
    .read = bar0_read,
    .write = bar0_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 8 },
    .impl = { .min_access_size = 4, .max_access_size = 8 },
};

/* BAR 4: the buttress. */

static uint64_t bar4_read(void *opaque, hwaddr off, unsigned size)
{
    IvpuFake *s = opaque;
    bool clock = (s->btrs[B_WP_PAYLOAD1 / 4] & 0xffff) != 0;

    switch (off) {
    case B_FMIN:
        return (14 << 8) | 10;
    case B_FMAX:
        return 39;
    case B_PLL_STATUS:
        return clock ? 2 : 0;
    case B_STATUS:
        return clock ? 1 : 0;
    default:
        return s->btrs[off / 4];
    }
}

static void bar4_write(void *opaque, hwaddr off, uint64_t val, unsigned size)
{
    IvpuFake *s = opaque;

    switch (off) {
    case B_WP_CMD:
        s->btrs[off / 4] = val & ~1u;
        return;
    case B_IP_RESET:
        if (val & 1) {
            if (s->no_reset) {
                s->btrs[off / 4] = 1;
                return;
            }
            LOG("reset");
            device_state_reset(s);
        }
        return;
    case 0x0000:	/* interrupt status: nothing is ever set */
        return;
    case B_GLOBAL_MASK:
        s->btrs[off / 4] = val;
        irq_update(s);
        return;
    default:
        s->btrs[off / 4] = val;
    }
}

static const MemoryRegionOps bar4_ops = {
    .read = bar4_read,
    .write = bar4_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static void ivpu_fake_realize(PCIDevice *pdev, Error **errp)
{
    IvpuFake *s = IVPU_FAKE(pdev);

    pci_config_set_interrupt_pin(pdev->config, 1);
    if (msi_init(pdev, 0, 1, true, false, errp)) {
        return;
    }
    s->regs = g_hash_table_new(NULL, NULL);
    s->boot_timer = timer_new_ms(QEMU_CLOCK_VIRTUAL, boot_timer, s);
    s->job_timer = timer_new_ms(QEMU_CLOCK_VIRTUAL, job_timer, s);
    device_state_reset(s);

    memory_region_init_io(&s->bar0, OBJECT(s), &bar0_ops, s, "ivpu-regv",
                          128 * MiB);
    pci_register_bar(pdev, 0, PCI_BASE_ADDRESS_SPACE_MEMORY |
                     PCI_BASE_ADDRESS_MEM_TYPE_64, &s->bar0);
    memory_region_init_io(&s->bar4, OBJECT(s), &bar4_ops, s, "ivpu-regb",
                          4 * KiB);
    pci_register_bar(pdev, 4, PCI_BASE_ADDRESS_SPACE_MEMORY |
                     PCI_BASE_ADDRESS_MEM_TYPE_64, &s->bar4);
}

static void ivpu_fake_exit(PCIDevice *pdev)
{
    IvpuFake *s = IVPU_FAKE(pdev);

    timer_free(s->boot_timer);
    timer_free(s->job_timer);
    g_hash_table_destroy(s->regs);
    msi_uninit(pdev);
}

static const Property ivpu_fake_props[] = {
    DEFINE_PROP_BOOL("boot-fail", IvpuFake, boot_fail, false),
    DEFINE_PROP_BOOL("no-reset", IvpuFake, no_reset, false),
};

static void ivpu_fake_class_init(ObjectClass *class, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(class);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(class);

    k->realize = ivpu_fake_realize;
    k->exit = ivpu_fake_exit;
    k->vendor_id = PCI_VENDOR_ID_INTEL;
    k->device_id = 0xad1d;
    k->revision = 1;
    k->class_id = 0x1200;	/* processing accelerator */
    device_class_set_props(dc, ivpu_fake_props);
    set_bit(DEVICE_CATEGORY_MISC, dc->categories);
}

static const TypeInfo ivpu_fake_types[] = {
    {
        .name          = TYPE_IVPU_FAKE,
        .parent        = TYPE_PCI_DEVICE,
        .instance_size = sizeof(IvpuFake),
        .class_init    = ivpu_fake_class_init,
        .interfaces    = (const InterfaceInfo[]) {
            { INTERFACE_CONVENTIONAL_PCI_DEVICE },
            { },
        },
    }
};

DEFINE_TYPES(ivpu_fake_types)
