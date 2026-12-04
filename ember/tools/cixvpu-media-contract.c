/* SPDX-License-Identifier: BSD-2-Clause */
/* Run the actual media worker, attachment, close and per-open ownership code.
 * Time, workqueue delivery, firmware replies and the two-slot engine are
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
#include <dev/ic/cixvpu_hevc_headers.h>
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
    bool credit, retained;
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
static struct cixvpu_lease test_slots[CIXVPU_ENGINE_SESSIONS];
static struct cixvpu_m2m_frontend test_frontend;
static uint64_t clock_us, prepare_us, stop_us;
static unsigned allocations, begins, stops, pauses, events, stall_reports;
static bool refuse_stop, refuse_create, refuse_prepare;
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
    CHECK(*e == &test_engine);
    for (size_t i = 0; i < __arraycount(test_slots); i++)
        CHECK(!test_slots[i].owner && !test_slots[i].retained);
    *e = NULL;
    return 0;
}
bool cixvpu_engine_available(const struct cixvpu_engine *e)
{
    CHECK(e == &test_engine);
    for (size_t i = 0; i < __arraycount(test_slots); i++)
        if (!test_slots[i].owner)
            return true;
    return false;
}
int cixvpu_engine_begin(struct cixvpu_engine *e, struct cixvpu_prepared **p,
                        cixvpu_runtime_wake wake, void *cookie, struct cixvpu_lease **out,
                        uint64_t *generation)
{
    CHECK(*p && !*out && cixvpu_engine_available(e));
    for (size_t i = 0; i < __arraycount(test_slots); i++) {
        struct cixvpu_lease *l = &test_slots[i];
        if (l->owner)
            continue;
        l->owner = *p;
        *p = NULL;
        *out = l;
        *generation = ++begins;
        return 0;
    }
    return EBUSY;
}
int cixvpu_engine_stop(struct cixvpu_lease **l)
{
    CHECK(*l && (*l)->owner && !(*l)->retained);
    stops++;
    clock_us += stop_us;
    if (!(*l)->credit || refuse_stop)
        return EBUSY;
    (*l)->retained = true;
    *l = NULL;
    for (size_t i = 0; i < __arraycount(test_slots); i++)
        if (test_slots[i].owner && !test_slots[i].retained)
            return 0;
    for (size_t i = 0; i < __arraycount(test_slots); i++) {
        if (test_slots[i].owner)
            kmem_free(test_slots[i].owner, sizeof(*test_slots[i].owner));
        test_slots[i] = (struct cixvpu_lease){0};
    }
    return 0;
}
int cixvpu_engine_job_limit(struct cixvpu_lease *l, bool *one_frame)
{
    CHECK(l && l->owner && !l->retained);
    *one_frame = test_slots[0].owner && !test_slots[0].retained &&
        test_slots[1].owner && !test_slots[1].retained;
    return 0;
}
int cixvpu_engine_notify(void *cookie)
{
    struct cixvpu_lease *l = cookie;
    CHECK(l && l->owner && !l->retained);
    return 0;
}
void cixvpu_engine_report_stall(struct cixvpu_lease *l)
{
    CHECK(l && l->owner);
    stall_reports++;
}
int cixvpu_engine_event(struct cixvpu_lease *l, const struct cixvpu_queue_event *e)
{
    CHECK(l && l->owner && !l->retained);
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
    CHECK(plan->cores == CIXVPU_ENGINE_SESSIONS);
    selected_plan = *plan;
    clock_us += prepare_us;
    if (refuse_prepare)
        return EINVAL;
    *p = kmem_zalloc(sizeof(**p), KM_SLEEP);
    (*p)->marker = *(const uint8_t *)pixels;
    return 0;
}
static int cixvpu_prepared_free(struct cixvpu_prepared **p)
{
    CHECK(*p);
    kmem_free(*p, sizeof(**p));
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
    struct cixvpu_lease *l = cookie;
    CHECK(p == l->owner && p->marker == f->marker && capacity == r->capture_size);
    s->pump.cookie = cookie;
    s->active = true;
    s->file = f;
    s->request = *r;
    return 0;
}
int cixvpu_m2m_frames_next(struct cixvpu_m2m_frames *s, const struct cixvpu_m2m_submission *r,
                           void *pixels, size_t bytes, uint64_t tag, void *out, size_t capacity)
{
    struct cixvpu_lease *l = s->pump.cookie;
    CHECK(!s->active && l->owner && l->owner->marker == s->file->marker && tag && bytes == r->input_size);
    s->active = true;
    s->request = *r;
    l->credit = false;
    return 0;
}
int cixvpu_m2m_frames_step(struct cixvpu_m2m_frames *s, struct cixvpu_pump_result *r)
{
    CHECK(s->active);
    *r = (struct cixvpu_pump_result){0};
    r->kind = reply_at < reply_count ? replies[reply_at++] : CIX_PUMP_WAIT;
    if (r->kind == CIX_PUMP_PROGRESS)
        r->event.wire.code = 2005; /* INPUT notification consumed by the real pump. */
    if (r->kind == CIX_PUMP_COMPLETE) {
        struct cixvpu_lease *l = s->pump.cookie;
        CHECK(l->owner && !l->retained && l->owner->marker == s->file->marker);
        l->credit = true;
        s->active = false;
        if (at_complete)
            at_complete();
    }
    return 0;
}
int cixvpu_m2m_front_capture(struct cixvpu_m2m_file *f, const struct cixvpu_ticket *t,
                             const void *bytes, uint32_t size, uint32_t flags)
{
    CHECK(t->owner && !bytes && !size && flags == V4L2_BUF_FLAG_LAST);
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
    struct cixvpu_m2m_file fc = {.marker = 48}, fd = {.marker = 56};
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
    struct media_session *c = open_session(node, &fc), *d = open_session(node, &fd);
    CHECK(media_submit(a, &first) == 0 && media_submit(b, &first) == 0 && !begins);
    CHECK(media_submit(c, &first) == EAGAIN && !c->work.queued);
    CHECK(media_submit(d, &first) == EAGAIN && !d->work.queued);
    CHECK(media_submit(c, &first) == EAGAIN); /* same outstanding retry */
    CHECK(media_quiesce(a) == 0 && !begins && node->admissions == 2);
    CHECK(c->admitted && !d->admitted);
    CHECK(media_submit(a, &first) == EAGAIN && !a->work.queued);
    run_once(&c->work);
    CHECK(fc.ready == 1 && !fc.reads);
    CHECK(media_quiesce(a) == 0); /* cancel a queued waiter */
    CHECK(media_quiesce(c) == 0 && d->admitted); /* cancel an unused reservation */
    CHECK(media_quiesce(b) == 0 && media_quiesce(d) == 0 && !node->admissions);

    /* Delayed first-use of the second slot must neither expire its own first
     * picture nor consume the first slot's five-second firmware budget. */
    prepare_us = 2729998;
    /* A and B both start before either returns its first picture. */
    CHECK(media_submit(a, &first) == 0 && media_submit(b, &first) == 0);
    CHECK(media_submit(c, &first) == EAGAIN);
    reply(CIX_PUMP_EVENT);
    reply(CIX_PUMP_WAIT);
    run_once(&a->work);
    clock_us += 250000;
    prepare_us = 7090039;
    run_once(&b->work);
    prepare_us = 0;
    CHECK(!fa.errors && !fb.errors && a->busy && b->busy);
    CHECK(begins == 2 && a->lease != b->lease && fa.reads == 1 && fb.reads == 1);
    CHECK(a->lease->owner->marker == fa.marker && b->lease->owner->marker == fb.marker);
    CHECK(events == 1 && a->timer.armed && a->busy && a->frames.active);
    media_wake(a, a->generation + 1, EIO);
    CHECK(!a->fault && !a->work.queued && !b->work.queued);
    media_wake(a, a->generation, 0);
    media_wake(a, a->generation, 0);
    current = a;
    at_complete = submit_during_capture;
    reply(CIX_PUMP_COMPLETE);
    run_once(&a->work);
    CHECK(!a->busy && a->work.queued && !a->retry && !fa.ready);
    run_once(&a->work);
    CHECK(fa.ready == 1 && a->lease->credit && !b->lease->credit);

    /* STREAMOFF while the accepted picture is running; B keeps its own queues. */
    CHECK(media_submit(a, &first) == 0);
    run_once(&a->work);
    CHECK(!a->lease->credit && a->frames.active);
    reply(CIX_PUMP_WAIT);
    reply(CIX_PUMP_COMPLETE);
    stop_us = 6200000;
    CHECK(media_quiesce(a) == 0 && !a->lease && node->admissions == 1);
    stop_us = 0;
    CHECK(stops == 1 && pauses == 1 && !a->timer.armed && !c->admitted);
    CHECK(media_submit(d, &first) == EAGAIN && !d->admitted);
    for (unsigned int i = 0; i < 3; i++) {
        if (i)
            CHECK(media_submit(b, &first) == 0);
        else
            media_wake(b, b->generation, 0);
        reply(CIX_PUMP_COMPLETE);
        run_once(&b->work);
        CHECK(!b->busy && b->lease->credit && !c->work.queued && !d->work.queued);
    }
    CHECK(media_quiesce(b) == 0 && c->admitted && d->admitted && !fa.captures);
    run_once(&c->work);
    run_once(&d->work);
    CHECK(fc.ready == 2 && fd.ready == 1);
    CHECK(media_quiesce(c) == 0 && media_quiesce(d) == 0 && !node->admissions);

    /* A failed preparation never acquires hardware. */
    refuse_prepare = true;
    CHECK(media_submit(b, &first) == 0);
    run_once(&b->work);
    CHECK(strstr(fault_line, "128x128") != NULL && strstr(fault_line, "generation 0") != NULL);
    fault_line[0] = 0;
    CHECK(fb.errors == 1 && fb.last_error == EINVAL && !b->lease && begins == 2 && !stall_reports);
    CHECK(media_quiesce(b) == 0 && !b->pixels && !b->coded && !node->admissions);
    refuse_prepare = false;

    /* A failed STOP must retain B's memory and keep its position charged. */
    CHECK(media_submit(a, &first) == 0 && media_submit(b, &first) == 0);
    CHECK(media_submit(c, &first) == EAGAIN);
    run_once(&b->work);
    clock_us += 2200000; /* B was already waiting before A's cold begin. */
    prepare_us = 7100000;
    reply(CIX_PUMP_COMPLETE);
    run_once(&a->work);
    prepare_us = 0;
    CHECK(begins == 4 && fb.reads == 3 && !b->lease->credit);
    clock_us += 2799999;
    reply(CIX_PUMP_PROGRESS);
    media_timer(b);
    run_once(&b->work);
    CHECK(b->busy && b->frames.active && fb.last_error != ETIMEDOUT);
    clock_us++;
    media_timer(b);
    run_once(&b->work);
    CHECK(strstr(fault_line, "128x128") != NULL && strstr(fault_line, "active 1") != NULL);
    CHECK(fb.last_error == ETIMEDOUT && b->lease && !b->lease->credit && b->admitted && stall_reports == 1);
    CHECK(strstr(fault_line, "last event 2005") != NULL);
    CHECK(media_quiesce(b) == EBUSY && b->lease && b->coded && b->pixels);
    CHECK(a->admitted && b->admitted && !c->admitted && !c->work.queued);
    CHECK(media_quiesce(a) == 0 && !c->admitted && b->admitted);
    b->lease->credit = true; /* The engine independently proves retirement on retry. */
    CHECK(media_quiesce(b) == 0 && c->admitted);
    run_once(&c->work);
    CHECK(media_quiesce(c) == 0 && !node->admissions);

    /* EOS/LAST is visible only after a successful hardware retirement. */
    struct cixvpu_m2m_submission drain = first;
    drain.job.drain = true;
    CHECK(media_submit(a, &first) == 0);
    reply(CIX_PUMP_COMPLETE);
    run_once(&a->work);
    refuse_stop = true;
    CHECK(media_submit(a, &drain) == 0);
    run_once(&a->work);
    CHECK(!fa.captures && fa.last_error == EBUSY && a->lease && a->admitted);
    refuse_stop = false;
    CHECK(media_quiesce(a) == 0 && !a->lease);
    CHECK(media_submit(a, &first) == 0);
    reply(CIX_PUMP_COMPLETE);
    run_once(&a->work);
    CHECK(media_submit(a, &drain) == 0);
    run_once(&a->work);
    CHECK(fa.captures == 1 && !node->admissions && !a->lease);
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
    CHECK(media_submit(b, &large) == 0);
    reply(CIX_PUMP_COMPLETE);
    run_once(&b->work);
    CHECK(b->lease && b->lease != a->lease && !b->busy);
    CHECK(a->pixels != b->pixels && a->coded != b->coded &&
          a->lease->owner->marker == fa.marker && b->lease->owner->marker == fb.marker);
    for (unsigned int i = 0; i < 3; i++) {
        CHECK(media_submit(a, &large) == 0 && media_submit(b, &large) == 0);
        reply(CIX_PUMP_COMPLETE);
        run_once(&b->work);
        CHECK(b->lease->credit && a->busy);
        reply(CIX_PUMP_COMPLETE);
        run_once(&a->work);
        CHECK(a->lease->credit && !a->busy && !b->busy);
    }
    CHECK(media_quiesce(b) == 0 && !b->lease && a->admitted);
    CHECK(media_submit(a, &large) == 0);
    reply(CIX_PUMP_COMPLETE);
    run_once(&a->work);
    CHECK(a->completed_frames == 5);
    CHECK(media_quiesce(a) == 0 && !a->lease);

    media_release(a);
    media_release(b);
    media_release(c);
    media_release(d);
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
