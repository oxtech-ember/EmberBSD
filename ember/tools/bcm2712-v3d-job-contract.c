/* Origin: EmberBSD actual-source TFU failure/lifetime contract, 2026-10-11. */
/* SPDX-License-Identifier: BSD-2-Clause */
#define BCMV3D_JOB_CONTRACT
#define BCMV3D_RESV_CONTRACT
#include "bcm2712-v3d-bo-contract.c"
#include "../../sys/external/bsd/drm2/bcmv3d/bcmv3d_cl_reject.h"
#include "../../sys/external/bsd/drm2/bcmv3d/bcmv3d_tfu_reject.h"
#include <time.h>
#include <limits.h>
#include <setjmp.h>
#include <stdarg.h>
#include <sys/queue.h>
#ifndef __arraycount
#define __arraycount(a) (sizeof(a) / sizeof((a)[0]))
#endif
#define BUS_DMASYNC_PREWRITE 1
#define BUS_DMASYNC_PREREAD 2
#define BUS_DMASYNC_POSTWRITE 4
#define BUS_DMASYNC_POSTREAD 8
#define MUTEX_DEFAULT 0
#define IPL_NONE 0
#define IPL_VM 1
#define PWAIT 0
#define PCATCH 1
#define MAX(a,b) ((a) > (b) ? (a) : (b))
#ifndef ETIME
#define ETIME 62
#endif
#define ACPI_FAILURE(e) ((e) != 0)
#define ACPI_LEVEL_SENSITIVE 1
static void (*on_event_read)(const volatile unsigned *);
static unsigned contract_atomic_load(const volatile unsigned *p)
{
 unsigned value = *p;
 if (on_event_read != NULL) on_event_read(p);
 return value;
}
#define atomic_load_acquire(p) contract_atomic_load(p)
#define atomic_load_relaxed(p) (*(p))
#define atomic_store_release(p,v) (*(p)=(v))
#define atomic_store_relaxed(p,v) (*(p)=(v))
static unsigned atomic_cas_uint(volatile unsigned *p, unsigned old, unsigned v)
{ unsigned was=*p; if(was==old)*p=v; return was; }
static void atomic_inc_uint(volatile unsigned *p) { ++*p; }
static void atomic_dec_uint(volatile unsigned *p) { CHECK(*p>0); --*p; }
struct acpi_resources { int dummy; };
struct acpi_irq { int ar_irq, ar_type; };
static const int acpi_resource_parse_ops_quiet;
static struct acpi_irq irq={282,ACPI_LEVEL_SENSITIVE};
static struct acpi_irq core_irq={281,ACPI_LEVEL_SENSITIVE};
static kmutex_t *irq_mutex;
static void mutex_init(kmutex_t *m,int a,int b)
{ *m=0; if (b == IPL_VM) irq_mutex=m; }
static void mutex_destroy(kmutex_t *m) { CHECK(*m==0); }
static char diagnostic_log[1024];
static void aprint_error_dev(device_t d,const char *fmt,...)
{
 va_list ap;
 va_start(ap,fmt);
 vsnprintf(diagnostic_log,sizeof(diagnostic_log),fmt,ap);
 va_end(ap);
}
static void aprint_normal_dev(device_t d,const char *fmt,...) { }
static int acpi_resource_parse(device_t d,ACPI_HANDLE h,const char *s,
    struct acpi_resources *r,const int *p) { return 0; }
static struct acpi_irq *acpi_res_irq(struct acpi_resources *r,int n) { return n?&core_irq:&irq; }
static void acpi_resource_cleanup(struct acpi_resources *r) { }
static int (*handler)(void *);
static void *handler_arg;
static int (*core_handler)(void *);
static void *core_arg;
static unsigned core_mask_count;
static bool controller_masked, drained;
static unsigned mask_count;
static unsigned reg_calls, fail_reg, starts, sleeps, model_case, writes;
static unsigned flushes;
static bool src_owned, dst_owned, scratch_owned, ptes_synced;
static bool tfu_owned[4];
static unsigned tfu_owned_count;
static bool retired, revoke_synced, revoked;
static struct drm_file *close_during_submit;
/* The handle reference of each object, zero after an early close. */
static unsigned open_refs = 1;
static uint64_t time_ns;
static uint32_t regs[0x1240/4];
static void *acpi_intr_establish_irq(device_t d,struct acpi_irq *r,int ipl,
    bool m,int (*h)(void *),void *a,const char *n)
{ if(r==&core_irq) { CHECK(!core_handler); core_handler=h; core_arg=a; return &core_irq; } CHECK(!handler); handler=h; handler_arg=a; return &irq; }
static void acpi_intr_mask(void *h)
{ if(h==&core_irq) { core_mask_count++; return; } mask_count++; controller_masked=true; drained=false; }
static void xc_barrier(int n) { CHECK(controller_masked); CHECK(irq_mutex == NULL || *irq_mutex == 0); drained=true; }
static void acpi_intr_unmask(void *h)
{ if(h==&core_irq) { CHECK(core_mask_count>0); --core_mask_count; return; } CHECK(drained && mask_count>0); controller_masked=--mask_count!=0; }
static void acpi_intr_disestablish(void *h)
{ if(h==&core_irq) { CHECK(core_mask_count>0); core_handler=NULL; core_arg=NULL; core_mask_count=0; return; } CHECK(controller_masked && drained); handler=NULL; handler_arg=NULL; mask_count=0; }
static void (*on_wakeup)(const void *);
static void (*on_engine_start)(void);
static int (*on_sleep)(const void *, int, const char *, int, kmutex_t *);
static void wakeup(void *p) { if (on_wakeup != NULL) on_wakeup(p); }
static void delay(unsigned n) { time_ns+=(uint64_t)n*1000; }
static unsigned clock_hz = 1000;
static unsigned mstohz(unsigned n) { return (n * clock_hz + 999) / 1000; }
static int getticks(void) { return (int)(unsigned)(time_ns / (1000000000 / clock_hz)); }
static void getnanouptime(struct timespec *t)
{ t->tv_sec=time_ns/1000000000; t->tv_nsec=time_ns%1000000000; }
#ifndef timespecsub
#define timespecsub(a,b,r) do { \
 (r)->tv_sec=(a)->tv_sec-(b)->tv_sec; (r)->tv_nsec=(a)->tv_nsec-(b)->tv_nsec; \
 if((r)->tv_nsec<0) { --(r)->tv_sec; (r)->tv_nsec+=1000000000; } } while(0)
#endif
static void bus_dmamap_sync(bus_dma_tag_t t,bus_dmamap_t m,size_t o,size_t n,int ops);
static int bcmv3d_takeover_hub_peek(bus_size_t r,uint32_t *v);
static int bcmv3d_takeover_hub_poke(bus_size_t r,uint32_t v);
static int tsleep(void *p,int f,const char *n,int ticks);
static int mtsleep(void *p,int f,const char *n,int ticks,kmutex_t *m);
static int bcmv3d_takeover_core_peek(bus_size_t r,uint32_t *v);
static int bcmv3d_takeover_core_poke(bus_size_t r,uint32_t v);
static int copyin(const void *src,void *dst,size_t n)
{ if((uintptr_t)src<4096)return EFAULT; memcpy(dst,src,n); return 0; }

/*
 * The test is the only thread. It runs the worker loop when it drains the
 * queue: the loop returns here when it would sleep for a job or exit.
 */
typedef int kcondvar_t;
struct lwp { int unused; };
#define PRI_NONE (-1)
#define KTHREAD_MPSAFE 1
#define KTHREAD_MUSTJOIN 2
#define hz ((int)clock_hz)
static struct lwp worker_lwp;
static void (*worker_body)(void *);
static void *worker_arg;
static jmp_buf worker_idle;
static bool worker_exited, fail_kthread;
static unsigned worker_wakes, bo_sleeps, room_sleeps;
static const kcondvar_t *bo_sleeper;
static bool bo_woken;
static int (*on_bo_sleep)(kmutex_t *, int);
static int (*on_room_sleep)(kmutex_t *);
static int
kthread_create(int pri, int flags, void *ci, void (*body)(void *), void *arg,
    struct lwp **lwp, const char *fmt)
{
	CHECK(pri == PRI_NONE && flags == (KTHREAD_MPSAFE | KTHREAD_MUSTJOIN));
	CHECK(ci == NULL && worker_body == NULL && fmt != NULL);
	if (fail_kthread)
		return EAGAIN;
	worker_body = body; worker_arg = arg; *lwp = &worker_lwp;
	worker_exited = false;
	return 0;
}
static void
worker_drain(void)
{
	CHECK(worker_body != NULL && !worker_exited);
	if (setjmp(worker_idle) == 0)
		worker_body(worker_arg);
}
static void
kthread_exit(int status)
{
	CHECK(status == 0);
	worker_exited = true;
	longjmp(worker_idle, 1);
}
static int
kthread_join(struct lwp *lwp)
{
	CHECK(lwp == &worker_lwp);
	worker_drain();
	CHECK(worker_exited);
	worker_body = NULL;
	return 0;
}
static void cv_init(kcondvar_t *cv, const char *name) { *cv = 1; }
static void cv_destroy(kcondvar_t *cv) { CHECK(*cv == 1); *cv = 0; }
static void cv_signal(kcondvar_t *cv) { CHECK(*cv == 1); worker_wakes++; }
static void
cv_broadcast(kcondvar_t *cv)
{
	CHECK(*cv == 1);
	if (bo_sleeper == cv)
		bo_woken = true;
}
static void
cv_wait(kcondvar_t *cv, kmutex_t *m)
{
	/* Only the idle worker sleeps here. */
	CHECK(*cv == 1 && *m == 1);
	mutex_exit(m);
	longjmp(worker_idle, 1);
}
static int
cv_wait_sig(kcondvar_t *cv, kmutex_t *m)
{
	CHECK(*cv == 1 && *m == 1);
	room_sleeps++;
	CHECK(on_room_sleep != NULL && room_sleeps < 100);
	return on_room_sleep(m);
}
static int
cv_timedwait_sig(kcondvar_t *cv, kmutex_t *m, int ticks)
{
	CHECK(*cv == 1 && *m == 1 && ticks > 0 && ticks <= hz);
	bo_sleeps++;
	bo_sleeper = cv; bo_woken = false;
	int error = on_bo_sleep != NULL ? on_bo_sleep(m, ticks) : EWOULDBLOCK;
	bo_sleeper = NULL;
	if (!bo_woken)
		time_ns += (uint64_t)ticks * (1000000000 / clock_hz);
	return error;
}

struct dma_fence;
static long contract_resv_wait(struct dma_fence *, long);
#include "bcm2712-v3d-sync-model.h"
#include "bcmv3d-kheapsort-model.h"
#include "bcm2712-v3d-resv-model.h"
#include "job-body.h"

/* The driver keeps a failed job until reboot. Find it in the live blocks. */
static struct bcmv3d_work *live_works[BCMV3D_QUEUE_MAX + 4];
static void
track_work(void *p, size_t n, bool allocated_now)
{
	if (n != sizeof(struct bcmv3d_work))
		return;
	for (unsigned i = 0; i < __arraycount(live_works); i++) {
		if (live_works[i] == (allocated_now ? NULL : p)) {
			live_works[i] = allocated_now ? p : NULL;
			return;
		}
	}
	CHECK(false);
}
/* Model a reboot only: release the one retained job. */
static void
reboot_work(void)
{
	struct bcmv3d_work *work = NULL;
	unsigned count = 0;

	for (unsigned i = 0; i < __arraycount(live_works); i++)
		if (live_works[i] != NULL) {
			work = live_works[i];
			count++;
		}
	CHECK(count == 1);
	for (unsigned i = 0; i < work->count; i++)
		bcmv3d_to_bo(work->objects[i])->busy = 0;
	bcmv3d_work_free(work);
}

/*
 * One admitted job, then the worker. The result is the admission error, or
 * the error of the completed job fence.
 */
static int
finish_job(int error)
{
	if (error != 0)
		return error;
	last_fence_status = 0;
	worker_drain();
	CHECK(last_fence_status != 0);
	return last_fence_status < 0 ? last_fence_status : 0;
}
static int
run_tfu(struct drm_device *d, void *a, struct drm_file *f)
{ return finish_job(bcmv3d_submit_tfu(d, a, f)); }
static int __attribute__((unused))
run_csd(struct drm_device *d, void *a, struct drm_file *f)
{ return finish_job(bcmv3d_submit_csd(d, a, f)); }
static int __attribute__((unused))
run_cl(struct drm_device *d, void *a, struct drm_file *f)
{ return finish_job(bcmv3d_submit_cl(d, a, f)); }

static long
contract_resv_wait(struct dma_fence *f, long timeout)
{
	CHECK(resv_engine_lock == NULL || *resv_engine_lock == 0);
	resv_waits++;
	return f->status ? timeout : resv_wait_fault ? resv_wait_result : input_wait_result;
}
static void
contract_resv_engine(struct bcmv3d_job *job)
{
	CHECK(resv_locks == 0 && resv_contexts == 0 && resv_arrays == 0);
	struct dma_fence *f = NULL;
	unsigned count = job->nbo ? job->nbo : job->ntfu;
	for (unsigned i = 0; i < count; i++) {
		struct bcmv3d_bo *bo = job->nbo ? bcmv3d_to_bo(job->bos[i]) : job->tfu_bos[i];
		CHECK(bo != NULL && bo->cma.base.resv->owner == NULL);
		struct dma_fence *next = bo->cma.base.resv->exclusive;
		CHECK(next && next->status == 0 && next->context == job->fence_context &&
		    next->seqno == job->fence_seqno);
		if (f) CHECK(f == next);
		f = next;
	}
}

static uint32_t core_regs[0xa00/4];
/* Contracts that include this file read the counters marked unused. */
static unsigned __attribute__((unused)) csd_starts;
static unsigned csd_writes, cache_phase, csd_owned;
static bool csd_model;
static bool cl_model, cl_render;
static unsigned __attribute__((unused)) cl_bins;
static unsigned cl_renders;
static void csd_complete(void);
static void cl_complete(void);
static int bcmv3d_takeover_core_peek(bus_size_t r,uint32_t *v)
{
 if(++reg_calls==fail_reg){ *v=0xbad0bad0;return EIO; }
 CHECK(r/4<__arraycount(core_regs)); *v=core_regs[r/4];
 if(r==0x30 && model_case==20 && cache_phase==1)*v|=1;
 if(r==0x30 && model_case==21 && cache_phase==2)*v|=0x100;
 if(r==0x30 && model_case==22 && cache_phase==3)*v|=1;
 return 0;
}
static int bcmv3d_takeover_core_poke(bus_size_t r,uint32_t v)
{
 if(++reg_calls==fail_reg)return EIO;
 CHECK(r/4<__arraycount(core_regs));
 if(r==V3D_INT_CLR)core_regs[V3D_INT_STS/4]&=~v;
 else core_regs[r/4]=v;
 if(r==0x30) {
  if(v==1) { CHECK(ptes_synced && csd_owned>0); cache_phase=1; }
  else if(v==0x100) { CHECK(retired && cache_phase==1); cache_phase=2; }
  else if(v==5) { CHECK(retired && cache_phase==2); cache_phase=3; }
  else CHECK(false);
  core_regs[r/4]=0;
 }
 if(cl_model && (r==0x168 || r==0x16c)) {
  struct bcmv3d_job *j=core_arg;
  CHECK(core_mask_count==0 && !controller_masked && cache_phase==1);
  CHECK(csd_owned==j->nbo && scratch_owned && ptes_synced);
  for(unsigned i=0;i<j->nbo;i++) {
   struct bcmv3d_bo *bo=bcmv3d_to_bo(j->bos[i]); uint32_t *pt=j->pt->cma.vaddr;
   CHECK(bo->busy && bo->cma.base.refs>=1);
   for(unsigned p=0;p<bo->cma.dmasize/PAGE_SIZE;p++)
    CHECK((pt[(bo->gpu>>12)+p]&(V3D_PTE_VALID|V3D_PTE_WRITE))==(V3D_PTE_VALID|V3D_PTE_WRITE));
  }
  cl_render=r==0x16c;
  if(cl_render)cl_renders++;else {
   cl_bins++;
   CHECK(core_regs[0x30c/4]==0 && core_regs[0x170/4]!=0 &&
       core_regs[0x174/4]!=0 && (core_regs[0x15c/4]&2)!=0);
  }
  if(close_during_submit) {
   for(unsigned h=1;h<16;h++)if(close_during_submit->handles[h])close_handle(close_during_submit,h);
   for(unsigned i=0;i<j->nbo;i++)CHECK(j->bos[i]->refs==1);
   close_during_submit=NULL;
  }
  contract_resv_engine(j); if(on_engine_start != NULL)on_engine_start();
  if(model_case!=1 && model_case!=11 && model_case<=40)cl_complete();
 }
 if(r>V3D_CSD_CFG0 && r<=V3D_CSD_CFG0+28)csd_writes++;
 if(r==V3D_CSD_CFG0) {
  struct bcmv3d_job *j=core_arg;
  CHECK(csd_writes==7 && core_regs[(V3D_CSD_CFG0+28)/4]==0);
  CHECK(core_mask_count==0 && !controller_masked && cache_phase==1);
  CHECK(csd_owned==j->nbo && scratch_owned && ptes_synced);
  for(unsigned i=0;i<j->nbo;i++) {
   struct bcmv3d_bo *bo=bcmv3d_to_bo(j->bos[i]); uint32_t *pt=j->pt->cma.vaddr;
   CHECK(bo->busy && bo->cma.base.refs>=2);
   for(unsigned p=0;p<bo->cma.dmasize/PAGE_SIZE;p++)
    CHECK((pt[(bo->gpu>>12)+p]&(V3D_PTE_VALID|V3D_PTE_WRITE))==(V3D_PTE_VALID|V3D_PTE_WRITE));
  }
  if(close_during_submit) {
   for(unsigned h=1;h<16;h++)if(close_during_submit->handles[h])close_handle(close_during_submit,h);
   for(unsigned i=0;i<j->nbo;i++)CHECK(j->bos[i]->refs==1);
   close_during_submit=NULL;
  }
  csd_writes=0; csd_starts++; core_regs[V3D_CSD_STATUS/4]|=2;
  contract_resv_engine(j); if(on_engine_start != NULL)on_engine_start();
  if(model_case!=1 && model_case!=11 && model_case<=40)csd_complete();
 }
 return 0;
}
static void cl_complete(void)
{
 struct bcmv3d_job *j=core_arg;
 uint32_t expected=cl_render?1:2;
 CHECK(core_mask_count==0 && core_handler);
 if(cl_render)retired=true;
 core_regs[V3D_INT_STS/4]=model_case==31?expected^3:expected;
 if(model_case==32)regs[V3D_MMU/4]|=1U<<12;
 if(model_case==33 && cl_render)((uint32_t *)j->scratch->cma.vaddr)[0]^=1;
 core_handler(core_arg);
 if(model_case==34) { core_regs[V3D_INT_STS/4]=expected;core_handler(core_arg); }
 if(model_case==35)core_regs[V3D_INT_STS/4]=expected;
 if(model_case==36)regs[V3D_INT_STS/4]=1;
}
static void csd_complete(void)
{
 CHECK(core_mask_count==0 && core_handler);
 retired=true;
 /* First CM5 V3D 7.1 CSDDONE snapshot, not the V3D 4.x counter layout. */
 core_regs[V3D_CSD_STATUS/4]=0x10002080;
 core_regs[V3D_INT_STS/4]=model_case==4?1:V3D_CSD_DONE;
 if(model_case==5)regs[V3D_MMU/4]|=1U<<12;
 core_handler(core_arg);
 if(model_case==2)core_regs[V3D_INT_STS/4]=1;
 if(model_case==3)regs[V3D_INT_STS/4]=1;
 if(model_case==6) { core_regs[V3D_INT_STS/4]=V3D_CSD_DONE; core_handler(core_arg); }
}
static void
bus_dmamap_sync
(bus_dma_tag_t t,bus_dmamap_t m,size_t o,size_t n,int ops)
{
	struct bcmv3d_job *j=handler_arg;
	CHECK(o==0 && n==m->dm_mapsize && j!=NULL);
 if(j->nbo) {
  if(m==j->pt->cma.dmamap) {
   uint32_t *pt=j->pt->cma.vaddr; CHECK(ops==1 && csd_owned==j->nbo);
   if(pt[bcmv3d_to_bo(j->bos[0])->gpu>>12]) { CHECK(!retired && scratch_owned); ptes_synced=true; }
   else { CHECK(retired && cache_phase==3 && !scratch_owned); revoke_synced=true; }
  } else if(m==j->scratch->cma.dmamap) {
   if(ops==3) { CHECK(!scratch_owned && csd_owned==j->nbo); scratch_owned=true; }
   else { CHECK(ops==12 && scratch_owned && cache_phase==3 && retired); scratch_owned=false; }
  } else {
   bool found=false; for(unsigned i=0;i<j->nbo;i++)if(m==bcmv3d_to_bo(j->bos[i])->cma.dmamap)found=true;
   CHECK(found);
   if(ops==3) { if(csd_owned==0)retired=revoke_synced=revoked=ptes_synced=false; csd_owned++; }
   else { CHECK(ops==12 && csd_owned>0 && revoked && cache_phase==3); csd_owned--; }
  }
  return;
 }

	CHECK(j->ntfu > 0 && j->ntfu <= 4);
	if(m==j->scratch->cma.dmamap) {
		CHECK(tfu_owned_count == j->ntfu);
		if(ops==3) { CHECK(!scratch_owned); scratch_owned=true; }
		else { CHECK(ops==12 && retired && scratch_owned); scratch_owned=false; }
	} else if(m==j->pt->cma.dmamap) {
		uint32_t *pt=j->pt->cma.vaddr;
		CHECK(ops==1 && tfu_owned_count==j->ntfu);
		if(pt[j->src->gpu>>12] || pt[j->dst->gpu>>12]) {
			CHECK(!retired && scratch_owned); ptes_synced=true;
		} else {
			CHECK(retired && !scratch_owned); revoke_synced=true;
		}
	} else {
		unsigned slot=0;
		while(slot<j->ntfu && j->tfu_bos[slot]->cma.dmamap!=m)slot++;
		CHECK(slot<j->ntfu);
		struct bcmv3d_bo *bo=j->tfu_bos[slot];
		if((ops&3)!=0) {
			CHECK(ops==(bo==j->dst?3:1) && !tfu_owned[slot]);
			if(tfu_owned_count==0)retired=revoke_synced=revoked=ptes_synced=false;
			tfu_owned[slot]=true;tfu_owned_count++;
		} else {
			CHECK(ops==(bo==j->dst?12:4) && tfu_owned[slot]);
			CHECK(retired && revoke_synced && revoked);
			tfu_owned[slot]=false;CHECK(tfu_owned_count>0);tfu_owned_count--;
		}
		src_owned=dst_owned=false;
		for(unsigned i=0;i<j->ntfu;i++) {
			if(j->tfu_bos[i]==j->src)src_owned=tfu_owned[i];
			if(j->tfu_bos[i]==j->dst)dst_owned=tfu_owned[i];
		}
	}

}

static int
bcmv3d_takeover_hub_peek(bus_size_t r,uint32_t *v)
{
	if (++reg_calls == fail_reg) { *v=0xbad0bad0; return EIO; }
	CHECK(r/4 < __arraycount(regs));
	*v=regs[r/4];
	if (r==V3D_MMUC && model_case==7) *v|=4;
	if (r==V3D_MMU && model_case==8) *v|=128;
	if (r==V3D_MMU && revoke_synced && *v==V3D_MMU_VALUE)
		revoked=true;
	return 0;
}

static void
complete(void)
{
	CHECK(!controller_masked && handler!=NULL);
	retired=true;
	regs[V3D_TFU_CS/4]=(regs[V3D_TFU_CS/4]+0x10000)&0xff0000;
	if(model_case==2)regs[V3D_TFU_CS/4]|=1;
	if(model_case==3)regs[V3D_TFU_CS/4]-=0x10000;
	regs[V3D_INT_STS/4]=model_case==4?0x30:V3D_TFUC;
	if(model_case==5)regs[V3D_MMU/4]|=1U<<12;
	handler(handler_arg);
	if(model_case==6) {
		regs[V3D_INT_STS/4]=V3D_TFUC;
		handler(handler_arg);
	}
}

static int
bcmv3d_takeover_hub_poke(bus_size_t r,uint32_t v)
{
	if (++reg_calls == fail_reg) return EIO;
	CHECK(r/4 < __arraycount(regs));
	if (r==V3D_MMU) v&=~4U;
	if (r==V3D_MMUC && v==3) {
		flushes++;
		if(model_case==9 && flushes==2)return EIO;
		v=1;
	}
	if(r==V3D_INT_CLR)regs[V3D_INT_STS/4]&=~v;
	else regs[r/4]=v;
	if(r>=0x70c && r<=0x734)writes++;
	if(r==V3D_ICFG) {
		struct bcmv3d_job *j=handler_arg;
		uint32_t *pt=j->pt->cma.vaddr;
		CHECK(writes==11); writes=0;
		CHECK(src_owned && dst_owned && scratch_owned && ptes_synced);
		CHECK(j->src->cma.base.refs>=1+open_refs && j->dst->cma.base.refs>=1+open_refs);
		CHECK(j->src->busy && j->dst->busy);
		CHECK((v & 1U) != 0 && tfu_owned_count == j->ntfu);
		for(unsigned i=0;i<j->ntfu;i++) {
			struct bcmv3d_bo *bo=j->tfu_bos[i];
			CHECK(bo->busy && bo->cma.base.refs>=1+open_refs);
			for(unsigned p=0;p<bo->cma.dmasize/4096;p++) {
				unsigned flags=pt[(bo->gpu>>12)+p]&(V3D_PTE_VALID|V3D_PTE_WRITE);
				CHECK(flags==(bo==j->dst?(V3D_PTE_VALID|V3D_PTE_WRITE):V3D_PTE_VALID));
			}
			CHECK(pt[(bo->gpu>>12)+bo->cma.dmasize/4096]==0);
		}
		if(close_during_submit!=NULL) {
			for(unsigned h=1;h<16;h++)
				if(close_during_submit->handles[h])close_handle(close_during_submit,h);
			CHECK(j->src->cma.base.refs==1 && j->dst->cma.base.refs==1);
			CHECK(gems==2+j->ntfu); close_during_submit=NULL;
		}
		starts++; regs[V3D_TFU_CS/4]|=1;
		if(model_case==10)((uint32_t *)j->scratch->cma.vaddr)[0]^=1;
		contract_resv_engine(j); if(on_engine_start != NULL)on_engine_start();
  if(model_case!=1 && model_case!=11 && model_case<=40)complete();
	}
	return 0;
}
static int tsleep(void *p,int f,const char *n,int ticks)
{
	if (on_sleep != NULL) return on_sleep(p, f, n, ticks, NULL);
	time_ns+=1000000; sleeps++;
	if(model_case==11 && sleeps%5==0) { if(cl_model)cl_complete(); else if(csd_model)csd_complete(); else complete(); }
	return EWOULDBLOCK;
}

static int
mtsleep(void *p,int f,const char *n,int ticks,kmutex_t *m)
{
 if (on_sleep != NULL) return on_sleep(p, f, n, ticks, m);
 CHECK(m == irq_mutex && *m == 1);
 mutex_exit(m);
 int error = tsleep(p, f, n, ticks);
 mutex_enter(m);
 return error;
}

static struct drm_v3d_submit_tfu
setup(struct bcmv3d_device *c,struct drm_device *d,struct drm_file *f)
{
	struct drm_v3d_create_bo a={.size=V3D_COPY_SIZE},b=a;
	*c=(struct bcmv3d_device){.drm=d,.bo_total=BCMV3D_BO_TOTAL};
	*d=(struct drm_device){.dev_private=c}; *f=(struct drm_file){0};
	memset(regs,0,sizeof(regs)); memset(core_regs,0,sizeof(core_regs)); regs[V3D_MMU_DEBUG/4]=0x550; csd_model=false; csd_starts=csd_writes=cache_phase=csd_owned=0;
	cl_model=cl_render=false;cl_bins=cl_renders=0;
	reg_calls=fail_reg=starts=sleeps=writes=flushes=model_case=0;
	src_owned=dst_owned=scratch_owned=ptes_synced=false;
	memset(tfu_owned,0,sizeof(tfu_owned));tfu_owned_count=0;
	retired=revoke_synced=revoked=false;
	close_during_submit=NULL; open_refs=1;
	time_ns=0;
	on_kmem=track_work; memset(live_works,0,sizeof(live_works));
	worker_wakes=bo_sleeps=room_sleeps=0; fail_kthread=false;
	on_bo_sleep=NULL; on_room_sleep=NULL;
	resv_engine_lock = NULL;
	CHECK(resv_locks == 0 && resv_contexts == 0 && resv_arrays == 0 && resv_objects == 0);
	resv_lock_error = 0; resv_snapshot_fail = resv_wait_fault = false;
	resv_lock_calls = resv_snapshot_calls = resv_fault_at = 0;
	resv_prepares = resv_publications = resv_waits = 0;
	CHECK(bcmv3d_job_init(c)==0);
	resv_engine_lock = &c->job->lock;
	CHECK(bcmv3d_create_bo(d,&a,f)==0);
	CHECK(bcmv3d_create_bo(d,&b,f)==0);
	return (struct drm_v3d_submit_tfu){.icfg=0x001d0001,.iia=a.offset,
	    .iis=64,.ioa=b.offset,.ios=0x00400040,.bo_handles={b.handle,a.handle},
	    .v71={.ioc=0x00400000}};
}
static void
cleanup(struct bcmv3d_device *c,struct drm_file *f,bool poisoned)
{
	struct bcmv3d_job *j=c->job;
	unsigned h;
	if(poisoned) {
		CHECK(j->poisoned && j->src && j->dst);
		CHECK(j->src->cma.base.refs==2 && j->dst->cma.base.refs==2);
		CHECK(controller_masked && drained);
	}
	else {
		CHECK(!src_owned && !dst_owned && !scratch_owned);
		for(h=1;h<16;h++)if(f->handles[h])
			CHECK(bcmv3d_to_bo(f->handles[h])->busy==0);
	}
	for(h=1;h<16;h++)if(f->handles[h])close_handle(f,h);
	if(poisoned) {
		CHECK(gems==2+j->ntfu); /* Private storage and every unique retained BO. */
		reboot_work();
		for(unsigned i=0;i<j->ntfu;i++)
			j->tfu_bos[i]=NULL;
		j->ntfu=0;j->src=j->dst=NULL;
	}
	/* Model a reboot only: production never frees a published engine. */
	j->published=false; bcmv3d_job_fini(c); empty(c);
	CHECK(fence_count == 0 && resv_objects == 0 && resv_locks == 0 && resv_contexts == 0 && resv_arrays == 0);
	resv_engine_lock = NULL;
}
/* The execution model checks IRQ/DMA/PTE ownership, not filtered pixels. */
static void
tfu_compatibility(void)
{
	struct bcmv3d_device c; struct drm_device d; struct drm_file f;
	struct drm_v3d_submit_tfu a, b;
	const unsigned layouts[] = {0,3,4,5,6,7};

	/* No private object can be admitted, even through a model-created handle. */
	for(unsigned private=0;private<2;private++)for(unsigned role=0;role<2;role++) {
		a=setup(&c,&d,&f);
		struct bcmv3d_bo *bo=private?c.job->scratch:c.job->pt;
		uint32_t handle;CHECK(drm_gem_handle_create(&f,&bo->cma.base,&handle)==0);
		a.bo_handles[role]=handle;
		struct drm_gem_object *objects[4]={0};struct bcmv3d_bo *dst=NULL;
		unsigned count=0, before=reg_calls;
		enum bcmv3d_tfu_reject_reason reason;
		int error=bcmv3d_tfu_lookup(&c,&f,&a,objects,&count,&dst,&reason);
		CHECK(error==EINVAL && count==role);
		CHECK(reg_calls==before && starts==0 && tfu_owned_count==0);
		while(count)drm_gem_object_put_unlocked(objects[--count]);
		CHECK(bcmv3d_submit_tfu(&d,&a,&f)==-EINVAL && reg_calls==before);
		cleanup(&c,&f,false);
	}
	/* File ownership and native GEM identity precede conversion or metadata. */
	for(unsigned foreign=0;foreign<2;foreign++) {
		a=setup(&c,&d,&f);struct drm_gem_object *obj=f.handles[a.bo_handles[1]];
		struct drm_device other={0};struct drm_device *saved=obj->dev;
		const struct drm_gem_object_funcs *funcs=obj->funcs;
		if(foreign)obj->funcs=NULL;else obj->dev=&other;
		unsigned before=reg_calls;
		CHECK(bcmv3d_submit_tfu(&d,&a,&f)==-ENXIO && reg_calls==before);
		CHECK(obj->refs==1 && c.job->ntfu==0);
		obj->dev=saved;obj->funcs=funcs;cleanup(&c,&f,false);
	}
	for(unsigned alias=0;alias<4;alias++) {
		a=setup(&c,&d,&f);a.icfg&=~1U;
		if(alias) {
			a.bo_handles[0]=a.bo_handles[1];a.ioa=a.iia;
			if(alias==1)a.bo_handles[1]=0;
			if(alias==3)CHECK(drm_gem_handle_create(&f,f.handles[a.bo_handles[0]],&a.bo_handles[1])==0);
		}
		struct drm_gem_object *objects[4]={0};struct bcmv3d_bo *destination=NULL;
		unsigned unique=0;enum bcmv3d_tfu_reject_reason reason;
		CHECK(bcmv3d_tfu_lookup(&c,&f,&a,objects,&unique,&destination,&reason)==0);
		CHECK(unique==(alias?1U:2U));
		CHECK(destination==bcmv3d_to_bo(f.handles[a.bo_handles[0]]));
		while(unique)drm_gem_object_put_unlocked(objects[--unique]);
		CHECK(run_tfu(&d,&a,&f)==0 && starts==1);
		CHECK(c.job->ntfu==0 && c.job->src==NULL && c.job->dst==NULL);
		for(unsigned i=0;i<4;i++)CHECK(c.job->tfu_bos[i]==NULL);
		cleanup(&c,&f,false);
	}
	/* A missing later inline handle releases only the initialized unique prefix. */
	for(unsigned missing=0;missing<4;missing++) {
		a=setup(&c,&d,&f);
		for(unsigned i=2;i<4;i++) {
			struct drm_v3d_create_bo bo={.size=PAGE_SIZE};
			CHECK(bcmv3d_create_bo(&d,&bo,&f)==0);a.bo_handles[i]=bo.handle;
		}
		a.bo_handles[missing]=99;
		struct drm_gem_object *objects[4]={0};struct bcmv3d_bo *destination=NULL;
		unsigned count=0,before=reg_calls;enum bcmv3d_tfu_reject_reason reason;
		CHECK(bcmv3d_tfu_lookup(&c,&f,&a,objects,&count,&destination,&reason)==ENOENT);
		CHECK(count==missing);
		for(unsigned i=0;i<count;i++)CHECK(objects[i]->refs==2);
		while(count)drm_gem_object_put_unlocked(objects[--count]);
		CHECK(bcmv3d_submit_tfu(&d,&a,&f)==-ENOENT && reg_calls==before);
		cleanup(&c,&f,false);
	}
	/* Distinct storage with a shared reservation is refused, not deduplicated. */
	a=setup(&c,&d,&f);
	struct drm_gem_object *first=f.handles[a.bo_handles[0]],*second=f.handles[a.bo_handles[1]];
	struct dma_resv *saved_resv=second->resv;second->resv=first->resv;
	unsigned registers_before=reg_calls;
	CHECK(bcmv3d_submit_tfu(&d,&a,&f)==-EINVAL && reg_calls==registers_before);
	CHECK(first->refs==1 && second->refs==1 && c.job->ntfu==0);
	second->resv=saved_resv;cleanup(&c,&f,false);
	/* One same-BO mip request for every tiled layout and filtered type. */
	for(unsigned format=1;format<__arraycount(layouts);format++) {
		for(unsigned type=0;type<20;type++) {
			a=setup(&c,&d,&f);a.bo_handles[0]=a.bo_handles[1];a.bo_handles[1]=0;
			a.ioa=a.iia+64;a.iia+=128;
			a.icfg=(layouts[format]<<23)|(type<<16);
			a.iis=layouts[format]>=6?8:0;
			a.v71.ioc=(layouts[format]<<12)|0x11|(layouts[format]>=6?8U<<16:0);
			CHECK(run_tfu(&d,&a,&f)==0);
			cleanup(&c,&f,false);
		}
	}
	/* All admitted raster/tiled input/output combinations, no mip filter. */
	for(unsigned input=0;input<__arraycount(layouts);input++) {
		for(unsigned output=0;output<__arraycount(layouts);output++) {
			a=setup(&c,&d,&f);a.icfg=(layouts[input]<<23)|(29U<<16);
			a.iis=input==0?64:layouts[input]>=6?8:0;
			a.v71.ioc=(layouts[output]<<12)|((output==0?64U:layouts[output]>=6?8U:0U)<<16);
			CHECK(run_tfu(&d,&a,&f)==0);cleanup(&c,&f,false);
		}
	}
	a=setup(&c,&d,&f);
	struct bcmv3d_bo *src=bcmv3d_to_bo(f.handles[a.bo_handles[1]]), *dst=bcmv3d_to_bo(f.handles[a.bo_handles[0]]);
	for(unsigned type=0;type<32;type++) {
		b=a;b.icfg=type<<16;
		bool allowed=type<=20 || type==29 || type==30 || type==31;
		CHECK(bcmv3d_payload(&b,src,dst)==(allowed?0:EINVAL));
		b.v71.ioc=(3U<<12)|0x11;
		CHECK(bcmv3d_payload(&b,src,dst)==(type<20?0:EINVAL));
	}
	for(unsigned field=0;field<18;field++) {
		b=a;
		switch(field) {
		case 0:b.icfg|=2;break;case 1:b.icfg|=1U<<21;break;
		case 2:b.icfg|=1U<<23;break;case 3:b.icfg|=2U<<23;break;
		case 4:b.v71.ioc|=2;break;case 5:b.v71.ioc|=1U<<15;break;
		case 6:b.v71.ioc|=1U<<12;break;case 7:b.v71.ioc|=2U<<12;break;
		case 8:b.ios=0;break;case 9:b.ios=0x00404001;break;
		case 10:b.ios=0x40010040;break;case 11:b.iis=63;break;
		case 12:b.v71.ioc=63U<<16;break;
		case 13:b.v71.ioc|=1;break;
		case 14:b.v71.ioc|=0xf0;break;
		case 15:b.iia=c.job->pt->gpu;break;
		case 16:b.ioa=c.job->scratch->gpu;break;
		case 17:b.iia=src->gpu-1;break;
		}
		unsigned before=reg_calls;
		CHECK(bcmv3d_submit_tfu(&d,&b,&f)==-EINVAL && reg_calls==before);
		CHECK(c.job->ntfu==0 && src->cma.base.refs==1 && dst->cma.base.refs==1);
	}
	/* Dimensions are an explicit Mesa policy, not a 14-bit hardware claim. */
	b=a;b.iis=16384;b.ios=0x40004000;b.v71.ioc=16384U<<16;
	CHECK(bcmv3d_payload(&b,src,dst)==0);
	/* Exclusive-end address math must not wrap at the 32-bit UAPI boundary. */
	vmem_addr_t saved=src->gpu;src->gpu=UINT64_C(0x100000000)-src->cma.dmasize;
	struct drm_gem_object *range[]={&src->cma.base};
	CHECK(bcmv3d_tfu_address(range,1,UINT32_MAX)==src);
	CHECK(bcmv3d_tfu_address(range,1,0)==NULL);src->gpu=saved;
	cleanup(&c,&f,false);
	for(unsigned failure=0;failure<4;failure++) {
		a=setup(&c,&d,&f);uint32_t handles[4]={a.bo_handles[0],a.bo_handles[1]};
		for(unsigned i=2;i<4;i++) {
			struct drm_v3d_create_bo extra={.size=(i+1)*PAGE_SIZE};
			CHECK(bcmv3d_create_bo(&d,&extra,&f)==0);a.bo_handles[i]=handles[i]=extra.handle;
		}
		a.iia=bcmv3d_to_bo(f.handles[handles[2]])->gpu+64;
		const unsigned faults[]={0,1,5,9};model_case=faults[failure];
		int error=run_tfu(&d,&a,&f);
		if(!failure) { CHECK(error==0);cleanup(&c,&f,false);continue; }
		CHECK(error<0 && c.job->poisoned && c.job->ntfu==4);
		struct bcmv3d_bo *retained[4];memcpy(retained,c.job->tfu_bos,sizeof(retained));
		for(unsigned i=0;i<4;i++)CHECK(retained[i]->busy && retained[i]->error==EIO && retained[i]->cma.base.refs==2);
		unsigned before=reg_calls;CHECK(bcmv3d_submit_tfu(&d,&a,&f)==-EIO);
		CHECK(c.job->ntfu==4 && memcmp(retained,c.job->tfu_bos,sizeof(retained))==0 && reg_calls==before);
		/* A later engine cannot replace this TFU retention vector. */
		struct drm_v3d_create_bo fresh={.size=V3D_COPY_SIZE};CHECK(bcmv3d_create_bo(&d,&fresh,&f)==0);
		b=a;b.bo_handles[0]=fresh.handle;b.bo_handles[1]=b.bo_handles[2]=b.bo_handles[3]=0;
		b.iia=b.ioa=fresh.offset;
		CHECK(bcmv3d_submit_tfu(&d,&b,&f)==-EIO);
		CHECK(c.job->ntfu==4 && memcmp(retained,c.job->tfu_bos,sizeof(retained))==0 && reg_calls==before);
		struct drm_v3d_submit_csd csd={.cfg={1U<<16,1U<<16,1U<<16,0,0,(uint32_t)fresh.offset, (uint32_t)fresh.offset+4},
		    .bo_handles=(uintptr_t)&fresh.handle,.bo_handle_count=1};
		CHECK(bcmv3d_submit_csd(&d,&csd,&f)==-EIO);
		CHECK(c.job->ntfu==4 && memcmp(retained,c.job->tfu_bos,sizeof(retained))==0 && reg_calls==before);
		cleanup(&c,&f,true);
	}
	/* A new TFU must leave a prior CSD heap owner untouched after poison. */
	a=setup(&c,&d,&f);csd_model=true;model_case=1;
	uint32_t handles[2]={a.bo_handles[0],a.bo_handles[1]};
	struct drm_v3d_submit_csd csd={.cfg={0x10000,0x10000,0x10000,0x110,1,a.iia|3,a.iia+256},
	    .bo_handles=(uintptr_t)handles,.bo_handle_count=2};
	CHECK(run_csd(&d,&csd,&f)<0 && c.job->poisoned && c.job->nbo==2);
	struct drm_gem_object **retained=c.job->bos;
	struct drm_v3d_create_bo fresh={.size=V3D_COPY_SIZE};CHECK(bcmv3d_create_bo(&d,&fresh,&f)==0);
	b=a;b.bo_handles[0]=fresh.handle;b.bo_handles[1]=0;b.iia=b.ioa=fresh.offset;
	unsigned before=reg_calls;
	CHECK(bcmv3d_submit_tfu(&d,&b,&f)==-EIO && c.job->bos==retained && c.job->nbo==2);
	CHECK(c.job->ntfu==0 && c.job->src==NULL && c.job->dst==NULL && reg_calls==before);
	for(unsigned i=0;i<2;i++)CHECK(retained[i]->refs==2 && bcmv3d_to_bo(retained[i])->busy);
	for(unsigned h=1;h<16;h++)if(f.handles[h])close_handle(&f,h);
	reboot_work();c.job->bos=NULL;c.job->nbo=0;
	c.job->published=false;bcmv3d_job_fini(&c);empty(&c);resv_engine_lock=NULL;

}

/* Each job fence is signalled once, in submission order. */
static uint64_t signalled_seqno;
static unsigned job_signals, failed_signals;
static struct bcmv3d_job *queued_job;
static struct bcmv3d_bo *first_vector[4];
static unsigned first_ntfu, first_reg_calls;
static void
queue_signal(struct dma_fence *fence)
{
	CHECK(fence->seqno == signalled_seqno + 1);
	signalled_seqno = fence->seqno;
	job_signals++;
	if (fence->status < 0 && failed_signals++ == 0) {
		memcpy(first_vector, queued_job->tfu_bos, sizeof(first_vector));
		first_ntfu = queued_job->ntfu;
		first_reg_calls = reg_calls;
	}
}

static void
queue_reset(struct bcmv3d_device *c)
{
	queued_job = c->job;
	signalled_seqno = job_signals = failed_signals = 0;
	on_signal = queue_signal;
}

/* A second source and destination, so that a later job owns other objects. */
static struct drm_v3d_submit_tfu
other_pair(struct drm_device *d, struct drm_file *f,
    const struct drm_v3d_submit_tfu *a)
{
	struct drm_v3d_create_bo source = {.size = V3D_COPY_SIZE};
	struct drm_v3d_create_bo destination = source;
	struct drm_v3d_submit_tfu b = *a;

	CHECK(bcmv3d_create_bo(d, &source, f) == 0);
	CHECK(bcmv3d_create_bo(d, &destination, f) == 0);
	b.iia = source.offset; b.ioa = destination.offset;
	b.bo_handles[0] = destination.handle;
	b.bo_handles[1] = source.handle;
	return b;
}

static int
sleep_runs_worker(kmutex_t *lock, int ticks)
{
	mutex_exit(lock);
	worker_drain();
	mutex_enter(lock);
	return bo_woken ? 0 : EWOULDBLOCK;
}
static int
room_signal(kmutex_t *lock)
{
	return EINTR;
}
static int
room_runs_worker(kmutex_t *lock)
{
	mutex_exit(lock);
	worker_drain();
	mutex_enter(lock);
	return 0;
}

static void
queue_checks(void)
{
	struct bcmv3d_device c;
	struct drm_device d;
	struct drm_file f;
	struct drm_v3d_submit_tfu a, b;
	struct drm_v3d_wait_bo w;
	struct drm_gem_object *src, *dst;

	/* Admission does not wait for the engine or for its own fences. */
	a = setup(&c, &d, &f); queue_reset(&c);
	src = f.handles[a.bo_handles[1]]; dst = f.handles[a.bo_handles[0]];
	CHECK(bcmv3d_submit_tfu(&d, &a, &f) == 0);
	CHECK(bcmv3d_submit_tfu(&d, &a, &f) == 0);
	CHECK(starts == 0 && job_signals == 0 && resv_waits == 0);
	CHECK(c.job->nqueued == 2 && worker_wakes == 2);
	CHECK(bcmv3d_to_bo(src)->busy == 2 && bcmv3d_to_bo(dst)->busy == 2);
	CHECK(src->refs == 3 && dst->refs == 3);
	CHECK(dst->resv->exclusive->status == 0 && dst->resv->exclusive->seqno == 2);
	worker_drain();
	CHECK(starts == 2 && job_signals == 2 && failed_signals == 0);
	CHECK(c.job->nqueued == 0);
	CHECK(bcmv3d_to_bo(src)->busy == 0 && bcmv3d_to_bo(dst)->busy == 0);
	CHECK(src->refs == 1 && dst->refs == 1);
	CHECK(dst->resv->exclusive->status == 1 && dst->resv->exclusive->refs == 2);
	on_signal = NULL; cleanup(&c, &f, false);

	/* Closed handles do not release the objects of a queued job. */
	a = setup(&c, &d, &f); queue_reset(&c);
	CHECK(bcmv3d_submit_tfu(&d, &a, &f) == 0);
	close_handle(&f, a.bo_handles[0]); close_handle(&f, a.bo_handles[1]);
	CHECK(gems == 4);
	open_refs = 0;
	worker_drain();
	CHECK(starts == 1 && job_signals == 1 && gems == 2);
	on_signal = NULL; cleanup(&c, &f, false);

	/* The end of a job wakes WAIT_BO before its time ends. */
	a = setup(&c, &d, &f); queue_reset(&c);
	CHECK(bcmv3d_submit_tfu(&d, &a, &f) == 0);
	w = (struct drm_v3d_wait_bo){.handle = a.bo_handles[0],
	    .timeout_ns = 500000000};
	on_bo_sleep = sleep_runs_worker;
	uint64_t before_wait = time_ns;
	CHECK(bcmv3d_wait_bo(&d, &w, &f) == 0);
	CHECK(bo_sleeps == 1 && time_ns == before_wait);
	on_bo_sleep = NULL; on_signal = NULL; cleanup(&c, &f, false);

	/* A failed job poisons the engine. The jobs after it do not run. */
	a = setup(&c, &d, &f); queue_reset(&c);
	b = other_pair(&d, &f, &a);
	src = f.handles[a.bo_handles[1]]; dst = f.handles[a.bo_handles[0]];
	struct drm_gem_object *later_src = f.handles[b.bo_handles[1]];
	struct drm_gem_object *later_dst = f.handles[b.bo_handles[0]];
	CHECK(bcmv3d_submit_tfu(&d, &a, &f) == 0);
	CHECK(bcmv3d_submit_tfu(&d, &b, &f) == 0);
	CHECK(bcmv3d_submit_tfu(&d, &a, &f) == 0);
	model_case = 1;
	worker_drain();
	CHECK(first_ntfu == 2 && c.job->ntfu == 2 &&
	    memcmp(first_vector, c.job->tfu_bos, sizeof(first_vector)) == 0 &&
	    reg_calls == first_reg_calls);
	CHECK(starts == 1 && job_signals == 3 && failed_signals == 3);
	CHECK(c.job->poisoned && c.job->nqueued == 0);
	CHECK(src->refs == 2 && dst->refs == 2);
	CHECK(bcmv3d_to_bo(src)->busy == 1 && bcmv3d_to_bo(dst)->busy == 1);
	CHECK(bcmv3d_to_bo(src)->error == EIO && bcmv3d_to_bo(dst)->error == EIO);
	CHECK(later_src->refs == 1 && later_dst->refs == 1);
	CHECK(bcmv3d_to_bo(later_src)->busy == 0 && bcmv3d_to_bo(later_dst)->busy == 0);
	CHECK(dst->resv->exclusive->status == -EIO);
	CHECK(later_dst->resv->exclusive->status == -EIO);
	CHECK(bcmv3d_submit_tfu(&d, &b, &f) == -EIO && c.job->nqueued == 0);
	on_signal = NULL; cleanup(&c, &f, true);

	/* A full queue makes the next submission wait, or return on a signal. */
	a = setup(&c, &d, &f); queue_reset(&c);
	dst = f.handles[a.bo_handles[0]];
	on_room_sleep = room_signal;
	for (unsigned i = 0; i < BCMV3D_QUEUE_MAX; i++)
		CHECK(bcmv3d_submit_tfu(&d, &a, &f) == 0);
	CHECK(room_sleeps == 0);
	CHECK(bcmv3d_submit_tfu(&d, &a, &f) == -EINTR);
	CHECK(room_sleeps == 1 && c.job->nqueued == BCMV3D_QUEUE_MAX);
	CHECK(dst->refs == 1 + BCMV3D_QUEUE_MAX);
	on_room_sleep = room_runs_worker;
	CHECK(bcmv3d_submit_tfu(&d, &a, &f) == 0);
	CHECK(room_sleeps == 2 && c.job->nqueued == 1 && starts == BCMV3D_QUEUE_MAX);
	worker_drain();
	CHECK(job_signals == BCMV3D_QUEUE_MAX + 1 && dst->refs == 1);
	on_room_sleep = NULL; on_signal = NULL; cleanup(&c, &f, false);

	/* Without a worker the attachment fails and releases everything. */
	a = setup(&c, &d, &f); cleanup(&c, &f, false);
	fail_kthread = true;
	CHECK(bcmv3d_job_init(&c) == EAGAIN && c.job == NULL && worker_body == NULL);
	CHECK(handler == NULL && core_handler == NULL);
	empty(&c); fail_kthread = false;
}

int
main(void)
{
	struct bcmv3d_device c;
	struct drm_device d;
	struct drm_file f,other={0};
	struct drm_v3d_submit_tfu a,b;
	unsigned count;

	tfu_compatibility();
	queue_checks();
	a=setup(&c,&d,&f);
	CHECK(bcmv3d_submit_tfu(&d,&a,&other)==-ENOENT && starts==0);
	struct drm_v3d_wait_bo w={.handle=a.bo_handles[0]};
	CHECK(bcmv3d_wait_bo(&d,&w,&other)==-ENOENT);
	w.pad=1; CHECK(bcmv3d_wait_bo(&d,&w,&f)==-EINVAL); w.pad=0;
	CHECK(bcmv3d_wait_bo(&d,&w,&f)==0);
	struct bcmv3d_bo *waiting=bcmv3d_to_bo(f.handles[w.handle]);
	waiting->busy=1;
	CHECK(bcmv3d_wait_bo(&d,&w,&f)==-ETIME && bo_sleeps==0);
	w.timeout_ns=3000000;
	/* One sleep for the rest of the time, rounded up by one tick. */
	CHECK(bcmv3d_wait_bo(&d,&w,&f)==-ETIME && bo_sleeps==1 && time_ns==4000000);
	waiting->busy=0;
	b=a; b.bo_handles[2]=0; b.bo_handles[3]=a.bo_handles[1];
	CHECK(bcmv3d_submit_tfu(&d,&b,&f)==-EINVAL && starts==0);
	struct drm_v3d_create_bo small={.size=PAGE_SIZE};
	CHECK(bcmv3d_create_bo(&d,&small,&f)==0);
	b=a; b.bo_handles[0]=small.handle; b.ioa=small.offset+PAGE_SIZE;
	CHECK(bcmv3d_submit_tfu(&d,&b,&f)==-EINVAL && starts==0);
	close_handle(&f,small.handle);
	/* Unsupported fields and initial exclusive-end addresses remain errors. */
	for(unsigned field=0;field<12;field++) {
		b=a;
		switch(field) {
		case 0:b.ica=1;break;case 1:b.iua=1;break;
		case 2:case 3:case 4:case 5:b.coef[field-2]=1;break;
		case 6:b.flags=1;break;case 7:b.extensions=1;break;
		case 8:b.v71.pad=1;break;
		case 9:b.iia=a.iia+V3D_COPY_SIZE;break;
		case 10:b.ioa=a.ioa+V3D_COPY_SIZE;break;
		case 11:b.icfg|=2;break;
		}
		CHECK(run_tfu(&d,&b,&f)<0 && starts==0 && !c.job->poisoned);
	}
	for(unsigned n=0;n<260;n++) {
		CHECK(run_tfu(&d,&a,&f)==0);
		CHECK(!c.job->poisoned && c.job->src==NULL && c.job->dst==NULL);
		CHECK(((uint32_t *)c.job->pt->cma.vaddr)[a.iia>>12]==0);
		CHECK(((uint32_t *)c.job->pt->cma.vaddr)[a.ioa>>12]==0);
	}
	cleanup(&c,&f,false);
	/* Sorting reservations must not exchange TFU source and destination roles. */
	a=setup(&c,&d,&f);
	struct drm_gem_object *source=f.handles[a.bo_handles[1]], *destination=f.handles[a.bo_handles[0]];
	if ((uintptr_t)source->resv < (uintptr_t)destination->resv) {
		struct dma_resv *temporary=source->resv;
		source->resv=destination->resv; destination->resv=temporary;
	}
	struct drm_gem_object *ordered[2]={source,destination};
	struct bcmv3d_resv preflight={0};
	CHECK(bcmv3d_resv_prepare(&preflight,ordered,2,1000,c.job->fence_context)==0);
	CHECK(ordered[0]==destination && ordered[1]==source);
	bcmv3d_resv_unlock(&preflight);
	CHECK(run_tfu(&d,&a,&f)==0);
	cleanup(&c,&f,false);
	a=setup(&c,&d,&f); close_during_submit=&f;

	CHECK(run_tfu(&d,&a,&f)==0 && gems==2);
	cleanup(&c,&f,false);
	a=setup(&c,&d,&f); reg_calls=0;
	CHECK(run_tfu(&d,&a,&f)==0); count=reg_calls;
	cleanup(&c,&f,false);
	for(unsigned n=1;n<=count;n++) {
		a=setup(&c,&d,&f); reg_calls=0; fail_reg=n;
		CHECK(run_tfu(&d,&a,&f)<0 && c.job->poisoned);
		unsigned before=reg_calls;
		CHECK(bcmv3d_submit_tfu(&d,&a,&f)==-EIO && reg_calls==before);
		struct drm_v3d_wait_bo w={.handle=a.bo_handles[0]};
		CHECK(bcmv3d_wait_bo(&d,&w,&f)==-EIO);
		cleanup(&c,&f,true);
	}
	for(unsigned n=1;n<=11;n++) {
		a=setup(&c,&d,&f); model_case=n;
		int error=run_tfu(&d,&a,&f);
		CHECK(n==11?error==0:error<0);
		cleanup(&c,&f,n!=11);
	}
	printf("PASS: %u TFU ownership/failure checks; %u injected register failures\n",checks,count);
	return 0;
}
