/* SPDX-License-Identifier: BSD-2-Clause */
/* Exercise the actual register operations with two different roots. The
 * global scheduler must retain the peer even when the first job is removed. */
static void
shared_slot_tests(void)
{
    struct cixvpu_engine engine = {0};
    struct cixvpu_acpi_boot boots[2] = {0};
    struct cixvpu_lease leases[2] = {0};
    uint32_t *regs = boot_regs[1];

    boot_fixture();
    engine.power_owner = &boots[0];
    engine.power_owner->control.bsh = 1;
    boot_fw_running = true;
    regs[4 / 4] = 1;
    for (unsigned int slot = 0; slot < 2; slot++) {
        unsigned int base = (0x200 + 0x40 * slot) / 4;
        engine.slots[slot] = &leases[slot];
        leases[slot].slot = slot;
        leases[slot].engine = &engine;
        leases[slot].boot = &boots[slot];
        boots[slot].runtime = &leases[slot];
        boots[slot].root_control = 0x1234 + slot;
        regs[base + 4 / 4] = boots[slot].root_control;
        regs[base + 8 / 4] = 1;
        regs[base + 12 / 4] = 1;
        regs[base + 20 / 4] = 1;
        CHECK(cixvpu_boot_core_valid(&boots[slot], slot));
        CHECK(!cixvpu_boot_core_valid(&boots[slot], 1 - slot));
    }
    for (unsigned int first = 0; first < 2; first++) {
        unsigned int peer = 1 - first;
        unsigned int peer_bit = 1U << peer;
        regs[0x14 / 4] = 0x0f0f0f0f;
        CHECK(cixvpu_shared_queue(&boots[first], false) == 0);
        CHECK(cixvpu_shared_queue(&boots[peer], false) == 0);
        CHECK(regs[0x14 / 4] == (0x0f0f0000U | first | (peer << 8)));
        CHECK(cixvpu_shared_queue(&boots[peer], false) == 0);
        CHECK(regs[0x14 / 4] == (0x0f0f0000U | first | (peer << 8)));
        CHECK(cixvpu_shared_queue(&boots[first], true) == 0);
        CHECK(regs[0x14 / 4] == (0x0f0f0f00U | peer));
        CHECK(cixvpu_runtime_slot_idle(&boots[first], regs[0x10 / 4],
            regs[0x14 / 4], peer_bit));
        CHECK(!cixvpu_runtime_slot_idle(&boots[peer], regs[0x10 / 4],
            regs[0x14 / 4], peer_bit));
        CHECK(cixvpu_slot_irq(&boots[first], peer_bit) == 0);
        CHECK(!cixvpu_runtime_slot_idle(&boots[first], 0xffff, 0x0f0f0f0f, 4));
        leases[peer].joined = true;
        CHECK(cixvpu_shared_queue(&boots[first], false) == EBUSY);
        CHECK(regs[0x14 / 4] == (0x0f0f0f00U | peer));
        leases[peer].joined = false;
        regs[0x14 / 4] = 0x0f0f0f02;
        CHECK(cixvpu_shared_queue(&boots[first], true) == EBUSY);
        CHECK(regs[0x14 / 4] == 0x0f0f0f02 && regs[4 / 4] == 1);
    }
}

/* #20 observed completed buffer publication, no frame returns, and IDLE.
 * Test both repeated IDLE and a SWITCH_OUT racing the last notification.
 * No further input submission is available to wake this slot. */
static void
runtime_service_tests(void)
{
    struct cixvpu_engine engine = {0};
    struct cixvpu_acpi_boot boot = {0};
    struct cixvpu_lease peer = {0}, lease = {0};
    struct cixvpu_acpi_runtime_irq irq = {.root = 0x1234, .bound = true};
    struct cixvpu_queue_event e = {.kind = CIXVPU_Q_IDLE};
    uint32_t *regs = boot_regs[1];
    unsigned int base = 0x240 / 4;
    boot_fixture();
    boot_fw_running = runtime_service_fixture = true;
    runtime_jobs = runtime_idle_acks = runtime_switch_requests = 0;
    engine.slots[0] = &peer;
    engine.slots[1] = &lease;
    engine.power_owner = &boot;
    boot.control.bsh = 1;
    boot.root_control = irq.root;
    boot.runtime = &lease;
    boot.prepared = (struct cixvpu_prepared *)(void *)&lease;
    lease.engine = &engine;
    lease.slot = 1;
    lease.boot = &boot;
    lease.irq = &irq;
    lease.irq_generation = 1;
    lease.live = true;
    regs[1] = 1;
    regs[0x14 / 4] = 0x0f0f0f00; /* Peer has one pending job. */
    regs[base + 4 / 4] = irq.root;
    regs[base + 8 / 4] = regs[base + 12 / 4] = regs[base + 20 / 4] = 1;
    CHECK(cixvpu_engine_notify(&lease) == 0);  /* output empty buffer */
    CHECK(cixvpu_engine_notify(&lease) == 0);  /* input picture */
    CHECK(cixvpu_engine_event(&lease, &e) == 0);
    CHECK(cixvpu_engine_event(&lease, &e) == 0);
    CHECK(runtime_idle_acks == 2 && runtime_jobs == 0 && runtime_switch_requests == 1);
    /* New work can cross a SWITCH request still in the firmware ring.
     * Continued IDLE responses get ACKs but not a second in-flight switch. */
    CHECK(cixvpu_engine_notify(&lease) == 0);
    CHECK(cixvpu_engine_event(&lease, &e) == 0);
    CHECK(cixvpu_engine_event(&lease, &e) == 0);
    CHECK(runtime_idle_acks == 4 && runtime_jobs == 0 && runtime_switch_requests == 1);
    e.kind = CIXVPU_Q_RESPONSE;
    e.response.kind = CIXVPU_COMMAND_JOB_DEQUEUED;
    CHECK(cixvpu_engine_event(&lease, &e) == 0);
    CHECK(runtime_jobs == 1);
    e.response.kind = CIXVPU_COMMAND_SWITCH_OUT;
    e.response.switch_core = 1;
    CHECK(cixvpu_engine_event(&lease, &e) == 0);
    CHECK(regs[0x14 / 4] == 0x0f0f0100 && runtime_jobs == 1);
    CHECK(cixvpu_engine_notify(&lease) == 0 && runtime_jobs == 1);
    CHECK(cixvpu_engine_notify(&lease) == 0 && runtime_jobs == 1);
    e.response.kind = CIXVPU_COMMAND_SWITCH_IN;
    CHECK(cixvpu_engine_event(&lease, &e) == 0);
    CHECK(!boot.report.switched_away);
    e.response.kind = CIXVPU_COMMAND_SWITCH_OUT;
    /* #19: a peer waited until the first owner's STOP despite separate
     * CORELSID values. A live competitor must end the solo owner's
     * unlimited grant exactly once and both JOB paths must become finite. */
    bool limited = true;
    CHECK(cixvpu_engine_job_limit(&lease, &limited) == 0 && !limited);
    peer.live = true;
    runtime_switch_full = true;
    CHECK(cixvpu_engine_job_limit(&lease, &limited) == 0 && limited);
    CHECK(lease.yield_pending && runtime_switch_requests == 1);
    runtime_switch_full = false;
    CHECK(cixvpu_engine_job_limit(&lease, &limited) == 0 && limited);
    CHECK(!lease.yield_pending && runtime_switch_requests == 2);
    CHECK(cixvpu_engine_job_limit(&lease, &limited) == 0 && runtime_switch_requests == 2);
    e.response.kind = CIXVPU_COMMAND_JOB_DEQUEUED;
    CHECK(cixvpu_engine_event(&lease, &e) == 0 && runtime_finite_jobs == 1 && runtime_jobs == 1);
    peer.joined = true;
    CHECK(cixvpu_engine_job_limit(&lease, &limited) == 0 && !limited);
    CHECK(cixvpu_engine_event(&lease, &e) == 0 && runtime_finite_jobs == 1 && runtime_jobs == 2);
    e.response.kind = CIXVPU_COMMAND_SWITCH_OUT;
    e.response.switch_core = 0;
    CHECK(cixvpu_engine_event(&lease, &e) == EPROTO);
    CHECK(regs[0x14 / 4] == 0x0f0f0100 && runtime_jobs == 2);
    runtime_service_fixture = false;
}
