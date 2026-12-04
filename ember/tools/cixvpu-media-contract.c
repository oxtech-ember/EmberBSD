/* SPDX-License-Identifier: BSD-2-Clause */
/* Run the actual media worker, attachment, close and per-open ownership code.
 * Time, workqueue delivery, firmware replies and the exclusive engine are
 * controlled here. The real IRQ, ring and DMA paths have separate contracts. */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <errno.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <sys/queue.h>
#include <dev/ic/cixvpu_m2m_frontend.h>
#include "cixvpu_command.h"
#include "cixvpu_fw_plan.h"

static unsigned checks;
#define CHECK(e)                                                                                   \
    do {                                                                                           \
        if (!(e)) {                                                                                \
            fprintf(stderr, "line %d: %s\n", __LINE__, #e);                                        \
            exit(1);                                                                               \
        }                                                                                          \
        ++checks;                                                                                  \
    } while (0)
#ifndef container_of
#define container_of(ptr, type, member) ((type *)((char *)(ptr) - offsetof(type, member)))
#endif
#ifndef __arraycount
#define __arraycount(a) (sizeof(a) / sizeof(*(a)))
#endif
#ifndef MAX
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif
enum {
    KM_SLEEP,
    KM_NOSLEEP,
    IPL_NONE,
    IPL_SOFTCLOCK,
    MUTEX_DEFAULT,
    PRI_NONE,
    WQ_MPSAFE,
    CALLOUT_MPSAFE
};
static const int hz = 100;
typedef void *bus_dma_tag_t;
typedef const char *device_t;
typedef bool kmutex_t;
struct work {
    bool queued;
};
struct workqueue {
    void (*run)(struct work *, void *);
    void *arg;
};
typedef struct {
    void (*run)(void *);
    void *arg;
    bool armed;
} callout_t;
struct acpi_attach_args {
    bus_dma_tag_t aa_dmat, aa_dmat64;
};
struct cixvpu_resources {
    int present;
};
struct cixvpu_queue_identity {
    uint64_t frame_handle, output_handle, input_tag;
};
struct cixvpu_queue_event {
    unsigned kind;
    struct { uint16_t code; } wire;
    struct cixvpu_command_response response;
};
struct cixvpu_engine {
    unsigned runs;
};
struct cixvpu_prepared {
    uint8_t marker;
};
struct cixvpu_dma {
    int unused;
};
struct cixvpu_lease {
    struct cixvpu_prepared *owner;
};
typedef void (*cixvpu_runtime_wake)(void *, uint64_t, int);
struct cixvpu_m2m_file {
    unsigned captures, ready, errors, reads;
    int last_error;
    uint8_t marker;
};
struct cixvpu_m2m_frontend {
    int attached;
};
struct video_m2m_hw_if {
    int unused;
};
const struct video_m2m_hw_if cixvpu_m2m_frontend_hw_if = {0};
#include "cixvpu_frame_pump.h"
#include "cixvpu_m2m_frames.h"
#include "cixvpu_acpi_engine.h"
#include "cixvpu_acpi_media.h"

static struct workqueue test_queue;
static struct cixvpu_engine test_engine;
static struct cixvpu_lease test_lease;
static struct cixvpu_prepared test_prepared;
static struct cixvpu_m2m_frontend test_frontend;
static uint64_t clock_us;
static unsigned allocations, begins, stops, pauses, events;
static bool credit, refuse_stop, refuse_create, refuse_prepare;
static void (*at_complete)(void);
static enum cixvpu_pump_kind replies[16];
static unsigned reply_at, reply_count;

static void mutex_init(kmutex_t *m, int a, int b)
{
    *m = false;
}
static void mutex_enter(kmutex_t *m)
{
    CHECK(!*m);
    *m = true;
}
static void mutex_exit(kmutex_t *m)
{
    CHECK(*m);
    *m = false;
}
static void mutex_destroy(kmutex_t *m)
{
    CHECK(!*m);
}
static void *kmem_zalloc(size_t n, int how)
{
    void *p = calloc(1, n);
    CHECK(p != NULL);
    allocations++;
    return p;
}
static void *kmem_alloc(size_t n, int how)
{
    return kmem_zalloc(n, how);
}
static void kmem_free(void *ptr, size_t n)
{
    CHECK(ptr != NULL && n > 0 && allocations > 0);
    free(ptr);
    allocations--;
}
static void getmicrouptime(struct timeval *tv)
{
    tv->tv_sec = clock_us / 1000000;
    tv->tv_usec = clock_us % 1000000;
}
static void callout_init(callout_t *c, int flags)
{
    memset(c, 0, sizeof(*c));
}
static void callout_setfunc(callout_t *c, void (*run)(void *), void *arg)
{
    c->run = run;
    c->arg = arg;
}
static void callout_schedule(callout_t *c, int ticks)
{
    CHECK(ticks > 0);
    c->armed = true;
}
static int callout_halt(callout_t *c, void *arg)
{
    c->armed = false;
    return 0;
}
static void callout_destroy(callout_t *c)
{
    CHECK(!c->armed);
}
static int kpause(const char *name, bool intr, int ticks, kmutex_t *m)
{
    CHECK(*m && ticks > 0);
    clock_us += (uint64_t)ticks * 1000000 / hz;
    pauses++;
    return 0;
}
static int workqueue_create(struct workqueue **out, const char *name,
                            void (*run)(struct work *, void *), void *arg, int pri, int ipl,
                            int flags)
{
    CHECK(*out == NULL);
    test_queue = (struct workqueue){run, arg};
    *out = &test_queue;
    return 0;
}
static void workqueue_enqueue(struct workqueue *q, struct work *w, void *cpu)
{
    CHECK(q == &test_queue && !w->queued);
    w->queued = true;
}
static void run_once(struct work *w)
{
    CHECK(w->queued);
    w->queued = false;
    test_queue.run(w, test_queue.arg);
}
static void workqueue_wait(struct workqueue *q, struct work *w)
{
    while (w->queued)
        run_once(w);
}
static void workqueue_destroy(struct workqueue *q)
{
    CHECK(q == &test_queue);
}
static const char *device_xname(device_t dev)
{
    return dev;
}
static char fault_line[512];
static void __attribute__((unused, format(printf, 2, 3)))
aprint_error_dev(device_t dev, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(fault_line, sizeof(fault_line), fmt, ap);
    va_end(ap);
}

static device_t video_m2m_attach_mi(const struct video_m2m_hw_if *hw, device_t dev, void *n)
{
    CHECK(n == &test_frontend);
    test_frontend.attached = 1;
    return "video0";
}
static int config_detach(device_t child, int flags)
{
    CHECK(test_frontend.attached);
    test_frontend.attached = 0;
    return 0;
}
int cixvpu_m2m_frontend_create(const struct cixvpu_m2m_backend *ops, void *node,
                               const struct cixvpu_m2m_format *layouts, size_t count,
                               struct cixvpu_m2m_frontend **out)
{
    CHECK(count == 2 && layouts[0].width == 128 && !strcmp(ops->driver, "cixvpu"));
    CHECK(layouts[1].width == 2048 && layouts[1].height == 1500 && layouts[1].stride == 2048 &&
          layouts[1].bitstream == 3072000);
    *out = &test_frontend;
    return 0;
}
int cixvpu_m2m_frontend_destroy(struct cixvpu_m2m_frontend *n)
{
    CHECK(n == &test_frontend && !n->attached);
    return 0;
}
int cixvpu_engine_create(device_t dev, const struct acpi_attach_args *aa,
                         const struct cixvpu_resources *res, struct cixvpu_engine **out)
{
    if (refuse_create)
        return ENXIO;
    *out = &test_engine;
    return 0;
}
int cixvpu_engine_destroy(struct cixvpu_engine **e)
{
    CHECK(*e == &test_engine && !test_lease.owner);
    *e = NULL;
    return 0;
}
int cixvpu_engine_begin(struct cixvpu_engine *e, struct cixvpu_prepared **p,
                        cixvpu_runtime_wake wake, void *cookie, struct cixvpu_lease **out,
                        uint64_t *generation)
{
    CHECK(*p == &test_prepared && !test_lease.owner);
    *generation = ++begins;
    test_lease.owner = *p;
    *p = NULL;
    *out = &test_lease;
    credit = false;
    return 0;
}
int cixvpu_engine_stop(struct cixvpu_lease **l)
{
    CHECK(*l == &test_lease && test_lease.owner);
    stops++;
    if (!credit || refuse_stop)
        return EBUSY;
    test_lease.owner = NULL;
    *l = NULL;
    return 0;
}
int cixvpu_engine_notify(void *l)
{
    CHECK(l == &test_lease);
    return 0;
}
int cixvpu_engine_event(struct cixvpu_lease *l, const struct cixvpu_queue_event *e)
{
    CHECK(l == &test_lease);
    events++;
    return 0;
}
int cixvpu_frame_identity(uint64_t *serial, struct cixvpu_queue_identity *id)
{
    id->input_tag = ++*serial;
    return 0;
}
int cixvpu_frame_tag(uint64_t *serial, uint64_t *tag)
{
    *tag = ++*serial;
    return 0;
}
static struct cixvpu_fw_plan selected_plan;
int cixvpu_frame_prepare_first(bus_dma_tag_t a, bus_dma_tag_t b, const struct cixvpu_fw_plan *plan,
                               const void *fw, size_t bytes, const uint8_t pin[32],
                               const void *pixels, size_t size, struct cixvpu_dma **raw,
                               struct cixvpu_prepared **p)
{
    CHECK(!*raw && !*p && size > 0);
    CHECK(size == (size_t)plan->slots.stride_y * plan->slots.height * 3 / 2);
    selected_plan = *plan;
    if (refuse_prepare)
        return EINVAL;
    test_prepared.marker = *(const uint8_t *)pixels;
    *p = &test_prepared;
    return 0;
}
static int cixvpu_prepared_free(struct cixvpu_prepared **p)
{
    CHECK(*p == &test_prepared);
    *p = NULL;
    return 0;
}
static int cixvpu_dma_free(struct cixvpu_dma **p)
{
    CHECK(*p != NULL);
    *p = NULL;
    return 0;
}
int cixvpu_m2m_front_read(struct cixvpu_m2m_file *f, const struct cixvpu_ticket *t, void *dst,
                          size_t size)
{
    CHECK(t->owner && size > 0);
    memset(dst, f->marker, size);
    f->reads++;
    return 0;
}
int cixvpu_m2m_frames_begin(struct cixvpu_m2m_frames *s, struct cixvpu_m2m_file *f,
                            const struct cixvpu_m2m_submission *r, struct cixvpu_prepared *p,
                            const struct cixvpu_queue_identity *id, int (*notify)(void *),
                            void *cookie, void *out, size_t capacity)
{
    CHECK(p == test_lease.owner && p->marker == f->marker && capacity == r->capture_size);
    s->active = true;
    s->file = f;
    s->request = *r;
    return 0;
}
int cixvpu_m2m_frames_next(struct cixvpu_m2m_frames *s, const struct cixvpu_m2m_submission *r,
                           void *pixels, size_t bytes, uint64_t tag, void *out, size_t capacity)
{
    CHECK(!s->active && test_lease.owner && tag && bytes == r->input_size);
    s->active = true;
    s->request = *r;
    credit = false;
    return 0;
}
int cixvpu_m2m_frames_step(struct cixvpu_m2m_frames *s, struct cixvpu_pump_result *r)
{
    CHECK(s->active);
    r->kind = reply_at < reply_count ? replies[reply_at++] : CIX_PUMP_WAIT;
    if (r->kind == CIX_PUMP_COMPLETE) {
        credit = true;
        s->active = false;
        if (at_complete)
            at_complete();
    }
    return 0;
}
int cixvpu_m2m_front_capture(struct cixvpu_m2m_file *f, const struct cixvpu_ticket *t,
                             const void *bytes, uint32_t size, uint32_t flags)
{
    CHECK(t->owner && !bytes && !size && flags == V4L2_BUF_FLAG_LAST && !test_lease.owner);
    f->captures++;
    return 0;
}
int cixvpu_m2m_front_error(struct cixvpu_m2m_file *f, const struct cixvpu_ticket *t, int error)
{
    CHECK(t->owner && error > 0);
    f->errors++;
    f->last_error = error;
    return 0;
}
void cixvpu_m2m_front_ready(struct cixvpu_m2m_file *f)
{
    f->ready++;
}

#include "cixvpu_acpi_media.c"

static struct cixvpu_m2m_submission first = {
    .layout = {128, 128, 128, 65536},
    .input_size = 24576,
    .capture_size = 65536,
    .job = {.output = {.owner = 11, .sequence = 1}, .capture = {.owner = 12, .sequence = 1}}};
static struct media_session *current;
static void submit_during_capture(void)
{
    at_complete = NULL;
    CHECK(media_submit(current, &first) == EAGAIN);
}
static void reply(enum cixvpu_pump_kind kind)
{
    if (reply_at == reply_count)
        reply_count = reply_at = 0;
    CHECK(reply_count < __arraycount(replies));
    replies[reply_count++] = kind;
}
static struct media_session *open_session(struct cixvpu_media *node, struct cixvpu_m2m_file *file)
{
    void *out = NULL;
    CHECK(node->ops.open(node, file, &out) == 0 && out != NULL);
    return out;
}
int main(int argc, char **argv)
{
    struct acpi_attach_args aa = {0};
    struct cixvpu_resources res = {0};
    struct cixvpu_m2m_file fa = {.marker = 37}, fb = {.marker = 95};
    struct cixvpu_media *node = NULL;
    /* A valid protocol 3.5 image with two text pages. */
    static const uint8_t fixture[4097] = {[4] = 5,      [5] = 3,     [6] = 8,     [7] = 8,
                                          [96] = 1,     [97] = 16,   [101] = 128, [104] = 6,
                                          [108] = 0x23, [173] = 160, [176] = 1,   [177] = 16};
    uint8_t *image = NULL;
    const uint8_t *fw = fixture;
    size_t fw_bytes = sizeof(fixture);
    /* Optional local firmware header for reproducing the exact page budget.
     * The planner parses it. This model never loads or executes firmware. */
    CHECK(argc == 1 || argc == 2);
    if (argc == 2) {
        FILE *f = fopen(argv[1], "rb");
        CHECK(f != NULL && fseek(f, 0, SEEK_END) == 0);
        long n = ftell(f);
        CHECK(n >= (long)CIXVPU_FW_HEADER_SIZE && n <= (long)CIXVPU_FW_REGION_SIZE);
        rewind(f);
        fw_bytes = (size_t)n;
        image = malloc(fw_bytes);
        CHECK(image != NULL && fread(image, 1, fw_bytes, f) == fw_bytes && fclose(f) == 0);
        fw = image;
    }
    refuse_create = true;
    CHECK(cixvpu_media_attach("cixvpu0", &aa, &res, fw, fw_bytes, fw, &node) == ENXIO);
    CHECK(!node && !test_frontend.attached && !allocations);
    refuse_create = false;
    CHECK(cixvpu_media_attach("cixvpu0", &aa, &res, fw, fw_bytes, fw, &node) == 0);
    CHECK(node && test_frontend.attached && !strcmp(node->ops.bus, "platform:cixvpu0"));
    struct media_session *a = open_session(node, &fa), *b = open_session(node, &fb);
    CHECK(media_submit(a, &first) == 0 && !begins);
    CHECK(media_submit(b, &first) == EAGAIN && !b->work.queued);
    CHECK(media_quiesce(a) == 0 && !begins && !node->owner);
    run_once(&b->work);
    CHECK(fb.ready == 1 && !fa.reads && !fb.reads);

    /* The first call returns promptly. Only its accepted input funds begin. */
    CHECK(media_submit(a, &first) == 0);
    reply(CIX_PUMP_EVENT);
    reply(CIX_PUMP_WAIT);
    run_once(&a->work);
    CHECK(begins == 1 && fa.reads == 1 && test_prepared.marker == fa.marker);
    CHECK(events == 1 && a->timer.armed && a->busy && a->frames.active);
    media_wake(a, a->generation + 1, EIO);
    CHECK(!a->fault && !a->work.queued);
    media_wake(a, a->generation, 0);
    media_wake(a, a->generation, 0);
    current = a;
    at_complete = submit_during_capture;
    reply(CIX_PUMP_COMPLETE);
    run_once(&a->work);
    CHECK(!a->busy && a->work.queued && !a->waiting && !fa.ready);
    run_once(&a->work);
    CHECK(fa.ready == 1 && credit && !a->work.queued);
    CHECK(media_submit(b, &first) == EAGAIN && node->owner == a);

    /* STREAMOFF during an accepted frame must drain despite delayed IRQ. */
    CHECK(media_submit(a, &first) == 0);
    run_once(&a->work);
    CHECK(!credit && a->frames.active);
    reply(CIX_PUMP_WAIT);
    reply(CIX_PUMP_COMPLETE);
    CHECK(media_quiesce(a) == 0 && !a->lease && !node->owner);
    CHECK(stops == 1 && pauses == 1 && credit && !a->timer.armed);
    run_once(&b->work);
    CHECK(fb.ready == 2 && !fa.captures);

    /* A failed preparation never acquires hardware. */
    refuse_prepare = true;
    CHECK(media_submit(b, &first) == 0);
    run_once(&b->work);
    CHECK(strstr(fault_line, "128x128") != NULL && strstr(fault_line, "generation 0") != NULL);
    fault_line[0] = 0;
    CHECK(fb.errors == 1 && fb.last_error == EINVAL && !b->lease && begins == 1);
    CHECK(media_quiesce(b) == 0 && !b->pixels && !b->coded && !node->owner);
    refuse_prepare = false;

    /* A missing credit times out. A failed STOP retains pages and admission. */
    CHECK(media_submit(b, &first) == 0);
    run_once(&b->work);
    CHECK(begins == 2 && fb.reads == 2 && !credit);
    clock_us = b->deadline;
    media_timer(b);
    run_once(&b->work);
    CHECK(strstr(fault_line, "128x128") != NULL && strstr(fault_line, "active 1") != NULL);
    CHECK(fb.last_error == ETIMEDOUT && b->lease && !credit && node->owner == b);
    CHECK(media_quiesce(b) == EBUSY && b->lease && b->coded && b->pixels);
    CHECK(media_submit(a, &first) == EAGAIN && !a->work.queued);
    credit = true; /* The backend independently proves retirement on retry. */
    CHECK(media_quiesce(b) == 0 && !node->owner);
    run_once(&a->work);

    /* EOS/LAST is visible only after a successful hardware retirement. */
    struct cixvpu_m2m_submission drain = first;
    drain.job.drain = true;
    CHECK(media_submit(a, &first) == 0);
    reply(CIX_PUMP_COMPLETE);
    run_once(&a->work);
    refuse_stop = true;
    CHECK(media_submit(a, &drain) == 0);
    run_once(&a->work);
    CHECK(!fa.captures && fa.last_error == EBUSY && a->lease && node->owner == a);
    refuse_stop = false;
    CHECK(media_quiesce(a) == 0 && !a->lease);
    CHECK(media_submit(a, &first) == 0);
    reply(CIX_PUMP_COMPLETE);
    run_once(&a->work);
    CHECK(media_submit(a, &drain) == 0);
    run_once(&a->work);
    CHECK(fa.captures == 1 && !node->owner && !a->lease);
    CHECK(media_quiesce(a) == 0);
    CHECK(selected_plan.protected_pages == 2048 && selected_plan.outbuf_pages == 6144);
    struct cixvpu_m2m_submission large = first;
    large.layout = (struct cixvpu_m2m_format){2048, 1500, 2048, 3072000};
    large.input_size = 4608000;
    large.capture_size = large.layout.bitstream;
    CHECK(media_submit(a, &large) == 0);
    reply(CIX_PUMP_COMPLETE);
    run_once(&a->work);
    CHECK(!a->busy && a->lease && a->pixels && a->coded);
    /* A measured full-size allocation needs more than 24 MiB, which must fit
     * alongside other firmware reservations without unmapped replies. */
    CHECK(selected_plan.protected_pages == 2048 && selected_plan.outbuf_pages == 24576);
    const unsigned int allocation_pages = (31544256U + 4095) / 4096;
    CHECK(allocation_pages <= selected_plan.outbuf_pages);
    const unsigned int first_work = selected_plan.mappings - selected_plan.outbuf_pages;
    for (unsigned int i = 0; i < selected_plan.outbuf_pages; i++) {
        struct cixvpu_fw_plan_mapping mapping;
        CHECK(cixvpu_fw_plan_mapping(&selected_plan, first_work + i, &mapping) == 0);
        CHECK(mapping.address == CIXVPU_FW_PLAN_OUTBUF_ADDRESS + i * 4096 &&
              mapping.role == CIXVPU_FW_PLAN_FRAME_RPC_DATA);
    }
    CHECK(selected_plan.backing_pages > 2048 &&
          selected_plan.backing_pages <= CIXVPU_FW_SESSION_MAX_PAGES);
    struct cixvpu_fw_slot_span span;
    CHECK(cixvpu_fw_plan_slot(&selected_plan, CIXVPU_FW_SLOT_BITSTREAM, &span) == 0 &&
          span.bytes == large.capture_size);
    CHECK(media_quiesce(a) == 0 && !a->lease);

    media_release(a);
    media_release(b);
    CHECK(cixvpu_media_detach(&node, 0) == 0 && !node && !test_frontend.attached);
    CHECK(!allocations);
    printf("2048x1500 NV12 %zu HEVC %zu protected %u OUTBUF %u pages; "
           "total %u wired pages, %u translation tables\n",
           large.input_size, large.capture_size, selected_plan.protected_pages,
           selected_plan.outbuf_pages, selected_plan.backing_pages, selected_plan.tables);
    free(image);
    printf("CIX media worker: %u checks, 0 failures\n", checks);
    return 0;
}
