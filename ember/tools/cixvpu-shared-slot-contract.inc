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
