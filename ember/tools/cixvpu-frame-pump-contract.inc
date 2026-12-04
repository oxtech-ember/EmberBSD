/* SPDX-License-Identifier: BSD-2-Clause */
/* Runs with the real ring, RPC, DMA and prepared code in the CPU DMA fixture. */
struct pump_notice_counter { unsigned int calls; int error; };
static int
pump_notice(void *cookie)
{
    struct pump_notice_counter *s = cookie;
    s->calls++;
    return s->error;
}

static void
frame_pump_test(bool fail_doorbell)
{
    struct cixvpu_prepared *p = queue_owner();
    struct cixvpu_frame_pump pump = {0};
    struct cixvpu_pump_result r;
    struct pump_notice_counter notice = {0};
    struct cixvpu_queue_identity id;
    struct cixvpu_fw_slot_span output;
    CHECK(cixvpu_fw_plan_slot(&p->plan, CIXVPU_FW_SLOT_BITSTREAM, &output) == 0);
    uint64_t serial = 0, tag = 0;
    uint8_t wire[40], coded[16], raw[16388 + 4102];
    CHECK(cixvpu_frame_identity(&serial, &id) == 0 && id.frame_handle == 1 &&
        id.output_handle == 2 && id.input_tag == 3);
    CHECK(cixvpu_frame_tag(&serial, &tag) == 0 && tag == 4);
    serial = UINT64_MAX;
    CHECK(cixvpu_frame_tag(&serial, &tag) == EOVERFLOW && tag == 4);
    serial = UINT64_MAX - 2;
    CHECK(cixvpu_frame_identity(&serial, &id) == EOVERFLOW &&
        serial == UINT64_MAX - 2 && id.input_tag == 3);
    queue_bootstrap(p);
    CHECK(cixvpu_frame_pump_open(&pump, p, &id, pump_notice, &notice) == 0);
    queue_check_copy = queue_refill = queue_churn = queue_consumer_churn = false;
    queue_reads = queue_pre_reads = queue_acks = 0;
    sync_observer = queue_observe;
    device_memory[119][2] = 2;
    memset(coded, 0xa5, sizeof(coded));
    memset(raw, 0x52, sizeof(raw));
    CHECK(cixvpu_frame_pump_first(&pump, coded, sizeof(coded)) == 0);
    notice.error = fail_doorbell ? EAGAIN : 0;
    int e = cixvpu_frame_pump_step(&pump, &r);
    CHECK(notice.calls == 1);
    if (fail_doorbell) {
        CHECK(e == EIO);
        CHECK(cixvpu_frame_pump_step(&pump, &r) == EIO && notice.calls == 1);
        CHECK(cixvpu_prepared_free(&p) == EBUSY);
        boot_drop(p);
        return;
    }
    CHECK(e == 0 && r.kind == CIX_PUMP_PROGRESS);
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_PROGRESS &&
        notice.calls == 2);
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_WAIT);
    /* Both buffers are committed. A firmware response can arrive after the
     * last notify. Deliver every scheduler message, including repeated IDLE,
     * without inventing a buffer return or re-publishing either buffer. */
    for (unsigned int i = 0; i < 2; i++) {
        queue_notify(p, 2013);
        CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_EVENT &&
            r.event.kind == CIXVPU_Q_IDLE && r.event.wire.code == 2013);
    }
    uint32_t sum = p->boot.checksum.sum + 2004 + (4U << 16) + 1;
    boot_message(p->boot.cursor, 2004, 4, 1, sum);
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_EVENT &&
        r.event.response.kind == CIXVPU_COMMAND_JOB_DEQUEUED && r.event.response.valid_job == 1);
    sum = p->boot.checksum.sum + 2002 + (12U << 16) + 1;
    put32(device_memory[boot_mve] + 16 + ((p->boot.cursor + 2) % 1020) * 4, 0);
    put32(device_memory[boot_mve] + 16 + ((p->boot.cursor + 3) % 1020) * 4, 0);
    boot_message(p->boot.cursor, 2002, 12, 1, sum);
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_EVENT &&
        r.event.response.kind == CIXVPU_COMMAND_SWITCH_OUT && r.event.response.switch_core == 1);
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_WAIT &&
        notice.calls == 2 && pump.active && !pump.send_input && !pump.send_output &&
        !pump.read_input && !pump.read_output && !pump.input_done && !pump.output_end);

    /* First coded fragment (configuration) arrives before INPUT. */
    memcpy(wire, p->queue.output_wire, sizeof(wire));
    put32(wire + 16, 0x80);
    put32(wire + 28, 3);
    memcpy(device_memory[output.first_backing], "hdr", 3);
    queue_notify(p, 2006);
    queue_return_wire(123, 0, 3002, wire, sizeof(wire));
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_PROGRESS);
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_PROGRESS);
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_PROGRESS &&
        notice.calls == 3);
    queue_notify(p, 2005);
    queue_return_wire(121, 0, 3001, p->queue.frame_wire, 72);
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_PROGRESS);
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_INPUT_RETURN);
    CHECK(cixvpu_frame_pump_next(&pump, raw, sizeof(raw), tag, false,
        coded, sizeof(coded)) == EBUSY);
    memcpy(wire, p->queue.output_wire, sizeof(wire));
    put32(wire + 16, 0x30);
    put32(wire + 24, 11);
    put32(wire + 28, 2);
    memcpy(device_memory[output.first_backing] + 11, "au", 2);
    queue_notify(p, 2006);
    queue_return_wire(123, 11, 3002, wire, sizeof(wire));
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_PROGRESS);
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_COMPLETE &&
        r.bytes == 5 && r.keyframe && memcmp(coded, "hdrau", 5) == 0 && coded[5] == 0xa5);
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_WAIT);
    CHECK(cixvpu_frame_pump_next(&pump, raw, sizeof(raw), tag, false,
        coded, sizeof(coded)) == 0);
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_PROGRESS);
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_PROGRESS);
    /* Opposite ordering: a complete AU before the INPUT credit, with an
     * unexpected extra call before its ring record is visible. */
    memcpy(wire, p->queue.output_wire, sizeof(wire));
    put32(wire + 16, 0x100000);
    put32(wire + 28, 1);
    queue_notify(p, 2006);
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_PROGRESS);
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_WAIT);
    queue_return_wire(123, 22, 3002, wire, sizeof(wire));
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_PROGRESS);
    queue_notify(p, 2005);
    queue_return_wire(121, 19, 3001, p->queue.frame_wire, 72);
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_PROGRESS);
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_INPUT_RETURN);
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_COMPLETE &&
        r.bytes == 1 && !r.keyframe);
    CHECK(cixvpu_frame_pump_next(&pump, raw, sizeof(raw), ++tag, true,
        coded, sizeof(coded)) == 0 && p->queue.frame.force_idr);
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_PROGRESS);
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_PROGRESS);
    /* A late return with the first tag cannot complete the third frame. */
    memcpy(wire, p->queue.output_wire, sizeof(wire));
    put32(wire + 8, (uint32_t)id.input_tag);
    put32(wire + 16, 0x10);
    put32(wire + 28, 1);
    queue_notify(p, 2006);
    queue_return_wire(123, 33, 3002, wire, sizeof(wire));
    CHECK(cixvpu_frame_pump_step(&pump, &r) == 0 && r.kind == CIX_PUMP_PROGRESS);
    CHECK(cixvpu_frame_pump_step(&pump, &r) == EPROTO);
    CHECK(cixvpu_frame_pump_step(&pump, &r) == EPROTO);
    CHECK(cixvpu_prepared_free(&p) == EBUSY);
    boot_drop(p);
}

static void
frame_pump_fault_test(uint32_t flags, uint32_t bytes, int expected)
{
    struct cixvpu_prepared *p = queue_owner();
    struct cixvpu_frame_pump s = {0};
    struct cixvpu_pump_result r;
    struct pump_notice_counter notice = {0};
    const struct cixvpu_queue_identity id = {1, 2, 3};
    uint8_t wire[40], out[4];

    queue_bootstrap(p);
    CHECK(cixvpu_frame_pump_open(&s, p, &id, pump_notice, &notice) == 0);
    sync_observer = queue_observe;
    device_memory[119][2] = 2;
    CHECK(cixvpu_frame_pump_first(&s, out, sizeof(out)) == 0);
    CHECK(cixvpu_frame_pump_step(&s, &r) == 0);
    CHECK(cixvpu_frame_pump_step(&s, &r) == 0);
    memcpy(wire, p->queue.output_wire, sizeof(wire));
    put32(wire + 16, flags);
    put32(wire + 28, bytes);
    queue_return_wire(123, 0, 3002, wire, sizeof(wire));
    queue_notify(p, 2006);
    CHECK(cixvpu_frame_pump_step(&s, &r) == 0 && r.kind == CIX_PUMP_PROGRESS);
    CHECK(cixvpu_frame_pump_step(&s, &r) == expected && notice.calls == 2);
    CHECK(cixvpu_frame_pump_step(&s, &r) == expected && notice.calls == 2);
    CHECK(cixvpu_prepared_free(&p) == EBUSY);
    boot_drop(p);
}

/* One CIX return may contain both the headers and the encoded picture. */
static void
frame_combined_config_test(bool picture)
{
    struct cixvpu_prepared *p = queue_owner();
    const struct cixvpu_queue_identity id = {1, 2, 3};
    struct cixvpu_frame_pump s = {0};
    struct cixvpu_pump_result r;
    struct pump_notice_counter notice = {0};
    struct cixvpu_fw_slot_span output;
    uint8_t wire[40], out[16], annex[] = {
        0, 0, 0, 1, 0x40, 1, 0x80, 0, 0, 1, 0x26, 1, 0x80
    };
    size_t n = picture ? sizeof(annex) : 7;
    CHECK(cixvpu_fw_plan_slot(&p->plan, CIXVPU_FW_SLOT_BITSTREAM, &output) == 0);
    queue_bootstrap(p);
    CHECK(cixvpu_frame_pump_open(&s, p, &id, pump_notice, &notice) == 0);
    sync_observer = queue_observe;
    device_memory[119][2] = 2;
    CHECK(cixvpu_frame_pump_first(&s, out, sizeof(out)) == 0);
    CHECK(cixvpu_frame_pump_step(&s, &r) == 0);
    CHECK(cixvpu_frame_pump_step(&s, &r) == 0);
    queue_notify(p, 2005);
    queue_return_wire(121, 0, 3001, p->queue.frame_wire, 72);
    CHECK(cixvpu_frame_pump_step(&s, &r) == 0);
    CHECK(cixvpu_frame_pump_step(&s, &r) == 0 && r.kind == CIX_PUMP_INPUT_RETURN);
    memcpy(wire, p->queue.output_wire, sizeof(wire));
    put32(wire + 16, 0x1004b0); /* Board flags minus its diagnostic input EOS. */
    put32(wire + 28, (uint32_t)n);
    memcpy(device_memory[output.first_backing], annex, n);
    queue_return_wire(123, 0, 3002, wire, sizeof(wire));
    queue_notify(p, 2006);
    CHECK(cixvpu_frame_pump_step(&s, &r) == 0);
    if (picture)
        CHECK(cixvpu_frame_pump_step(&s, &r) == 0 && r.kind == CIX_PUMP_COMPLETE &&
            r.bytes == n && r.keyframe && memcmp(out, annex, n) == 0);
    else
        CHECK(cixvpu_frame_pump_step(&s, &r) == EPROTO);
    boot_drop(p);
}

static void
frame_first_prepare_test(void)
{
    struct cixvpu_fw_plan plan;
    struct cixvpu_frame_source split;
    struct cixvpu_dma *raw = frame_slots_begin(&plan, &split);
    struct cixvpu_prepared *prepared = NULL;
    static uint8_t nv12[sizeof(slot_y) + sizeof(slot_uv)];
    uint8_t bad_pin[32] = {0};

    CHECK(cixvpu_dma_free(&raw) == 0);
    reset();
    memcpy(nv12, split.y, split.y_bytes);
    memcpy(nv12 + split.y_bytes, split.uv, split.uv_bytes);
    unsigned before = native_calls;
    CHECK(cixvpu_frame_prepare_first(&tag32, &tag64, &plan, rpc_image,
        sizeof(rpc_image), fixture_pin, nv12, sizeof(nv12) - 1, &raw, &prepared)
        == EINVAL && raw == NULL && prepared == NULL && native_calls == before);
    CHECK(cixvpu_frame_prepare_first(&tag32, &tag64, &plan, rpc_image,
        sizeof(rpc_image), bad_pin, nv12, sizeof(nv12), &raw, &prepared) != 0
        && raw == NULL && prepared == NULL);
    reset();
    sync_fixture(&plan, true);
    CHECK(cixvpu_frame_prepare_first(&tag32, &tag64, &plan, rpc_image,
        sizeof(rpc_image), fixture_pin, nv12, sizeof(nv12), &raw, &prepared)
        == 0 && raw == NULL && prepared != NULL);
    frame_slot_bytes(true);
    CHECK(cixvpu_frame_prepare_first(&tag32, &tag64, &plan, rpc_image,
        sizeof(rpc_image), fixture_pin, nv12, sizeof(nv12), &raw, &prepared)
        == EBUSY);
    CHECK(cixvpu_prepared_free(&prepared) == 0 && prepared == NULL);
}

/* Response with a four-byte argument, as returned by the protocol 3 ring. */
static void
pump_response(struct cixvpu_prepared *p, uint16_t code, uint32_t value)
{
    uint16_t pos = p->boot.cursor;
    uint32_t sum = p->boot.checksum.sum + code + (4U << 16) + value;
    boot_message(pos, code, 4, value, sum);
}

enum setup_case { SETUP_OK, SETUP_SHARED, SETUP_BAD_INDEX, SETUP_STOPPED, SETUP_OPTION_ERROR };

static void
frame_setup_test(enum setup_case scenario)
{
    struct cixvpu_prepared *p = queue_owner();
    struct cixvpu_frame_pump s = {0};
    const struct cixvpu_queue_identity id = {91, 92, 93};
    const struct cixvpu_stream_settings wanted = {9U << 16, 4000000, 9,
        CIXVPU_COMMAND_HEVC_LEVEL_5};
    struct cixvpu_pump_result r;
    struct pump_notice_counter notice = {0};
    uint8_t output[16];
    queue_bootstrap(p);
    CHECK(cixvpu_frame_pump_open(&s, p, &id, pump_notice, &notice) == 0);
    sync_observer = queue_observe;
    device_memory[119][2] = 2;
    struct cixvpu_stream_settings invalid = wanted;
    invalid.bitrate = 0;
    CHECK(cixvpu_frame_pump_configure(&s, &invalid) == EINVAL && notice.calls == 0);
    CHECK(cixvpu_frame_pump_configure(&s, &wanted) == 0);
    CHECK(cixvpu_frame_pump_configure(&s, &wanted) == EBUSY);
    CHECK(cixvpu_frame_pump_first(&s, output, sizeof(output)) == EBUSY);
    s.one_frame_jobs = scenario == SETUP_SHARED;
    CHECK(cixvpu_frame_pump_step(&s, &r) == 0 && r.kind == CIX_PUMP_PROGRESS && notice.calls == 1);
    /* The FW expects a core count and a frame quantum, not a core mask. */
    CHECK(word(device_memory[118], 6) == (8U << 16 | CIXVPU_COMMAND_JOB));
    CHECK(word(device_memory[118], 8) == (scenario == SETUP_SHARED ? 0x00010001U : 1U));
    CHECK(word(device_memory[118], 9) == 0);
    const unsigned indexes[] = { 1, 3, 16, 17 };
    for (unsigned i = 0; i < 4; i++) {
        CHECK(cixvpu_frame_pump_step(&s, &r) == 0 && r.kind == CIX_PUMP_PROGRESS &&
            notice.calls == i + 2);
        CHECK(cixvpu_frame_pump_step(&s, &r) == 0 && r.kind == CIX_PUMP_WAIT);
        if (i == 0 && scenario == SETUP_OPTION_ERROR) {
            uint32_t sum = p->boot.checksum.sum + 2017U + (132U << 16) + indexes[i];
            boot_message(p->boot.cursor, 2017, 132, indexes[i], sum);
            CHECK(cixvpu_frame_pump_step(&s, &r) == 0 && r.kind == CIX_PUMP_EVENT &&
                r.event.response.kind == CIXVPU_COMMAND_OPTION_FAILED);
            CHECK(cixvpu_frame_pump_first(&s, output, sizeof(output)) == EIO);
            CHECK(cixvpu_frame_pump_step(&s, &r) == EIO && notice.calls == 2);
            boot_drop(p);
            return;
        }
        if (i == 1) {
            pump_response(p, 2004, 1);
            CHECK(cixvpu_frame_pump_step(&s, &r) == 0 && r.kind == CIX_PUMP_EVENT &&
                r.event.response.kind == CIXVPU_COMMAND_JOB_DEQUEUED);
            CHECK(cixvpu_frame_pump_step(&s, &r) == 0 && r.kind == CIX_PUMP_WAIT);
        }
        if (i == 2)
            queue_notify(p, 2003); /* Protocol permits an unindexed confirmation. */
        else
            pump_response(p, 2003, scenario == SETUP_BAD_INDEX ? 56 : indexes[i]);
        if (scenario == SETUP_BAD_INDEX) {
            CHECK(cixvpu_frame_pump_step(&s, &r) == EPROTO);
            CHECK(cixvpu_frame_pump_first(&s, output, sizeof(output)) == EPROTO);
            boot_drop(p);
            return;
        }
        CHECK(cixvpu_frame_pump_step(&s, &r) == 0 && r.kind == CIX_PUMP_PROGRESS);
    }
    CHECK(cixvpu_frame_pump_step(&s, &r) == 0 && r.kind == CIX_PUMP_PROGRESS && notice.calls == 6);
    CHECK(cixvpu_frame_pump_step(&s, &r) == 0 && r.kind == CIX_PUMP_WAIT);
    pump_response(p, 2011, scenario == SETUP_STOPPED ? 0 : 2);
    if (scenario == SETUP_STOPPED) {
        CHECK(cixvpu_frame_pump_step(&s, &r) == EPROTO);
        CHECK(cixvpu_frame_pump_first(&s, output, sizeof(output)) == EPROTO);
        boot_drop(p);
        return;
    }
    CHECK(cixvpu_frame_pump_step(&s, &r) == 0 && r.kind == CIX_PUMP_PROGRESS);
    CHECK(cixvpu_frame_pump_step(&s, &r) == 0 && r.kind == CIX_PUMP_PROGRESS && notice.calls == 7);
    CHECK(cixvpu_frame_pump_step(&s, &r) == 0 && r.kind == CIX_PUMP_CONFIGURED && notice.calls == 8);
    /* INPUT/PARAM has no matching option confirmation. */
    CHECK(cixvpu_frame_pump_step(&s, &r) == 0 && r.kind == CIX_PUMP_WAIT);
    CHECK(cixvpu_frame_pump_first(&s, output, sizeof(output)) == 0);
    boot_drop(p);
}
