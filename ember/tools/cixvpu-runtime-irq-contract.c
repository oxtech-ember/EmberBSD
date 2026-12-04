/* SPDX-License-Identifier: BSD-2-Clause */
/* Exact native handler and work callback, deterministic PIC and bus-space. */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cixvpu_resources.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "failed at %d: %s\n", __LINE__, #x); exit(1); } checks++; } while (0)
static unsigned checks, writes, mask_count, barriers, workers, queue_len;
typedef void *device_t;
typedef uintptr_t bus_space_handle_t;
typedef size_t bus_size_t;
typedef void *bus_space_tag_t;
typedef int kmutex_t;
static struct lwp { int unused; } test_lwp;
#define curlwp (&test_lwp)
struct work { int pending; };
struct workqueue { void (*dispatch)(struct work *, void *); void *cookie; };
static struct work *queue[4];
static struct workqueue wq;
static int (*interrupt_fn)(void *);
static void *interrupt_arg;
static bool in_irq, lock_held;
static uint32_t regs[0x400 / 4];
enum { KM_SLEEP, MUTEX_DEFAULT, IPL_VM, WQ_MPSAFE, PRI_NONE, IST_LEVEL, IST_MPSAFE };
#define BUS_SPACE_BARRIER_READ 1
#define BUS_SPACE_BARRIER_WRITE 2
#define container_of(p,t,m) ((t *)((char *)(p)-offsetof(t,m)))
static bool cpu_intr_p(void) { return in_irq; }
static bool cpu_softintr_p(void) { return false; }
static void *kmem_zalloc(size_t bytes,int flags) { (void)flags; return calloc(1,bytes); }
static void kmem_free(void *p,size_t bytes) { (void)bytes;free(p); }
static void mutex_init(kmutex_t *m, int type,int ipl) { (void)m;(void)type;CHECK(ipl==IPL_VM); }
static void mutex_destroy(kmutex_t *m) { (void)m;CHECK(!lock_held); }
static void mutex_enter(kmutex_t *m) { (void)m;CHECK(!lock_held);lock_held=true; }
static void mutex_exit(kmutex_t *m) { (void)m;CHECK(lock_held);lock_held=false; }
static const char *device_xname(device_t d) { CHECK(d!=NULL);return "cixvpu"; }
static void *intr_establish_xname_masked(unsigned irq,int ipl,int flags,int (*fn)(void *),void *arg,const char *name)
{ (void)flags;(void)name;CHECK(irq==358&&ipl==IPL_VM&&interrupt_fn==NULL);interrupt_fn=fn;interrupt_arg=arg;mask_count=1;return arg; }
static void intr_mask(void *ih) {CHECK(ih==interrupt_arg&&mask_count==0);mask_count++;}
static void intr_unmask(void *ih) {CHECK(ih==interrupt_arg&&mask_count==1);mask_count--;}
static void intr_disestablish(void *ih) {CHECK(!lock_held&&!in_irq&&ih==interrupt_arg&&mask_count==1);interrupt_fn=NULL;interrupt_arg=NULL;barriers++;}
static int fire(void);
static uint32_t during_join;
static void xc_barrier(unsigned flags) {
    CHECK(flags==0&&!lock_held&&!in_irq);barriers++;
    if (during_join) {
        CHECK(mask_count==0);
        regs[6]|=during_join;during_join=0;
        CHECK(fire()==1);
    }
}
static uint32_t bus_space_read_4(bus_space_tag_t t,bus_space_handle_t h,bus_size_t off)
{ (void)t;(void)h;CHECK(off<sizeof(regs)&&lock_held);return regs[off/4]; }
static void bus_space_write_4(bus_space_tag_t t,bus_space_handle_t h,bus_size_t off,uint32_t v)
{ (void)t;(void)h;CHECK(off<sizeof(regs)&&lock_held);writes++; if((off&0x3f)==0x1c){CHECK(v==0);regs[0x18/4]&=~(1U<<((off-0x200)/0x40));}regs[off/4]=v; }
static void bus_space_barrier(bus_space_tag_t t,bus_space_handle_t h,bus_size_t off,bus_size_t len,int flag)
{ (void)t;(void)h;CHECK(off<sizeof(regs)&&len==4&&flag==3); }
static int workqueue_create(struct workqueue **out,const char *name,void (*fn)(struct work *,void *),void *cookie,int pri,int ipl,int flags)
{ (void)name;(void)pri;(void)flags;CHECK(ipl==IPL_VM);wq.dispatch=fn;wq.cookie=cookie;*out=&wq;return 0; }
static void workqueue_enqueue(struct workqueue *q,struct work *w,void *cpu)
{ CHECK(q==&wq&&cpu==NULL&&lock_held&&!w->pending&&queue_len<4);queue[queue_len++]=w;w->pending=1; }
static void run_worker(void)
{ CHECK(queue_len>0&&!lock_held&&!in_irq);struct work *w=queue[0];memmove(queue,queue+1,--queue_len*sizeof(*queue));w->pending=0;wq.dispatch(w,wq.cookie);workers++; }
static void workqueue_wait(struct workqueue *q,struct work *w)
{ CHECK(q==&wq&&!lock_held&&!in_irq);while(w->pending)run_worker(); }
static void workqueue_destroy(struct workqueue *q) {CHECK(q==&wq&&queue_len==0);}
static int fire(void) {CHECK(interrupt_fn!=NULL);in_irq=true;int r=interrupt_fn(interrupt_arg);in_irq=false;return r;}
struct cixvpu_acpi_control {device_t dev; bus_space_tag_t bst; bus_space_handle_t bsh; bus_size_t span;
    bool started,power_attempted,clock_attempted,reset_safe,power_released_fault,mapped;
    struct {uint32_t id,nlsid,svn;bool identity_valid;}report;};
#include "irq-source.inc"

struct session {uint64_t generation;unsigned wakes;int error;bool join_self;};
static struct cixvpu_acpi_runtime_irq *target;
static void wake(void *cookie,uint64_t generation,int error) {
    struct session *s=cookie;CHECK(!in_irq&&!lock_held&&generation==s->generation);s->wakes++;s->error=error;
    if (s->join_self)
        CHECK(cixvpu_runtime_irq_unbind(target,0,generation)==EDEADLK);
}
static void hw(unsigned i,uint32_t root) {
    uint32_t *r=regs+(0x200+0x40*i)/4;r[1]=root;r[2]=r[3]=root!=0;r[5]=r[6]=0;
}
static void shared_quiet(const struct cixvpu_acpi_control *ctl,
    const struct cixvpu_resources *resources, unsigned failure)
{
    struct cixvpu_acpi_runtime_irq *e=NULL;
    struct session a={0}, b={0}, next={0};
    CHECK(cixvpu_runtime_irq_create(ctl,resources,&e)==0);
    hw(0,0x1003);hw(1,0x2003);
    CHECK(cixvpu_runtime_irq_bind(e,0,0x1003,wake,&a,&a.generation)==0);
    CHECK(cixvpu_runtime_irq_bind(e,1,0x2003,wake,&b,&b.generation)==0);
    regs[6]=1;
    CHECK(fire()==1 && regs[6]==0 && queue_len==1);
    /* The old callback is queued. A distinct event arrives during its join. */
    during_join=2;
    CHECK(cixvpu_runtime_irq_quiet(e,0,a.generation)==0);
    CHECK(queue_len==1 && mask_count==0 && a.wakes==0 && regs[6]==0);
    run_worker();
    CHECK(b.wakes==1 && b.error==0);
    CHECK(cixvpu_runtime_irq_notify(e,0,a.generation)==ESTALE);
    CHECK(cixvpu_runtime_irq_notify(e,1,a.generation)==ESTALE);
    CHECK(cixvpu_runtime_irq_status(e,0,a.generation)==0);
    CHECK(cixvpu_runtime_irq_notify(e,1,b.generation)==0);

    unsigned before=writes;
    if (failure) {
        /* Late retiring source, foreign source, or a changed peer root. */
        uint32_t pending=failure==1?3:failure==2?6:2;
        if (failure==3)
            hw(1,0x3003);
        regs[6]=pending;
        CHECK(fire()==1 && writes==before && regs[6]==pending && mask_count==1);
        CHECK(queue_len==1);
        run_worker();
        CHECK(b.wakes==2 && b.error==EIO && a.wakes==0);
        regs[6]=0;
        CHECK(cixvpu_runtime_irq_status(e,0,a.generation)==EIO);
        CHECK(cixvpu_runtime_irq_status(e,1,b.generation)==EIO);
    } else {
        hw(0,0);
        CHECK(cixvpu_runtime_irq_unbind(e,0,a.generation)==0 && mask_count==0);
        CHECK(cixvpu_runtime_irq_status(e,0,a.generation)==ESTALE);
        regs[6]=2;CHECK(fire()==1 && regs[6]==0);
        run_worker();
        CHECK(b.wakes==2 && b.error==0);
        hw(0,0x4003);
        CHECK(cixvpu_runtime_irq_bind(e,0,0x4003,wake,&next,&next.generation)==0);
        CHECK(next.generation!=a.generation);
        CHECK(cixvpu_runtime_irq_quiet(e,0,a.generation)==ESTALE);
        CHECK(cixvpu_runtime_irq_quiet(e,0,next.generation)==0 && mask_count==0);
        a.generation=next.generation;
    }
    hw(0,0);hw(1,0);
    CHECK(cixvpu_runtime_irq_unbind(e,0,a.generation)==0);
    CHECK(cixvpu_runtime_irq_quiet(e,1,b.generation)==0 && mask_count==1);
    CHECK(cixvpu_runtime_irq_unbind(e,1,b.generation)==0);
    CHECK(cixvpu_runtime_irq_destroy(&e)==0);
}
int main(void) {
    struct cixvpu_acpi_runtime_irq *engine=NULL;
    struct session a={0},b={0},c={0};
    struct cixvpu_acpi_control control={.dev=&a,.span=sizeof(regs),.started=true,.mapped=true,
        .power_attempted=true,.clock_attempted=true,.report={.id=0x56648002,.nlsid=4,.svn=0xe0c1afe1,.identity_valid=true}};
    struct cixvpu_resources r={.nmem=2,.nirq=1,.irq=358,.cca_present=1,
        .mem={{0x10000,0x10000,0x10000},{0x20000,0x20000,0x10000}}};
    control.reset_safe=true;
    CHECK(cixvpu_runtime_irq_create(&control,&r,&engine)==ENOTSUP&&engine==NULL);
    control.reset_safe=false;
    CHECK(cixvpu_runtime_irq_create(&control,&r,&engine)==0&&mask_count==1);
    target=engine;a.join_self=true;
    hw(0,0x1003);hw(2,0x2003);
    regs[6]=2;
    CHECK(cixvpu_runtime_irq_bind(engine,0,0x1003,wake,&a,&a.generation)==EBUSY&&mask_count==1);
    regs[6]=0;
    CHECK(cixvpu_runtime_irq_bind(engine,0,0x2003,wake,&a,&a.generation)==EBUSY);
    CHECK(cixvpu_runtime_irq_bind(engine,0,0x1003,wake,&a,&a.generation)==0&&mask_count==0);
    CHECK(cixvpu_runtime_irq_bind(engine,2,0x2003,wake,&b,&b.generation)==0&&b.generation!=a.generation);
    CHECK(cixvpu_runtime_irq_quiet(engine,0,b.generation)==ESTALE&&mask_count==0);
    CHECK(cixvpu_runtime_irq_notify(engine,0,b.generation)==ESTALE&&writes==0);
    regs[0x298/4]=1;
    CHECK(cixvpu_runtime_irq_notify(engine,2,b.generation)==EBUSY&&writes==0);
    regs[0x298/4]=0;
    CHECK(cixvpu_runtime_irq_notify(engine,2,b.generation)==0&&regs[0x2a0/4]==1&&writes==1);
    regs[6]=5;CHECK(fire()==1&&regs[6]==0&&queue_len==2&&writes==3);
    regs[6]=1;CHECK(fire()==1&&queue_len==2&&writes==4);
    run_worker();run_worker();CHECK(a.wakes==1&&b.wakes==1&&a.error==0&&b.error==0);
    CHECK(cixvpu_runtime_irq_unbind(engine,0,a.generation)==EBUSY);
    regs[6]=1;CHECK(fire()==1);hw(0,0);
    CHECK(cixvpu_runtime_irq_unbind(engine,0,a.generation)==0&&a.wakes==1&&queue_len==0);
    hw(0,0x1003);CHECK(cixvpu_runtime_irq_bind(engine,0,0x1003,wake,&c,&c.generation)==0&&c.generation!=a.generation);
    CHECK(cixvpu_runtime_irq_notify(engine,0,a.generation)==ESTALE);
    unsigned before=writes;regs[6]=3;CHECK(fire()==1&&mask_count==1&&regs[6]==3&&writes==before);
    run_worker();run_worker();CHECK(c.error==EIO&&b.error==EIO);
    CHECK(cixvpu_runtime_irq_notify(engine,2,b.generation)==EIO&&writes==before);
    CHECK(cixvpu_runtime_irq_destroy(&engine)==EBUSY&&engine!=NULL);
    regs[6]=0;hw(0,0);hw(2,0);
    CHECK(cixvpu_runtime_irq_unbind(engine,0,c.generation)==0);
    CHECK(cixvpu_runtime_irq_unbind(engine,2,b.generation)==0);
    CHECK(cixvpu_runtime_irq_destroy(&engine)==0&&engine==NULL&&barriers>=1);
    CHECK(cixvpu_runtime_irq_create(&control,&r,&engine)==0);
    hw(0,0x1003);
    CHECK(cixvpu_runtime_irq_bind(engine,0,0x1003,wake,&c,&c.generation)==0);
    hw(0,0x2003);regs[6]=1;before=writes;
    CHECK(fire()==1&&mask_count==1&&regs[6]==1&&writes==before);
    run_worker();CHECK(c.error==EIO);
    CHECK(cixvpu_runtime_irq_quiet(engine,0,c.generation)==0&&mask_count==1);
    CHECK(cixvpu_runtime_irq_notify(engine,0,c.generation)==ESTALE);
    CHECK(cixvpu_runtime_irq_unbind(engine,0,c.generation)==EBUSY);
    regs[6]=0;hw(0,0);
    CHECK(cixvpu_runtime_irq_unbind(engine,0,c.generation)==0);
    CHECK(cixvpu_runtime_irq_destroy(&engine)==0);
    CHECK(cixvpu_runtime_irq_create(&control,&r,&engine)==0);hw(0,0x1003);
    CHECK(cixvpu_runtime_irq_bind(engine,0,0x1003,wake,&c,&c.generation)==0);
    CHECK(cixvpu_runtime_irq_status(engine,0,c.generation)==0);
    CHECK(cixvpu_runtime_irq_status(engine,1,c.generation)==ESTALE);
    CHECK(cixvpu_runtime_irq_status(engine,0,0)==EINVAL);
    regs[6]=3;CHECK(fire()==1&&queue_len==1);
    regs[6]=0; /* Firmware cleared raw status before the error callback ran. */
    unsigned wake_count=c.wakes;
    CHECK(cixvpu_runtime_irq_quiet(engine,0,c.generation)==0&&mask_count==1&&queue_len==0&&c.wakes==wake_count);
    CHECK(cixvpu_runtime_irq_status(engine,0,c.generation)==EIO);
    hw(2,0x2003);CHECK(cixvpu_runtime_irq_bind(engine,2,0x2003,wake,&b,&b.generation)==EIO);
    regs[6]=1;before=writes;CHECK(fire()==0&&writes==before&&regs[6]==1&&queue_len==0);
    CHECK(cixvpu_runtime_irq_quiet(engine,0,c.generation)==0&&mask_count==1);
    regs[6]=0;hw(0,0);hw(2,0);
    CHECK(cixvpu_runtime_irq_unbind(engine,0,c.generation)==0);
    CHECK(cixvpu_runtime_irq_status(engine,0,c.generation)==ESTALE);
    CHECK(cixvpu_runtime_irq_destroy(&engine)==0);
    CHECK(interrupt_fn==NULL&&workers>=4);
    for (unsigned failure=0;failure<4;failure++)
        shared_quiet(&control,&r,failure);
    printf("cixvpu runtime IRQ: %u checks, 0 failures\n",checks);return 0;
}
