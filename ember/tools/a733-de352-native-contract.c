/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/* Origin: EmberBSD, AI-assisted; actual native coordinator fault controls. */
#define main dma_fixture_unused_main
#include "a733-de352-dma-contract.c"
#undef main
#include <stdarg.h>
#include <stddef.h>
#include <time.h>
#include "display-memory-regs.h"

typedef size_t bus_size_t;
typedef unsigned bus_space_handle_t;
typedef void *bus_space_tag_t;
typedef void *device_t;
typedef void *cfdata_t;
typedef int kmutex_t;
struct clk { int value; };
struct sysctllog { int unused; };
struct sysctlnode { void *sysctl_data; size_t sysctl_size; };
struct device_compatible_entry { const char *compat; };
struct fdt_attach_args { int faa_phandle; bus_space_tag_t faa_bst; bus_dma_tag_t faa_dmat; };
#define DEVICE_COMPAT_EOL { .compat = NULL }
#define MUTEX_DEFAULT 0
#define IPL_NONE 0
#define IPL_VM 1
#define CTLFLAG_PRIVATE 0x100
#define mutex_spin_enter mutex_enter
#define mutex_spin_exit mutex_exit
#define ONCE_DECL(n) int n
#define RUN_ONCE(p, fn) do { if (!*(p)) { CHECK((fn)() == 0); *(p) = 1; } } while (0)
#define container_of(p,t,m) ((t *)((char *)(p) - offsetof(t,m)))
#define BUS_SPACE_BARRIER_READ 1
#define BUS_SPACE_BARRIER_WRITE 2
#define CTLTYPE_NODE 1
#define CTLTYPE_INT 2
#define CTLTYPE_STRUCT 6
#define CTL_HW 3
#define CTL_CREATE 4
#define CTL_EOL 5
#define CTLFLAG_READWRITE 1
#define CTLFLAG_READONLY 0
#define SYSCTL_DESCR(x) x
#define SYSCTLFN_ARGS const struct sysctlnode *rnode, const void *newp
#define SYSCTLFN_CALL(x) x, newp
#define CFATTACH_DECL_NEW(n,s,m,a,d,r)
#define be32toh(x) __builtin_bswap32(x)

static uint64_t tick, delay_pause_ns;
static int hz = 100;
static int reads, writes, space_maps, space_unmaps, releases, faults, begins;
static int power_error, power_releases, ccu_release_error, pck_release_error, ccu_faults;
static int reserve_error, memory_error, begin_error, mode_error, prepare_error, start_error;
static bool attempt_begin, claimed, memory_claimed, retained, started, irq_masked, power_claimed;
static bool no_busy, no_finish, no_copy, no_vblank, same_sequence, bad_w1c;
static bool delay_rcq_finish, rcq_finish_pending, suppress_rcq_finish;
static uint64_t lab_finish_delay;
static unsigned rcq_requests, timeout_reads;
static unsigned blocks_loaded;
static int read_fault_region, write_fault, memory_calls, memory_fault_call;
static uint32_t read_fault_reg, run_readback_reg;
static unsigned run_read_fault, run_read_count;
static bool isolation_claimed;
static int isolation_error, isolation_calls, isolation_fault_call;
static unsigned memory_writes, memory_write_fault, memory_readback_fault;
static unsigned memory_change_call, cold_change_call, memory_map_fault;
static unsigned memory_order[4];
static bool cold_test, peer_power_on, cold_flush_clear;
static int peer_power_error;
static unsigned cold_writes, cold_fault_write, cold_readback_write;
static unsigned cold_change_write, cold_flush_masters;
static uint64_t cold_flush_time;
static unsigned cold_global_clear_phase, cold_global_deasserts;
static uint32_t cold_global_bad;
static bool cold_global_pending;
static uint32_t cold_write_regs[64], cold_write_values[64];
static uint64_t sequence;
static unsigned event_polls, event_limit;
static uint32_t corrupt_copy_reg;
static uint32_t de[0x400000/4], iommu[0xe40/4], nsi[0x420/4], clocks[2][7];
static struct clk clock_de0;
static const void *lease_owner;
static uint32_t power_cells[2], iommu_cells[3], nsi_cells[2];
static const char *iommu_status, *nsi_status;
static int cell_override, property_length, translated, bad_base, wrong_compatible;
static unsigned clock_puts;
static void *active_softc;

static void nanouptime(struct timespec *t) { tick+=1000;t->tv_sec=tick/1000000000;t->tv_nsec=tick%1000000000; }
static void
delay(unsigned us)
{
	tick += (uint64_t)us * 1000 + delay_pause_ns;
	delay_pause_ns = 0;
	if (rcq_finish_pending) {
		tick += lab_finish_delay != 0 ? lab_finish_delay : UINT64_C(100000000);
		de[0x8104 / 4] |= 4;
		rcq_finish_pending = false;
	}
}
static int splhigh(void) { CHECK(!irq_masked);irq_masked=true;return 42; }
static uint64_t irq_sleep_ns;
static bool irq_cv_supported;
static unsigned irq_cv_calls, irq_kpauses;
static void
kpause(const char *reason, bool interruptible, int ticks, void *lock)
{
	CHECK(reason != NULL && !interruptible && ticks == 1 && lock == NULL);
	irq_kpauses++;
	tick += irq_sleep_ns;
}
static void splx(int level) { CHECK(level==42&&irq_masked);irq_masked=false; }
static void mutex_init(kmutex_t *m,int kind,int ipl) { (void)kind;(void)ipl;*m=0; }
static void mutex_enter(kmutex_t *m) { CHECK(!*m);*m=1; }
static void mutex_exit(kmutex_t *m) { CHECK(*m);*m=0; }
static bool mutex_owned(kmutex_t *m) { return *m != 0; }
static void *device_private(device_t d) { return d; }
static const char *device_xname(device_t d) { (void)d;return "de3520"; }
static void aprint_naive(const char *s) { (void)s; }
static void aprint_normal(const char *s) { (void)s; }
static int sysctl_lookup(SYSCTLFN_ARGS) { CHECK(rnode->sysctl_size>0);if(newp){CHECK(rnode->sysctl_size==sizeof(u_int));memcpy(rnode->sysctl_data,newp,sizeof(u_int));}return 0; }
static int sysctl_createv(struct sysctllog **l,int f,const struct sysctlnode **p,
    const struct sysctlnode **out,int flags,int type,const char *name,const char *desc,
    int (*fn)(SYSCTLFN_ARGS),int value,void *data,size_t size,...)
{
 static struct sysctlnode n;
 (void)l;(void)f;(void)p;(void)flags;(void)type;(void)name;(void)desc;
 (void)fn;(void)value;(void)data;(void)size;if(out)*out=&n;return 0;
}
static int of_compatible_match(int node,const struct device_compatible_entry *table)
{
 const char *c=node==1?"allwinner,display-engine-v352":node==4?"allwinner,iommu-v20":"allwinner,sunxi-nsi-v2";
 if(wrong_compatible==node)return 0;
 return strcmp(c,table[0].compat)==0;
}
static int fdtbus_get_reg(int node,unsigned index,bus_addr_t *base,bus_size_t *size)
{
 CHECK(index==0);
 *base=node==1?0x05000000:node==4?0x03900000:0x02020000;
 *size=node==1?0x400000:node==4?0x20000:0x10000;
 if(bad_base==node)(*base)++;
 return 0;
}
static const void *fdtbus_get_prop(int node,const char *name,int *len)
{
 if(strcmp(name,"status")==0){const char *s=node==4?iommu_status:nsi_status;*len=s?(int)strlen(s)+1:0;return s;}
 CHECK(node==1);
 if(strcmp(name,"power-domains")==0){*len=8;return power_cells;}
 if(strcmp(name,"iommus")==0){*len=property_length?property_length:12;return iommu_cells;}
 if(strcmp(name,"nsi")==0){*len=8;return nsi_cells;}
 return NULL;
}
static int of_getprop_uint32(int node,const char *name,uint32_t *out)
{ (void)name;*out=cell_override?cell_override:node==4?2:1;return 0; }
static int fdtbus_get_phandle_from_native(uint32_t p) { return (int)p; }
static int fdtbus_get_phandle(int node,const char *name) { CHECK(node==1&&strcmp(name,"output")==0);return 7; }
static struct clk *fdtbus_clock_get_index(int node,unsigned i) { CHECK(node==1&&i==0);return &clock_de0; }
static void clk_put(struct clk *c) { CHECK(c==&clock_de0);clock_puts++; }
static int OF_parent(int node) { return node==1?2:node==2?3:0; }
static int OF_getproplen(int node,const char *name) { (void)name;return translated==node?24:-1; }
static bool of_hasprop(int node,const char *name) { (void)node;(void)name;return false; }
static int bus_space_map(bus_space_tag_t t,bus_addr_t a,bus_size_t n,int flags,bus_space_handle_t *h)
{ (void)t;(void)flags;CHECK((a==0x5000000&&n==0x400000)||(a==0x3910000&&n==0xe40)||(a==0x2020000&&n==0x420));*h=a==0x5000000?1:a==0x3910000?2:3;if(memory_map_fault==*h&&retained)return ENOMEM;space_maps++;return 0; }
static void bus_space_unmap(bus_space_tag_t t,bus_space_handle_t h,bus_size_t n)
{ (void)t;(void)n;CHECK(h>=1&&h<=3);space_unmaps++; }
static int bus_space_peek_4(bus_space_tag_t,bus_space_handle_t,bus_size_t,uint32_t *);
static uint32_t bus_space_read_4(bus_space_tag_t, bus_space_handle_t, bus_size_t);
static int bus_space_poke_4(bus_space_tag_t,bus_space_handle_t,bus_size_t,uint32_t);
static void bus_space_barrier(bus_space_tag_t t,bus_space_handle_t h,bus_size_t off,bus_size_t n,int flags)
{ (void)t;(void)off;CHECK(h>=1&&h<=3&&(n==4||n==12)&&flags>0); }
static int sun60i_a733_pck_display_reserve(int power,const void *owner)
{ CHECK(power==6&&!power_claimed);if(power_error)return power_error;power_claimed=true;lease_owner=owner;return 0; }
static int sun60i_a733_pck_display_release(int power,const void *owner)
{ CHECK(power==6&&power_claimed&&!claimed&&!retained&&owner==lease_owner);power_releases++;if(pck_release_error)return pck_release_error;power_claimed=false;return 0; }
static int sun60i_a733_ccu_display_reserve(struct clk *c,int power,const void *owner)
{ CHECK(c==&clock_de0&&power==6&&!claimed&&power_claimed&&owner==lease_owner);if(reserve_error)return reserve_error;claimed=true;lease_owner=owner;return 0; }
static int sun60i_a733_ccu_display_memory_reserve(struct clk *c,const void *owner)
{ CHECK(c==&clock_de0&&claimed&&owner==lease_owner);if(memory_error)return memory_error;memory_claimed=true;return 0; }
int sun60i_a733_ccu_display_isolation_reserve(struct clk *c,const void *owner)
{ CHECK(c==&clock_de0&&claimed&&memory_claimed&&!retained&&owner==lease_owner);if(isolation_error)return isolation_error;isolation_claimed=true;return 0; }
int sun60i_a733_ccu_display_isolation_state(struct clk *c,const void *owner,uint32_t out[2][A733_DISPLAY_NISOLATION_REGS])
{ CHECK(c==&clock_de0&&isolation_claimed&&retained&&owner==lease_owner);isolation_calls++;if(isolation_calls==isolation_fault_call)return EBUSY;if((unsigned)isolation_calls==memory_change_call)nsi[0x414/4]^=8;if((unsigned)isolation_calls==cold_change_call)de[0x8000/4]=1;memset(out,0,2*A733_DISPLAY_NISOLATION_REGS*sizeof(uint32_t));return 0; }
static int sun60i_a733_ccu_display_begin_peer_access(struct clk *c,const void *owner)
{ CHECK(c==&clock_de0&&isolation_claimed&&retained&&owner==lease_owner);if(peer_power_error)return peer_power_error;peer_power_on=true;return 0; }
static int sun60i_a733_ccu_display_release(struct clk *c,const void *owner)
{ CHECK(c==&clock_de0&&claimed&&!retained&&owner==lease_owner);releases++;if(ccu_release_error)return ccu_release_error;claimed=memory_claimed=isolation_claimed=false;return 0; }
static int sun60i_a733_ccu_display_memory_state(struct clk *c,const void *owner,uint32_t out[2][7])
{ CHECK(c==&clock_de0&&claimed&&memory_claimed&&owner==lease_owner);memory_calls++;if(memory_calls==memory_fault_call)return EIO;memcpy(out,clocks,sizeof(clocks));return 0; }
static int sun60i_a733_ccu_display_begin_de0(struct clk *c,const void *owner,bool *attempted)
{ CHECK(c==&clock_de0&&claimed&&memory_claimed&&owner==lease_owner);begins++;*attempted=attempt_begin;retained=attempt_begin;return begin_error; }
static int sun60i_a733_ccu_display_ready(struct clk *c,const void *owner)
{ CHECK(c==&clock_de0&&claimed&&retained&&owner==lease_owner);return 0; }
static int sun60i_a733_ccu_display_fault(struct clk *c,const void *owner,int error)
{ CHECK(c==&clock_de0&&owner==lease_owner&&claimed&&retained&&error);ccu_faults++;return error; }
#include "sun60i_a733_output.h"
#include "sun60i_a733_hdmi_phy.h"
static struct sun60i_a733_output_mode mode={27000000,720,736,798,858,480,489,495,525,false,false};
int sun60i_a733_output_get_mode(int node,const void *owner,struct sun60i_a733_output_mode *out)
{ CHECK(node==7&&owner==lease_owner&&retained);if(mode_error)return mode_error;*out=mode;return 0; }
int sun60i_a733_output_prepare(int node,const void *owner,const struct sun60i_a733_output_mode *m)
{ CHECK(node==7&&owner==lease_owner&&retained&&m->hdisplay==720);return prepare_error; }
int sun60i_a733_output_start(int node,const void *owner)
{ CHECK(node==7&&owner==lease_owner&&retained&&(de[0x8100/4]&1));if(start_error)return start_error;started=true;if(!no_busy)de[0x8104/4]|=0x10;return 0; }
static int stop_error;
static unsigned stop_calls;
int sun60i_a733_output_stop(int node,const void *owner)
{ CHECK(node==7&&owner==lease_owner&&retained&&started);CHECK(de[0x1c1000/4]==0&&de[0x281000/4]==0x001);stop_calls++;if(stop_error)return stop_error;started=false;return 0; }
struct vblank_sample {
	uint64_t sequence;
	uint64_t pause_on_delay_ns;
	int error;
};
static const struct vblank_sample *vblank_script;
static size_t vblank_samples, vblank_index;
static uint64_t baseline_pause_ns, next_observation_pause_ns;

int sun60i_a733_output_observed_vblank(int node,const void *owner,uint64_t *out)
{
	CHECK(node == 7 && owner == lease_owner && retained && started);
	if (vblank_script != NULL) {
		CHECK(vblank_index < vblank_samples);
		const struct vblank_sample *sample = &vblank_script[vblank_index++];
		delay_pause_ns = sample->pause_on_delay_ns;
		if (vblank_index == 1)
			tick += baseline_pause_ns;
		else if (vblank_index == 2)
			tick += next_observation_pause_ns;
		*out = sample->sequence;
		return sample->error;
	}
	event_polls++;
	*out = sequence;
	if (no_vblank || event_polls % 2 ||
	    (event_limit && sequence >= event_limit))
		return ENOENT;
	if (!same_sequence)
		sequence++;
	*out = sequence;
	return 0;
}
static const uint64_t *irq_script;
static size_t irq_samples, irq_index;
static uint64_t irq_sample_pause_ns;
static void (*test_irq)(uint64_t);

int
sun60i_a733_output_sample_vblank_irq(int node, const void *owner, uint64_t *out)
{
	CHECK(node == 7 && owner == lease_owner && retained && started);
	if (irq_script == NULL)
		return EOPNOTSUPP;
	CHECK(irq_index < irq_samples);
	*out = irq_script[irq_index++];
	if (test_irq != NULL)
		test_irq(*out);
	if (irq_index == 1)
		tick += irq_sample_pause_ns;
	return 0;
}
static uint64_t blank_line_sequence;
static uint32_t blank_lines[2] = {3, 4};
static unsigned blank_line_calls;
static int blank_line_error;
int
sun60i_a733_output_sample_blank_line(int node, const void *owner,
    uint64_t irq, uint32_t *out)
{
 CHECK(node == 7 && owner == lease_owner && retained && started);
 if (blank_line_sequence != 0 && irq != blank_line_sequence)
  return ENOENT;
 if (blank_line_error != 0)
  return blank_line_error;
 *out = blank_lines[blank_line_calls++ % 2];
 return 0;
}
static struct sun60i_a733_tv0_phase post_phases[2];
static unsigned post_calls;
int
sun60i_a733_output_sample_tv0_phase(int node, const void *owner,
    uint64_t irq, struct sun60i_a733_tv0_phase *phase)
{
 CHECK(node == 7 && owner == lease_owner && retained && started);
 CHECK(irq > 0);
 *phase = post_phases[post_calls++ % 2];
 return 0;
}
int sun60i_a733_output_fault(int node,const void *owner,int error)
{ CHECK(node==7&&owner==lease_owner&&retained&&error);faults++;return error; }
int
sun60i_a733_output_cached_trace(int node, struct sun60i_a733_output_trace *out)
{
	CHECK(node == 7);
	memset(out, 0, sizeof(*out));
	return 0;
}
int
sun60i_a733_output_cached_observe_trace(int node,
    struct sun60i_a733_output_observe_trace *out)
{
	CHECK(node == 7);
	memset(out, 0, sizeof(*out));
	return 0;
}
int
sun60i_a733_output_cached_phy_trace(int node,
    struct sun60i_a733_hdmi_phy_trace *out)
{
	CHECK(node == 7);
	memset(out, 0, sizeof(*out));
	return 0;
}
int
sun60i_a733_output_cached_tv0_trace(int node,
    struct sun60i_a733_output_tv0_trace *out)
{
	CHECK(node == 7);
	*out = (struct sun60i_a733_output_tv0_trace) {
		.raw_sequence = sequence, .underflow_events = 3,
		.valid = 0x48, .irq_mode = 1, .gint0 = 0x40000000,
		.debug = 0x40000000, .underflow_pending = 1,
	};
	return 0;
}
int
sun60i_a733_output_wait_vblank_irq(int node, const void *owner, uint64_t target,
    uint64_t deadline_ns, uint64_t *out)
{
	CHECK(node == 7 && owner == lease_owner && retained && started);
	CHECK(target > 0 && deadline_ns > tick && out != NULL);
	if (!irq_cv_supported)
		return EOPNOTSUPP;
	irq_cv_calls++;
	do {
		tick += irq_sleep_ns;
		CHECK(sun60i_a733_output_sample_vblank_irq(node, owner, out) == 0);
	} while (*out < target && tick < deadline_ns);
	return 0;
}
static unsigned vblank_binds;
static int vblank_bind_error;
static sun60i_a733_output_irq_fn bound_fn;
static void *bound_arg;
int sun60i_a733_output_detect(int node, const void *owner, bool *out)
{ (void)node; (void)owner; *out = true; return 0; }

int
sun60i_a733_output_set_vblank_handler(int node, const void *owner,
    sun60i_a733_output_irq_fn fn, void *arg)
{
	CHECK(node == 7 && owner == lease_owner && retained && started);
	vblank_binds++;
	if (vblank_bind_error == 0) {
		bound_fn = fn;
		bound_arg = arg;
	}
	return vblank_bind_error;
}
static void
vblank_consumer(void *arg, uint64_t sequence)
{
	(void)arg;
	(void)sequence;
}
static unsigned output_samples;
static int output_sample_error;
int
sun60i_a733_output_sample(int node, const void *owner,
    struct sun60i_a733_output_sample *out)
{
	CHECK(node == 7 && owner == lease_owner && retained && faults == 0);
	output_samples++;
	memset(out, 0, sizeof(*out));
	out->version = 1;
	out->valid = 0xff;
	out->words[6] = 10;
	out->words[7] = 74;
	return output_sample_error;
}
#include "sun60i_a733_de352_scanout.h"
#define PRI_NONE 0
#define KTHREAD_MPSAFE 1
#define PRI_SOFTCLOCK 1
#define WQ_MPSAFE 1
struct work { int unused; };
struct workqueue { int unused; };
static int
workqueue_create(struct workqueue **queue, const char *name,
    void (*fn)(struct work *, void *), void *sc, int pri, int ipl, int flags)
{
	static struct workqueue singleton;

	(void)name; (void)fn; (void)sc; (void)pri; (void)ipl; (void)flags;
	*queue = &singleton;
	return 0;
}
static void
workqueue_enqueue(struct workqueue *queue, struct work *work, void *cpu)
{
	(void)queue; (void)work; (void)cpu;
}
#include "sun60i_a733_de352_fdt.c"

static bool log_reads;
static uint32_t read_log[8];
static unsigned read_count;
static int bus_space_peek_4(bus_space_tag_t tag,bus_space_handle_t h,bus_size_t off,uint32_t *out)
{
 if(log_reads&&h==1){
  if(read_count<__arraycount(read_log))read_log[read_count]=(uint32_t)off;
  read_count++;
 }
 (void)tag;reads++;CHECK((off&3)==0);
 if (h == 1 &&
     ((struct sun60i_de352_softc *)active_softc)->update_trace.timeout.attempted) {
  CHECK(faults == 0);
  timeout_reads++;
 }
 if ((int)h == 1 && ((struct sun60i_de352_softc *)active_softc)->step == 7 &&
     off == 0x8050 && ++run_read_count == run_read_fault)
  return EIO;
 if((int)h==read_fault_region&&off==read_fault_reg)return EIO;
 if(h==1){
  CHECK(retained&&off<sizeof(de));*out=de[off/4];
  if(test_irq!=NULL&&off==0x8104&&(blank_line_calls%2)==1)
   *out&=~(uint32_t)0x10;
 }
 else if(h==2){CHECK(memory_claimed&&off<sizeof(iommu));
  if(cold_test&&off>=0x400&&off<0x800)CHECK(peer_power_on);
  if(cold_test&&off==0x30&&cold_global_pending){
   const struct sun60i_de352_softc *sc=active_softc;
   if((cold_global_clear_phase==2&&sc->cold_trace.phase==CT_STEP_CAPTURE)||
      (cold_global_clear_phase==3&&sc->cold_trace.phase==CT_BEFORE)||
      (cold_global_clear_phase==5&&sc->cold_trace.phase==CT_STEP_CAPTURE&&sc->cold_trace.capture_words>CI_COUNT))iommu[off/4]=0;
   if(cold_global_clear_phase==4&&sc->cold_trace.phase==CT_STEP_CAPTURE)iommu[off/4]=3;
  }
  *out=iommu[off/4];}
 else {CHECK(h==3&&memory_claimed&&off<sizeof(nsi));*out=nsi[off/4];}
 return 0;
}
static uint32_t
bus_space_read_4(bus_space_tag_t tag, bus_space_handle_t handle, bus_size_t off)
{
	uint32_t value;

	CHECK(bus_space_peek_4(tag, handle, off, &value) == 0);
	return value;
}
static int bus_space_poke_4(bus_space_tag_t tag,bus_space_handle_t h,bus_size_t off,uint32_t value)
{
 struct sun60i_de352_softc *sc=active_softc;
 struct sun60i_a733_de352_dma *dma=sc->pending.dma?sc->pending.dma:sc->dma;
 (void)tag;
 if(cold_test&&h==2){
  CHECK(retained&&claimed&&memory_claimed&&isolation_claimed&&peer_power_on);
  CHECK(sc->dma==NULL&&de[0x8004/4]==0&&(de[0x8000/4]&1)==0);
  CHECK(sc->guard&&sc->guard->published&&sc->guard->directory.map->prewrites==1);
  CHECK(off!=0x84&&off!=0x1c);
  CHECK(cold_writes<__arraycount(cold_write_regs));
  if(off==0x30&&value==3){cold_flush_time=tick;cold_global_pending=true;}
  if(off==0x30&&value==0){
   CHECK(cold_global_pending&&cold_flush_masters==0x3f&&tick-cold_flush_time>=10000);
   cold_global_deasserts++;cold_global_pending=false;
  }
  if(off>=0x400&&(off-0x400)%0x200==0x18)cold_flush_masters|=1U<<((off-0x400)/0x200);
  if(off==0x14){CHECK(value==1&&cold_flush_masters==0x3f&&iommu[0x30/4]==0);CHECK(tick-cold_flush_time>=10000);}
  cold_write_regs[cold_writes]=(uint32_t)off;cold_write_values[cold_writes]=value;cold_writes++;
  if(cold_writes==cold_fault_write)return EIO;
  bool mic_flush=off>=0x400&&(off-0x400)%0x200==0x18;
  if(cold_writes!=cold_readback_write){
   iommu[off/4]=cold_flush_clear&&mic_flush?0:value;
   if(off==0x30&&value==3){
    if(cold_global_clear_phase==1||cold_global_clear_phase==4)iommu[off/4]=0;
    if(cold_global_bad)iommu[off/4]=cold_global_bad;
   }
  }else if(mic_flush)iommu[off/4]=2; /* Invalid readback, not a permitted self-clear. */
  else if(off==0x30&&value==3)iommu[off/4]=4; /* Zero is an observed request state. */
  if(cold_writes==cold_change_write)iommu[0x88/4]=1;
  return 0;
 }
 if(h==2||h==3){
  CHECK(retained&&claimed&&memory_claimed&&isolation_claimed&&sc->dma==NULL&&de[0x8004/4]==0&&(de[0x8000/4]&1)==0);
  CHECK(iommu[0]==0x16&&iommu[0x14/4]==1&&iommu[0x838/4]==0);
  CHECK((h==2&&(off==0x804||off==0x10))||(h==3&&(off==0x410||off==0x418)));
  CHECK(memory_writes<4);memory_order[memory_writes]=(h<<16)|(unsigned)off;memory_writes++;
  if(memory_writes==memory_write_fault)return EIO;
  if(memory_writes!=memory_readback_fault)(h==2?iommu:nsi)[off/4]=value;
  return 0;
 }
 CHECK(h==1&&retained&&off<sizeof(de));writes++;
 if(off>=0x8114&&off<=0x811c)CHECK(dma&&dma->published&&dma->synchronized&&syncs>=2);
 if((int)off==write_fault)return EIO;
 if(off==0x8104){if(!bad_w1c)de[off/4]&=~(value&0xd);return 0;}
 if(off==0x8110){
  rcq_requests++;
  CHECK(irq_masked&&started&&dma->published&&(de[0x8104/4]&0x10)&&value==1);
  CHECK(de[0x8114/4]==dma->queue.address&&de[0x8118/4]==0&&de[0x811c/4]==224);
  de[off/4]=0;
  if(no_finish)return 0;
  blocks_loaded=0;
  if(!no_copy)for(unsigned i=0;i<de[0x811c/4]/16;i++){
   uint8_t *d=(uint8_t *)dma->queue.cpu+i*16;
   uint32_t src=get32(d),n=get32(d+4)&0xffffff,dst=get32(d+12);
   CHECK(src%32==0&&get32(d+8)<=1);
   CHECK(src>=dma->queue.address&&src+n<=dma->queue.address+dma->queue.bytes&&dst+n<=sizeof(de));
   /* The hardware skips a block without the dirty flag. */
   if(get32(d+8)==0)continue;
   blocks_loaded++;
   for(unsigned j=0;j<n;j+=4)de[(dst+j)/4]=get32((uint8_t *)dma->queue.cpu+(src-dma->queue.address)+j);
  }
  if(corrupt_copy_reg)de[corrupt_copy_reg/4]^=1;
  if(delay_rcq_finish)rcq_finish_pending=true;
  else if(!suppress_rcq_finish)de[0x8104/4]|=4;
  return 0;
 }
 if (sc->step == 7 && off == run_readback_reg)
  value ^= 1;
 de[off/4]=value;return 0;
}
static void init(struct sun60i_de352_softc *sc)
{
 reset();de352_provider=NULL;memset(sc,0,sizeof(*sc));memset(de,0,sizeof(de));memset(iommu,0,sizeof(iommu));memset(nsi,0,sizeof(nsi));
 tick=0;reads=writes=space_maps=space_unmaps=releases=faults=begins=0;
 power_error=power_releases=ccu_release_error=pck_release_error=ccu_faults=0;
 reserve_error=memory_error=begin_error=mode_error=prepare_error=start_error=0;
 attempt_begin=true;claimed=memory_claimed=retained=started=irq_masked=power_claimed=false;lease_owner=NULL;
 isolation_claimed=false;isolation_error=isolation_calls=isolation_fault_call=0;
 cold_flush_masters=0;cold_flush_time=0;
 cold_global_clear_phase=cold_global_deasserts=cold_global_bad=0;cold_global_pending=false;
 cold_test=peer_power_on=cold_flush_clear=false;peer_power_error=0;cold_writes=cold_fault_write=cold_readback_write=cold_change_write=0;
 memory_writes=memory_write_fault=memory_readback_fault=memory_change_call=cold_change_call=memory_map_fault=0;memset(memory_order,0,sizeof(memory_order));
 no_busy=no_finish=no_copy=no_vblank=same_sequence=bad_w1c=false;
 delay_rcq_finish=rcq_finish_pending=suppress_rcq_finish=false;rcq_requests=timeout_reads=0;
 output_samples=0;output_sample_error=0;
 run_readback_reg=run_read_fault=run_read_count=0;
 read_fault_region=write_fault=memory_calls=memory_fault_call=0;read_fault_reg=0;sequence=0;event_polls=event_limit=corrupt_copy_reg=0;
 cell_override=property_length=translated=bad_base=wrong_compatible=0;clock_puts=0;
 iommu_status=nsi_status="disabled";
 power_cells[0]=be32toh(6);power_cells[1]=be32toh(1);
 iommu_cells[0]=be32toh(4);iommu_cells[1]=be32toh(8);iommu_cells[2]=be32toh(1);
 nsi_cells[0]=be32toh(5);nsi_cells[1]=be32toh(2);
 uint32_t c[7]={0x10007,0x10001,0x81000000,0x802,0x02000200,0x02000000,0xc3000000};
 memcpy(clocks[0],c,sizeof(c));memcpy(clocks[1],c,sizeof(c));
 iommu[0]=0x16;iommu[0x10/4]=4;iommu[0x14/4]=1;iommu[0x804/4]=1;nsi[0x418/4]=1;
 sc->valid=true;sc->phandle=1;sc->power_phandle=6;sc->output_phandle=7;sc->de0=&clock_de0;sc->dmat=(void *)(uintptr_t)2;active_softc=sc;
}
static void reboot_fixture(struct sun60i_de352_softc *sc)
{
 if(sc->guard){sc->guard->published=false;CHECK(sun60i_a733_de352_guard_destroy(sc->guard)==0);sc->guard=NULL;}

 /* The fixture models a reset after asserting retention. Production cannot do this. */
 struct de352_frame *frames[]={&sc->active,&sc->pending};
 for(unsigned i=0;i<2;i++)if(frames[i]->dma){frames[i]->dma->published=false;de352_frame_drop(frames[i],false);memset(frames[i],0,sizeof(*frames[i]));}
 if(sc->dma){sc->dma->published=false;CHECK(sun60i_a733_de352_dma_destroy(sc->dma)==0);sc->dma=NULL;}
 reset();
}
struct frame_fixture {
 struct dma_map map;
 unsigned held, retains, drops;
 int error;
 bool reenter;
};
static int frame_retain(void *arg)
{
 struct frame_fixture *f=arg;struct sun60i_de352_softc *sc=active_softc;
 CHECK(!mutex_owned(&sc->lock));f->retains++;
 if(f->reenter){
  struct sun60i_a733_de352_state state;
  struct sun60i_a733_de352_completion result;
  struct sun60i_a733_de352_frame frame={sc->dma->tag,&f->map,2880*480,
   720,480,2880,{0},f,frame_retain,sc->active.info.release};
  CHECK(sun60i_a733_de352_get_state(1,&state)==0);
  CHECK(sun60i_a733_de352_release(&sc->client)==EBUSY);
  CHECK(sun60i_a733_de352_submit(&sc->client,&frame,&result)==EBUSY);
 }
 if(f->error)return f->error;
 f->held++;return 0;
}
static void frame_release(void *arg)
{
 struct frame_fixture *f=arg;struct sun60i_de352_softc *sc=active_softc;
 CHECK(!mutex_owned(&sc->lock)&&f->held>0);f->held--;f->drops++;
}
static struct sun60i_a733_de352_frame frame_input(struct frame_fixture *f,
    bus_dma_tag_t tag, uint64_t address)
{
 memset(f,0,sizeof(*f));f->map.dm_nsegs=1;f->map.dm_mapsize=2880*480;
 f->map.dm_segs[0]=(bus_dma_segment_t){address,2880*480};
 return (struct sun60i_a733_de352_frame){tag,&f->map,2880*480,
  720,480,2880,{0},f,frame_retain,frame_release};
}
static void
replacement_wait_checks(void)
{
	const struct wait_case {
		struct vblank_sample samples[5];
		size_t length;
		int expected;
		uint64_t completion;
	} cases[] = {
		/* Polling advances one event at a time. */
		{{{9, 0, 0}, {9, 0, ENOENT}, {10, 0, 0}, {11, 0, 0}},
		    4, 0, 11},
		/* A worker observes several validated IRQs in a single sample. */
		{{{11, 0, ENOENT}, {14, 0, 0}}, 2, 0, 14},
		/* With no events, a worker delayed past expiry times out. */
		{{{11, 0, 0}, {11, DE352_TIMEOUT_NS, ENOENT},
		    {11, 0, ENOENT}}, 3, ETIMEDOUT, 0},
		/* The delayed worker still reads the accumulated IRQ count. */
		{{{11, 0, 0}, {11, DE352_TIMEOUT_NS, ENOENT}, {13, 0, 0}},
		    3, 0, 13},
		/* IRQs already present at the post-RCQ baseline do not retire. */
		{{{12, 0, 0}, {13, DE352_TIMEOUT_NS, 0}, {13, 0, ENOENT}},
		    3, ETIMEDOUT, 0},
		/* An unvalidated advance cannot contribute retirement credit. */
		{{{9, 0, 0}, {11, 0, ENOENT}, {12, 0, 0}, {13, 0, 0}},
		    4, 0, 13},
		{{{9, 0, ENOENT}, {9, 0, 0}}, 2, EPROTO, 0},
		{{{9, 0, ENOENT}, {0, 0, EIO}}, 2, EIO, 0},
		/* Slow baseline admission cannot spend the retirement window. */
		{{{20, 0, ENOENT}, {20, 0, ENOENT}, {21, 0, 0},
		    {22, 0, 0}}, 4, 0, 22},
	};
	for (size_t i = 0; i < __arraycount(cases); i++) {
		struct sun60i_de352_softc sc;
		struct sun60i_a733_de352_completion done = {0};
		init(&sc);
		CHECK(de352_run(&sc) == 0);
		sc.vblank = 8;
		vblank_script = cases[i].samples;
		vblank_samples = cases[i].length;
		vblank_index = 0;
		baseline_pause_ns = i == __arraycount(cases) - 1 ?
		    DE352_TIMEOUT_NS + 1000 : 0;
		CHECK(de352_replacement_vblank(&sc, &done) == cases[i].expected);
		CHECK(done.observed_sequence == cases[i].completion);
		CHECK(vblank_index == vblank_samples);
		CHECK(sc.update_trace.wait_samples == vblank_samples);
		CHECK(sc.update_trace.wait_phase == UW_WAIT);
		if (i == 2) {
			CHECK(sc.update_trace.wait_enoent == 2);
			CHECK(sc.update_trace.baseline == 11);
			CHECK(sc.update_trace.last_sequence == 11);
			CHECK(sc.update_trace.last_validated == 11);
		}
		if (i == 5) {
			CHECK(sc.update_trace.wait_enoent == 1);
			CHECK(sc.update_trace.baseline == 11);
			CHECK(sc.update_trace.last_sequence == 13);
			CHECK(sc.update_trace.last_validated == 13);
		}
		vblank_script = NULL;
		baseline_pause_ns = 0;
		reboot_fixture(&sc);
	}
}

static void
replacement_irq_checks(void)
{
	const struct irq_case {
		uint64_t count[5];
		struct vblank_sample samples[3];
		size_t irq_count, observation_count;
		uint64_t sleep_ns, completion;
		int expected;
	} cases[] = {
		/* Two separate IRQs trigger only one full post-baseline check. */
		{{40, 41, 42}, {{40, 0, ENOENT}, {42, 0, 0}}, 3, 2,
		    1000000, 42, 0},
		/* A worker rescheduled after deadline still samples both IRQs. */
		{{40, 42}, {{40, 0, ENOENT}, {42, 0, 0}}, 2, 2,
		    DE352_TIMEOUT_NS + 1000, 42, 0},
		/* One IRQ at expiry does not authorize DMA retirement. */
		{{40, 41, 41}, {{40, 0, ENOENT}, {41, 0, ENOENT}}, 3, 2,
		    DE352_TIMEOUT_NS + 1000, 0, ETIMEDOUT},
		/* Untested progress is discarded after the health check. */
		{{40, 42, 43, 44}, {{40, 0, 0}, {42, 0, ENOENT}, {44, 0, 0}},
		    4, 3, 1000000, 44, 0},
		/* A health error wins over the raw IRQ count. */
		{{42}, {{40, 0, ENOENT}, {0, 0, EIO}}, 1, 2,
		    1000000, 0, EIO},
		/* Two IRQs arrive after the sample but before the deadline check. */
		{{40, 42}, {{40, 0, ENOENT}, {42, 0, 0}}, 2, 2, 0, 42, 0},
	};
	for (unsigned use_cv = 0; use_cv < 2; use_cv++) {
		irq_cv_supported = use_cv != 0;
		irq_cv_calls = irq_kpauses = 0;
		for (size_t i = 0; i < __arraycount(cases); i++) {
			struct sun60i_de352_softc sc;
			struct sun60i_a733_de352_completion done = {0};
			const struct irq_case *test = &cases[i];

			init(&sc);
			CHECK(de352_run(&sc) == 0);
			vblank_script = test->samples;
			vblank_samples = test->observation_count;
			vblank_index = 0;
			irq_script = test->count;
			irq_samples = test->irq_count;
			irq_index = 0;
			irq_sleep_ns = test->sleep_ns;
			irq_sample_pause_ns = i == __arraycount(cases) - 1 ?
			    DE352_TIMEOUT_NS + 1000 : 0;
			CHECK(de352_replacement_vblank(&sc, &done) == test->expected);
			CHECK(vblank_index == vblank_samples && irq_index == irq_samples);
			CHECK(done.observed_sequence == test->completion);
			if (test->expected == ETIMEDOUT) {
				CHECK(sc.update_trace.last_sequence == 41);
				CHECK(sc.update_trace.wait_samples == 2);
			}
			vblank_script = NULL;
			irq_script = NULL;
			irq_sample_pause_ns = 0;
			reboot_fixture(&sc);
		}
		CHECK(use_cv == 0 ? irq_kpauses != 0 && irq_cv_calls == 0 :
		    irq_cv_calls != 0 && irq_kpauses == 0);
	}
	irq_cv_supported = false;
}

static void
replacement_extra_checks(void)
{
	struct sun60i_a733_output_mode bound = mode;

	bound.htotal = bound.vtotal = UINT32_MAX;
	CHECK(de352_replacement_extra(&bound) == 0);
	bound = mode;
	bound.pixel_clock_hz = 1;
	CHECK(de352_replacement_extra(&bound) == 50000000);
	bound.pixel_clock_hz = 0;
	CHECK(de352_replacement_extra(&bound) == 0);

	const struct extra_case {
		uint64_t raw[4];
		struct vblank_sample observed[3];
		size_t nr, nv;
		uint64_t sleep_ns;
		int expected;
	} cases[] = {
		/* Zero progress never enters the extra window. */
		{{40, 40}, {{40, 0, ENOENT}}, 2, 1, 1, ETIMEDOUT},
		/* Final raw +1 and full +1, followed by +2 inside the cap. */
		{{41, 41, 42}, {{40, 0, ENOENT}, {41, 0, 0}, {42, 0, 0}},
		    3, 3, 1000000, 0},
		/* Full validation can observe an IRQ after the final raw sample. */
		{{41, 41}, {{40, 0, ENOENT}, {42, 0, 0}},
		    2, 2, 1, 0},
		/* An unvalidated advance cannot restart or extend the window. */
		{{41, 41, 42},
		    {{40, 0, ENOENT}, {41, 0, 0}, {42, 0, ENOENT}},
		    3, 3, 1000000, ETIMEDOUT},
		/* A final raw read still validates two advances after expiry. */
		{{41, 41, 41, 42},
		    {{40, 0, ENOENT}, {41, 0, 0}, {42, 0, 0}},
		    4, 3, 27000000, 0},
		/* A delayed ordinary final +2 still uses the original proof. */
		{{41, 42}, {{40, 0, ENOENT}, {42, 0, 0}},
		    2, 2, 1, 0},
		/* A full +2 begun before cutoff finishes at the hardware time. */
		{{1592, 1592}, {{1591, 0, ENOENT}, {1593, 0, 0}},
		    2, 2, 1, 0},
		/* Raw +1 first checked beyond the cap cannot trigger validation. */
		{{41, 41}, {{40, 0, ENOENT}},
		    2, 1, 1, ETIMEDOUT},
		/* Regressions retain even when the sampled raw count advances. */
		{{41, 41}, {{40, 0, ENOENT}, {39, 0, 0}},
		    2, 2, 1, EPROTO},
		/* A baseline close to wrap cannot admit an impossible +2. */
		{{UINT64_MAX, UINT64_MAX},
		    {{UINT64_MAX-1, 0, ENOENT}}, 2, 1, 1, ETIMEDOUT},
	};
	for (unsigned use_cv = 0; use_cv < 2; use_cv++) {
		for (size_t i = 0; i < __arraycount(cases); i++) {
			const struct extra_case *test = &cases[i];
			struct sun60i_a733_de352_completion done = {0};
			struct sun60i_de352_softc sc;

			init(&sc);
			CHECK(de352_run(&sc) == 0);
			CHECK(de352_replacement_extra(&sc.mode) == 26683334);
			irq_cv_supported = use_cv != 0;
			irq_script = test->raw;
			irq_samples = test->nr;
			irq_index = 0;
			/* Only the test's last pause occurs in the extra window. */
			irq_sleep_ns = test->sleep_ns;
			irq_sample_pause_ns = DE352_TIMEOUT_NS;
			next_observation_pause_ns = i == 5 ? 27000000 : 0;
			if (i == 6) {
				sc.mode.htotal = 1688;
				sc.mode.vtotal = 1066;
				sc.mode.pixel_clock_hz = 108000000;
				CHECK(de352_replacement_extra(&sc.mode) == 26661186);
				irq_sample_pause_ns = 107609692;
				next_observation_pause_ns = 21471808;
			}
			if (i == 7)
				irq_sample_pause_ns = 129085500;
			vblank_script = test->observed;
			vblank_samples = test->nv;
			vblank_index = 0;
			CHECK(de352_replacement_vblank(&sc, &done) ==
			    test->expected);
			if (i == 6) {
				CHECK(sc.update_trace.elapsed_ns == 129085500);
				CHECK(sc.update_trace.wait_samples == 2 &&
				    sc.update_trace.last_validated == 1593);
				CHECK(!sc.update_trace.tv0_timeout.attempted);
			}
			CHECK(irq_index == irq_samples &&
			    vblank_index == vblank_samples);
			CHECK(done.observed_sequence ==
			    (i == 6 ? 1593u : test->expected == 0 ? 42u : 0u));
			irq_script = NULL;
			irq_sample_pause_ns = 0;
			irq_cv_supported = false;
			vblank_script = NULL;
			next_observation_pause_ns = 0;
			reboot_fixture(&sc);
		}
	}
	/* A late full +1 in the polling path cannot extend its deadline. */
	const struct vblank_sample polled[] = {
		{40, 0, ENOENT}, {40, DE352_TIMEOUT_NS, ENOENT},
		{41, 0, 0},
	};
	struct sun60i_a733_de352_completion done = {0};
	struct sun60i_de352_softc sc;

	init(&sc);
	CHECK(de352_run(&sc) == 0);
	vblank_script = polled;
	vblank_samples = __arraycount(polled);
	vblank_index = 0;
	CHECK(de352_replacement_vblank(&sc, &done) == ETIMEDOUT);
	CHECK(done.observed_sequence == 0 && vblank_index == vblank_samples);
	vblank_script = NULL;
	reboot_fixture(&sc);
}

static void
post_phase_checks(void)
{
 const struct sun60i_a733_tv0_phase line = {
  .control = 0x800001f0, .debug = 29, .gint0 = 0x40000000, .basic4 = 40
 };
 struct de352_post_phase p = {
  .before = line, .after = line, .first = 4, .last = 4, .matches = 7
 };
 struct sun60i_de352_softc sc;
 struct de352_edge_record presented;

 CHECK(de352_post_phase_result(&p)==POST_PHASE_SAFE);
 p.after.debug=30;
 CHECK(de352_post_phase_result(&p)==POST_PHASE_SAFE);
 p.after.debug=31;
 CHECK(de352_post_phase_result(&p)==POST_PHASE_DE_SYNC_RELEASED);
 p.after.debug=40;
 CHECK(de352_post_phase_result(&p)==POST_PHASE_DE_SYNC_RELEASED);
 p.after.debug=41;
 CHECK(de352_post_phase_result(&p)==POST_PHASE_ACTIVE);
 p.after.debug=28;
 CHECK(de352_post_phase_result(&p)==POST_PHASE_TV0_STATUS);
 p.after.debug=30;
 p.after.gint0|=0x4000;
 CHECK(de352_post_phase_result(&p)==POST_PHASE_TV0_STATUS);
 p.after.gint0&=~(uint32_t)0x4000;
 p.before.debug|=0x40000000;
 CHECK(de352_post_phase_result(&p)==POST_PHASE_TV0_STATUS);
 p.before=line;
 p.last |= 0x10;
 CHECK(de352_post_phase_result(&p)==POST_PHASE_DE_STATUS);

 init(&sc);CHECK(de352_run(&sc)==0);
 sc.edge.armed=true;sc.edge.ticket=11;sc.edge.blank_ns=656000;
 sc.edge.queue=de[0x8114/4];sc.edge.address=de[0x1c1010/4];
 sc.edge.address_reg=0x1c1010;
 sc.edge.posted_ns=de352_now();
 de352_edge_irq(&sc,42,NULL);
 sc.edge.verified_ns=de352_now();
 post_phases[0]=line;post_phases[1]=line;
 post_phases[1].debug=30;post_calls=0;
 de[0x8104/4]=4;
 mutex_enter(&sc.lock);
 de352_measure_post_phase(&sc);
 CHECK(sc.edge.post.count==1&&sc.edge.post.row[0].reason==POST_PHASE_SAFE);
 CHECK(sc.edge.history.row[0].verified_ns==0);
 CHECK(de352_flip_edge(&sc,42,&presented));
 CHECK(presented.irq_ns<presented.verified_ns&&presented.sequence==42&&post_calls==2);
 post_phases[1].debug=31;
 de352_measure_post_phase(&sc);
 CHECK(sc.edge.post.count==2&&sc.edge.post.row[1].reason==POST_PHASE_DE_SYNC_RELEASED);
 CHECK(!de352_flip_edge(&sc,42,&presented));
 sc.field_probe=true;sc.edge.previous_idle_sequence=42;
 de[0x8104/4]=0x1d;post_calls=0;
 de352_measure_post_phase(&sc);
 CHECK(sc.edge.post.row[2].reason==POST_PHASE_FIELD_TRANSITION);
 CHECK(!de352_flip_edge(&sc,42,&presented));
 sc.bsp_vblank=true;
 CHECK(!de352_flip_edge(&sc,42,&presented));
 post_phases[0].debug=post_phases[1].debug=31;post_calls=0;
 de352_measure_post_phase(&sc);
 CHECK(sc.edge.post.row[3].reason==POST_PHASE_FIELD_TRANSITION);
 CHECK(de352_flip_edge(&sc,42,&presented)&&presented.sequence==42);
 de[0x8104/4]=0x15;post_calls=0;
 de352_measure_post_phase(&sc);
 CHECK(!de352_flip_edge(&sc,42,&presented));
 sc.edge.previous_idle_sequence=41;post_calls=0;
 de352_measure_post_phase(&sc);
 CHECK(sc.edge.post.row[5].reason==POST_PHASE_DE_SYNC_RELEASED);
 mutex_exit(&sc.lock);
 reboot_fixture(&sc);
}

static void
flip_test_irq(uint64_t seq)
{
 CHECK(bound_fn==de352_edge_irq);
 blank_line_sequence=seq;
 bound_fn(bound_arg,seq,NULL);
}

static void
apply_words(const uint32_t *words)
{
	for (unsigned i = 0; i < A733_DE352_BLOCKS; i++)
		for (unsigned j = 0; j < sun60i_a733_de352_blocks[i].words; j++)
			de[sun60i_a733_de352_blocks[i].reg / 4 + j] = *words++;
}

static void
address_flip_checks(void)
{
	struct sun60i_de352_softc sc;
	struct sun60i_a733_de352_dma old, next;
	static const uint64_t irqs[] = {40, 41};

	init(&sc);
	CHECK(de352_run(&sc) == 0);
	old = *sc.dma;
	next = old;
	next.words[A733_DE352_RGB_ADDRESS] ^= 0x1000;
	sc.active = (struct de352_frame){ .dma = &old, .held = true, .fast = true };
	sc.pending = (struct de352_frame){ .dma = &next, .held = true, .fast = true };
	sc.bsp_vblank = sc.field_probe = true;
	mutex_enter(&sc.lock);

	CHECK(de352_address_flip(&sc, &next));
	CHECK(!de352_address_flip(&sc, NULL));
	CHECK(!de352_address_flip(&sc, &old));
	next.words[3]++;
	CHECK(!de352_address_flip(&sc, &next));
	next.words[3]--;
	next.words[A733_DE352_RGB_ADDRESS] =
	    old.words[A733_DE352_RGB_ADDRESS];
	CHECK(!de352_address_flip(&sc, &next));
	next.words[A733_DE352_RGB_ADDRESS] ^= 0x1000;
	next.disabled = true;
	CHECK(!de352_address_flip(&sc, &next));
	next.disabled = false;
	sc.active.held = false;
	CHECK(!de352_address_flip(&sc, &next));
	sc.active.held = true;
	sc.pending.fast = false;
	CHECK(!de352_address_flip(&sc, &next));
	sc.pending.fast = true;

	apply_words(next.words);
	read_fault_region = 1;
	read_fault_reg = 0x281000;
	CHECK(de352_verify_dma(&sc, &next, false, NULL) == 0);
	sc.verify_each_flip = true;
	CHECK(!de352_address_flip(&sc, &next));
	CHECK(de352_verify_dma(&sc, &next, false, NULL) == EIO);
	sc.verify_each_flip = false;
	CHECK(de352_verify_dma(&sc, &next, true, NULL) == EIO);
	read_fault_region = 0;
	de[0x1c1010 / 4] = old.words[A733_DE352_RGB_ADDRESS];
	CHECK(de352_verify_dma(&sc, &next, false, NULL) == EIO);

	sc.mode.htotal = 1688;
	sc.mode.vtotal = 1066;
	sc.mode.pixel_clock_hz = 108000000;
	irq_cv_supported = true;
	irq_script = irqs;
	irq_samples = __arraycount(irqs);
	irq_index = irq_cv_calls = 0;
	de[0x8104 / 4] = 4;
	CHECK(de352_wait_transfer(&sc, 40) == 0 && irq_cv_calls == 0);
	de[0x8104 / 4] = 0;
	CHECK(de352_wait_transfer(&sc, UINT64_MAX) == 0 && irq_cv_calls == 0);
	CHECK(de352_wait_transfer(&sc, 40) == 0 && irq_cv_calls == 1 &&
	    irq_index == 2);
	CHECK((de[0x8104 / 4] & 4) == 0 && sc.edge.verified_ns == 0);
	irq_cv_supported = false;
	CHECK(de352_wait_transfer(&sc, 40) == 0);
	read_fault_region = 1;
	read_fault_reg = 0x8104;
	CHECK(de352_wait_transfer(&sc, 40) == EIO);
	irq_script = NULL;
	sc.pending = (struct de352_frame){0};
	sc.active = (struct de352_frame){0};
	mutex_exit(&sc.lock);
	reboot_fixture(&sc);
}

struct irq_test_lines {
	uint32_t next, after;
	bool valid;
};

static bool
irq_test_blank(void *arg, uint32_t *line)
{
	struct irq_test_lines *lines = arg;

	if (!lines->valid)
		return false;
	*line = lines->next;
	lines->next = lines->after;
	return true;
}

static void
irq_ticket_checks(void)
{
	struct sun60i_de352_softc sc;
	struct de352_edge *e;
	struct de352_edge_record *r;
	struct irq_test_lines lines = { .next = 2, .after = 3, .valid = true };
	const struct sun60i_a733_irq_window window = { &lines, irq_test_blank };

	init(&sc);
	CHECK(de352_run(&sc) == 0);
	e = &sc.edge;
	e->irq_readback = e->armed = true;
	e->ticket = 11;
	e->posted_ns = de352_now();
	e->verified_ns = de352_now();
	e->blank_ns = 650000;
	e->queue = de[0x8114 / 4];
	e->address = de[0x1c1010 / 4];
	e->address_reg = 0x1c1010;
	de[0x8104 / 4] = 4;
	de352_edge_irq(&sc, 42, &window);
	r = &e->history.row[0];
	CHECK(r->ticket == 11 && r->sequence == 42 && r->sample_age_ns > 0);
	CHECK(r->matches == 7 && !e->scheduled && r->verified_ns <= r->irq_ns);
	de[0x1c1010 / 4] ^= 4;
	de352_edge_irq(&sc, 43, &window);
	CHECK(e->history.row[1].sample_age_ns == 0);
	de[0x1c1010 / 4] ^= 4;
	de[0x8104 / 4] = 0x14;
	de352_edge_irq(&sc, 44, &window);
	CHECK(e->history.row[2].sample_age_ns == 0);
	de[0x8104 / 4] = 4;
	de[0x80d0 / 4] ^= 1;
	de352_edge_irq(&sc, 45, &window);
	CHECK(e->history.row[3].sample_age_ns == 0);
	de[0x80d0 / 4] ^= 1;
	e->verified_ns = 0;
	de352_edge_irq(&sc, 46, &window);
	CHECK(e->history.row[4].sample_age_ns == 0);
	e->posted_ns = 0;
	de352_edge_irq(&sc, 47, &window);
	CHECK(e->history.count == 5);
	e->posted_ns = de352_now();
	e->verified_ns = de352_now();
	lines.valid = false;
	de352_edge_irq(&sc, 48, &window);
	CHECK(e->history.row[5].sample_age_ns == 0);
	lines.valid = true;
	lines.next = 5;
	lines.after = 3;
	de352_edge_irq(&sc, 49, &window);
	CHECK(e->history.row[6].sample_age_ns == 0);
	de352_edge_irq(&sc, 50, NULL);
	CHECK(e->history.row[7].sample_age_ns == 0);
	reboot_fixture(&sc);
}

static void
steady_field_checks(void)
{
	static const uint64_t irqs[] = {10, 10, 11, 12};
	static const struct vblank_sample observed[] = {{10, 0, 0}, {12, 0, 0}};
	struct sun60i_de352_softc sc;
	struct sun60i_a733_de352_client *client;
	struct sun60i_a733_de352_state state;
	struct sun60i_a733_de352_completion done;
	struct frame_fixture storage[3];
	struct sun60i_a733_de352_frame frames[3];
	struct sysctlnode node = { .sysctl_data = &sc.verify_each_flip };
	int setting;

	blank_line_calls = 0;
	init(&sc);
	de352_provider = &sc;
	CHECK(de352_run(&sc) == 0);
	sc.stage = 1;
	sc.bsp_vblank = sc.field_probe = true;
	CHECK(sun60i_a733_de352_get_state(1, &state) == 0);
	CHECK(sun60i_a733_de352_acquire(1, &sc, &client) == 0);
	CHECK(sun60i_a733_de352_set_vblank_handler(client, vblank_consumer, &state) == 0);
	for (unsigned i = 0; i < __arraycount(frames); i++)
		frames[i] = frame_input(&storage[i], state.dmat, 0x20000000 + i * 0x1000000);
	irq_script = irqs;
	irq_samples = __arraycount(irqs);
	irq_index = 0;
	vblank_script = observed;
	vblank_samples = __arraycount(observed);
	vblank_index = 0;
	test_irq = flip_test_irq;

	CHECK(sun60i_a733_de352_submit_fast(client, &frames[0], &done) == 0);
	CHECK(done.observed_sequence == 10 && vblank_index == 1);
	CHECK(sun60i_a733_de352_submit_fast(client, &frames[1], &done) == 0);
	CHECK(done.fast && done.observed_sequence == 11 && vblank_index == 1);
	CHECK(storage[0].drops == 1 && storage[1].drops == 0);
	setting = 2;
	CHECK(de352_sysctl_verify_flips(&node, &setting) == EINVAL && !sc.verify_each_flip);
	setting = 1;
	CHECK(de352_sysctl_verify_flips(&node, &setting) == 0 && sc.verify_each_flip);
	CHECK(sun60i_a733_de352_submit_fast(client, &frames[2], &done) == 0);
	CHECK(done.observed_sequence == 12 && vblank_index == 2 && irq_index == 4);
	CHECK(storage[1].drops == 1 && storage[2].drops == 0);
	irq_script = NULL;
	vblank_script = NULL;
	test_irq = NULL;
	blank_line_sequence = 0;
	reboot_fixture(&sc);
}

static void
fast_checks(void)
{
 static const uint64_t irqs[]={10,11,20,21,22};
 static const struct vblank_sample observed[]={
  {10,0,0},{11,0,0},{20,0,0},{21,0,0},{22,0,0}
 };
 struct sun60i_de352_softc sc;
 struct sun60i_a733_de352_client *client;
 struct sun60i_a733_de352_state state;
 struct sun60i_a733_de352_completion done, old;
 struct frame_fixture f[6];
 struct sun60i_a733_de352_frame frames[6];
 struct de352_edge_record edge;

 blank_line_calls=0;
 init(&sc);de352_provider=&sc;CHECK(de352_run(&sc)==0);sc.stage=1;
 CHECK(sun60i_a733_de352_get_state(1,&state)==0);
 CHECK(sun60i_a733_de352_acquire(1,&sc,&client)==0);
 CHECK(sun60i_a733_de352_set_vblank_handler(client,vblank_consumer,&state)==0);
 for (unsigned i=0;i<__arraycount(frames);i++)
  frames[i]=frame_input(&f[i],state.dmat,0x20000000+(uint64_t)i*0x1000000);
 irq_script=irqs;irq_samples=__arraycount(irqs);irq_index=0;
 vblank_script=observed;vblank_samples=__arraycount(observed);vblank_index=0;
 test_irq=flip_test_irq;

 CHECK(sun60i_a733_de352_submit_fast(client,&frames[0],&done)==0);
 CHECK(done.observed_sequence==10&&done.fast&&sc.active.fast&&
     f[0].held==1&&blank_line_calls==2);
 CHECK(!sc.edge.armed&&de352_flip_edge(&sc,10,&edge));
 CHECK(done.observed_time_ns==edge.irq_ns);
 struct de352_edge_record *row=&sc.edge.history.row[0];
 row->last_status|=0x10;
 CHECK(!de352_flip_edge(&sc,10,&edge));
 *row=edge;
 row->first_status&=~(uint32_t)4;
 CHECK(!de352_flip_edge(&sc,10,&edge));
 *row=edge;
 row->matches&=~(uint32_t)4;
 CHECK(!de352_flip_edge(&sc,10,&edge));
 *row=edge;
 row->ticket--;
 CHECK(!de352_flip_edge(&sc,10,&edge));
 *row=edge;
 row->verified_ns=row->irq_ns+1;
 CHECK(!de352_flip_edge(&sc,10,&edge));
 *row=edge;
 CHECK(sun60i_a733_de352_submit_fast(client,&frames[1],&done)==0);
 CHECK(done.observed_sequence==11&&f[0].drops==1&&f[0].held==0);
 CHECK(sun60i_a733_de352_submit_fast(client,&frames[1],&done)==EALREADY);
 CHECK(f[1].held==1&&sc.result==0);
 CHECK(sun60i_a733_de352_submit_fast(client,&frames[2],&done)==0);
 CHECK(done.observed_sequence==20&&f[1].held==0&&f[2].held==1);
 CHECK(sun60i_a733_de352_submit_fast(client,&frames[3],&done)==0);
 CHECK(done.observed_sequence==21&&f[2].held==0&&f[3].held==1);
 CHECK(sun60i_a733_de352_submit_fast(client,&frames[0],&done)==0);
 CHECK(done.observed_sequence==22&&f[3].held==0&&f[0].held==1);
 CHECK(irq_index==irq_samples&&vblank_index==vblank_samples);
 irq_script=NULL;vblank_script=NULL;test_irq=NULL;blank_line_sequence=0;

 /* The fast path refuses the visible buffer. The guarded path takes it. */
 struct frame_fixture again;
 struct sun60i_a733_de352_frame repeat=
     frame_input(&again,state.dmat,0x20000000);
 sequence=22;
 CHECK(sun60i_a733_de352_submit_fast(client,&repeat,&done)==EALREADY);
 CHECK(f[0].held==1&&again.held==0&&sc.result==0);
 CHECK(sun60i_a733_de352_submit(client,&repeat,&done)==0);
 CHECK(done.observed_sequence>=24&&!done.fast&&!sc.active.fast);
 CHECK(f[0].held==0&&again.held==1);
 CHECK(sun60i_a733_de352_submit_fast(client,&frames[1],&done)==0);
 CHECK(again.held==0&&f[1].held==1&&sc.active.fast);

 /* A guarded replacement uses the ordinary +2 barrier. */
 old=done;
 CHECK(sun60i_a733_de352_submit(client,&frames[4],&done)==0);
 CHECK(done.observed_sequence>=old.observed_sequence+2&&!done.fast);
 CHECK(!sc.active.fast&&f[4].held==1&&f[1].held==0&&f[0].held==0&&f[2].held==0&&f[3].held==0);
 CHECK(sun60i_a733_de352_submit_fast(client,&frames[5],&done)==0);
 CHECK(sc.active.fast&&f[4].held==0&&f[5].held==1);
 CHECK(sun60i_a733_de352_disable_plane(client,&done)==0);
 CHECK(!sc.active.fast&&f[5].held==0);
 CHECK(sun60i_a733_de352_stop(client,&done)==0&&sc.output_stopped);
 CHECK(sun60i_a733_de352_submit_fast(client,&frames[0],&done)==0);
 CHECK(!sc.output_stopped&&sc.active.fast&&f[0].held==1);
 CHECK(sun60i_a733_de352_stop(client,&done)==0&&f[0].held==0);
 reboot_fixture(&sc);

 init(&sc);de352_provider=&sc;CHECK(de352_run(&sc)==0);sc.stage=1;
 CHECK(sun60i_a733_de352_get_state(1,&state)==0);
 CHECK(sun60i_a733_de352_acquire(1,&sc,&client)==0);
 CHECK(sun60i_a733_de352_set_vblank_handler(client,vblank_consumer,&state)==0);
 for (unsigned i=0;i<3;i++)
  frames[i]=frame_input(&f[i],state.dmat,0x20000000+(uint64_t)i*0x1000000);
 irq_script=irqs;irq_samples=2;irq_index=0;
 vblank_script=observed;vblank_samples=2;vblank_index=0;
 test_irq=flip_test_irq;
 CHECK(sun60i_a733_de352_submit_fast(client,&frames[0],&done)==0);
 CHECK(sun60i_a733_de352_submit_fast(client,&frames[1],&done)==0);
 CHECK(f[0].held==0&&f[1].held==1);
 old=done;write_fault=0x8114;
 CHECK(sun60i_a733_de352_submit_fast(client,&frames[2],&done)==EIO);
 CHECK(f[1].held==1&&f[2].held==1);
 CHECK(memcmp(&done,&old,sizeof(done))==0&&sc.pending.dma->published);
 CHECK(sun60i_a733_de352_stop(client,&done)==EIO&&f[1].held==1);
 irq_script=NULL;vblank_script=NULL;test_irq=NULL;blank_line_sequence=0;
 reboot_fixture(&sc);
 CHECK(f[0].held==0&&f[1].held==0&&f[2].held==0);
 vblank_binds=0;bound_fn=NULL;bound_arg=NULL;
}

static void scanout_checks(void)
{
 struct sun60i_de352_softc sc;struct sun60i_a733_de352_state state,canary;
 struct sun60i_a733_de352_client *client=(void *)(uintptr_t)1;
 struct sun60i_a733_de352_completion done,old_done;
 struct frame_fixture f[3];struct sun60i_a733_de352_frame input[3];
 init(&sc);memset(&state,0xa5,sizeof(state));canary=state;
 CHECK(sun60i_a733_de352_get_state(1,&state)==ENXIO);
 de352_provider=&sc;CHECK(sun60i_a733_de352_get_state(1,&state)==EAGAIN);
 CHECK(memcmp(&state,&canary,sizeof(state))==0&&reads==0&&writes==0);
 CHECK(sun60i_a733_de352_acquire(1,&sc,&client)==EAGAIN&&client==(void *)(uintptr_t)1);
 CHECK(de352_run(&sc)==0);sc.stage=1;
 CHECK(sun60i_a733_de352_get_state(1,&state)==0&&state.dmat==sc.dma->tag&&state.max_dma_address==UINT32_MAX);
 CHECK(sun60i_a733_de352_acquire(1,&sc,&client)==0);
 CHECK(sun60i_a733_de352_acquire(1,&state,&client)==EBUSY);
 CHECK(sun60i_a733_de352_release(client)==0);
 CHECK(sun60i_a733_de352_set_vblank_handler(client,vblank_consumer,&state)==EINVAL&&vblank_binds==0);
 CHECK(sun60i_a733_de352_acquire(1,&sc,&client)==0);
 CHECK(sun60i_a733_de352_set_vblank_handler(NULL,vblank_consumer,&state)==EINVAL);
 CHECK(sun60i_a733_de352_set_vblank_handler(client,vblank_consumer,NULL)==EINVAL&&vblank_binds==0);
 CHECK(sun60i_a733_de352_set_vblank_handler(client,vblank_consumer,&state)==0);
 CHECK(vblank_binds==1&&bound_fn==de352_edge_irq&&bound_arg==&sc&&sc.edge.consumer==vblank_consumer&&sc.edge.arg==&state&&!mutex_owned(&sc.lock));
 {
  struct de352_edge *edge = &sc.edge;
  uint64_t before = edge->history.count;
  bound_fn(bound_arg, 101, NULL);
  CHECK(edge->history.count == before);
  edge->ticket = 12;
  edge->address = de[0x1c1010/4];
  edge->address_reg = 0x1c1010;
  edge->queue = de[0x8114/4];
  edge->armed = true;
  edge->posted_ns = tick;
  edge->blank_ns = 700000;
  for (unsigned i=0; i < DE352_EDGE_ROWS + 1; i++)
   bound_fn(bound_arg, 102+i, NULL);
  blank_line_error = ENOENT;
  de352_edge_work(&edge->work, &sc);
  struct de352_edge_record *row =
      &edge->history.row[(edge->history.count-1) % DE352_EDGE_ROWS];
  CHECK(row->sample_age_ns == 0);
  blank_line_error = 0;
  blank_line_calls = 0;
  blank_lines[0] = 4;
  blank_lines[1] = 3;
  de352_edge_work(&edge->work, &sc);
  CHECK(row->sample_age_ns == 0);
  blank_lines[0] = 3;
  blank_lines[1] = 4;
  de352_edge_work(&edge->work, &sc);
  const struct de352_edge_record *r =
      &edge->history.row[(edge->history.count-1) % DE352_EDGE_ROWS];
  CHECK(edge->history.count == before + DE352_EDGE_ROWS + 1);
  CHECK(r->ticket==12 && r->sequence==102+DE352_EDGE_ROWS && r->matches==7);
  CHECK(r->first_status==de[0x8104/4] && r->last_status==de[0x8104/4]);
  de352_edge_disarm(&sc);
  bound_fn(bound_arg, 240, NULL);
  CHECK(edge->history.count == before + DE352_EDGE_ROWS + 1);
 }
 vblank_bind_error=EOPNOTSUPP;
 CHECK(sun60i_a733_de352_set_vblank_handler(client,vblank_consumer,&state)==EOPNOTSUPP);
 vblank_bind_error=0;
 CHECK(sun60i_a733_de352_set_vblank_handler(client,NULL,NULL)==0&&bound_fn==NULL&&bound_arg==NULL);
 for(unsigned i=0;i<3;i++)input[i]=frame_input(&f[i],state.dmat,0x20000000+(uint64_t)i*0x1000000);
 memset(&done,0xa5,sizeof(done));old_done=done;
 input[0].dmat=sc.dmat;int previous_writes=writes;
 CHECK(sun60i_a733_de352_submit(client,&input[0],&done)==EINVAL&&writes==previous_writes&&f[0].retains==0);
 input[0].dmat=state.dmat;f[0].error=ENOMEM;
 CHECK(sun60i_a733_de352_submit(client,&input[0],&done)==ENOMEM&&f[0].held==0&&f[0].drops==0&&sc.result==0);
 CHECK(memcmp(&done,&old_done,sizeof(done))==0);f[0].error=0;
 CHECK(sun60i_a733_de352_observe_current(client,&done)==EBUSY);
 CHECK(memcmp(&done,&old_done,sizeof(done))==0);
 CHECK(sun60i_a733_de352_submit(client,&input[0],&done)==0);
 CHECK(f[0].held==1&&f[0].drops==0&&sc.active.dma&&sc.pending.dma==NULL);
 CHECK(done.observed_sequence>=4&&done.observed_time_ns>0&&sc.vblank==done.observed_sequence);
 {
  struct sun60i_a733_de352_completion later={0};
  const int prior_posts=posts;
  CHECK(sun60i_a733_de352_observe_current(client,&later)==0);
  CHECK(later.observed_sequence>done.observed_sequence&&later.observed_sequence==sc.vblank);
  CHECK(later.observed_time_ns>done.observed_time_ns&&!later.fast);
  CHECK(posts==prior_posts&&f[0].held==1&&f[0].drops==0);
 }
 CHECK(sun60i_a733_de352_release(client)==EBUSY);
 event_polls++;uint64_t before_sequence=sequence;
 f[1].reenter=true;CHECK(sun60i_a733_de352_submit(client,&input[1],&done)==0);
 CHECK(done.observed_sequence==before_sequence+3);
 CHECK(f[0].held==0&&f[0].drops==1&&f[1].held==1&&posts==2);
 write_fault=0x8114;old_done=done;
 CHECK(sun60i_a733_de352_submit(client,&input[2],&done)==EIO);
 CHECK(f[1].held==1&&f[2].held==1&&sc.active.dma&&sc.pending.dma&&sc.pending.dma->published);
 CHECK(memcmp(&done,&old_done,sizeof(done))==0&&posts==2&&sc.result==EIO);
 CHECK(sun60i_a733_de352_release(client)==EBUSY);
 CHECK(sun60i_a733_de352_submit(client,&input[0],&done)==EIO);
 reboot_fixture(&sc);CHECK(f[1].held==0&&f[2].held==0);
 /* Each new failure starts after a real accepted active external frame. */
 for(unsigned fault=0;fault<9;fault++){
  init(&sc);de352_provider=&sc;CHECK(de352_run(&sc)==0);sc.stage=1;
  CHECK(sun60i_a733_de352_get_state(1,&state)==0);
  CHECK(sun60i_a733_de352_acquire(1,&sc,&client)==0);
  for(unsigned i=0;i<2;i++)input[i]=frame_input(&f[i],state.dmat,0x20000000+(uint64_t)i*0x1000000);
  CHECK(sun60i_a733_de352_submit(client,&input[0],&done)==0);
  old_done=done;previous_writes=writes;int expected=0;
  switch(fault){
  case 0: fail_call=calls+2;fail_error=ENOMEM;expected=ENOMEM;break;
  case 1: de[0x8114/4]^=0x1000;expected=EBUSY;break;
  case 2: no_vblank=true;expected=ETIMEDOUT;break;
  case 3: same_sequence=true;expected=EPROTO;break;
  case 4: corrupt_copy_reg=0x1c100c;expected=EIO;break;
  case 5: event_limit=(unsigned)sequence+1;expected=ETIMEDOUT;break;
  case 6: memory_fault_call=memory_calls+2;expected=EIO;break;
  case 7: no_finish=true;expected=ETIMEDOUT;break;
  case 8: suppress_rcq_finish=true;expected=ETIMEDOUT;break;
  }
  CHECK(sun60i_a733_de352_submit(client,&input[1],&done)==expected);
  CHECK(sc.update_trace.version == 5 && sc.update_trace.operation == UO_FRAME);
  const struct de352_rcq_timeout *timeout = &sc.update_trace.timeout;
  if (fault == 7 || fault == 8) {
   CHECK(timeout->attempted == 1 && timeout->valid == 0x1fff);
   CHECK(timeout_reads == RCQ_TIMEOUT_REGS);
   CHECK(timeout->old_queue == sc.active.dma->queue.address);
   CHECK(timeout->new_queue == sc.pending.dma->queue.address);
   CHECK(timeout->old_queue != timeout->new_queue);
   CHECK(timeout->old_words[4] != timeout->new_words[4]);
   CHECK(timeout->observed[0] == 0x10 && timeout->observed[1] == 0);
   CHECK(timeout->observed[2] == timeout->new_queue);
   CHECK(timeout->observed[3] == 0 && timeout->observed[4] == 224);
   CHECK(memcmp(&timeout->observed[5],
       fault == 7 ? timeout->old_words : timeout->new_words,
       sizeof(timeout->old_words)) == 0);
  } else {
   CHECK(timeout->attempted == 0 && timeout->valid == 0);
  }
  CHECK(memcmp(&done,&old_done,sizeof(done))==0&&f[0].held==1&&f[0].drops==0&&posts==0);
  if(fault<2){
   CHECK(writes==previous_writes&&f[1].held==0&&f[1].drops==1&&sc.pending.dma==NULL);
   CHECK(sc.result==(fault==0?0:expected));
  }else{
   CHECK(f[1].held==1&&f[1].drops==0&&sc.pending.dma&&sc.pending.dma->published&&sc.result==expected);
  }
  reboot_fixture(&sc);CHECK(f[0].held==0&&f[1].held==0);
 }
}
static void
plane_disable_checks(void)
{
 struct sun60i_de352_softc sc;
 struct sun60i_a733_de352_state state;
 struct sun60i_a733_de352_client *client;
 struct sun60i_a733_de352_completion done, saved;
 struct frame_fixture f;
 struct sun60i_a733_de352_frame frame;
 for (unsigned failure=0; failure<7; failure++) {
  init(&sc);de352_provider=&sc;CHECK(de352_run(&sc)==0);sc.stage=1;
  CHECK(sun60i_a733_de352_get_state(1,&state)==0);
  CHECK(sun60i_a733_de352_acquire(1,&sc,&client)==0);
  frame=frame_input(&f,state.dmat,0x20000000);
  CHECK(sun60i_a733_de352_submit(client,&frame,&done)==0);
  saved=done;
  if(failure==1)write_fault=0x8114;
  if(failure==2)no_vblank=true;
  if(failure==3)corrupt_copy_reg=0x1c1000;
  if(failure==4)no_finish=true;
  if(failure==0)delay_rcq_finish=true;
  const uint64_t late_irqs[] = {sequence, sequence, sequence + 1, sequence + 2};
  if (failure == 5) {
   no_vblank = true;
   irq_script = late_irqs;
   irq_samples = __arraycount(late_irqs);
   irq_index = 0;
   irq_sample_pause_ns = DE352_TIMEOUT_NS;
  }
  const uint64_t expired_extra_irqs[] = {
   sequence + 1, sequence + 1, sequence + 1, sequence + 1,
   sequence + 2, sequence + 3
  };
  const struct vblank_sample extra_observed[] = {
   {sequence, 0, ENOENT}, {sequence + 1, 0, 0}
  };
  if (failure == 6) {
   irq_script = expired_extra_irqs;
   irq_samples = __arraycount(expired_extra_irqs);
   irq_index = 0;
   irq_sample_pause_ns = DE352_TIMEOUT_NS;
   irq_cv_supported = true;
   irq_sleep_ns = 27000000;
   vblank_script = extra_observed;
   vblank_samples = __arraycount(extra_observed);
   vblank_index = 0;
  }
  unsigned previous_requests=rcq_requests;
  int error=sun60i_a733_de352_disable_plane(client,&done);
  CHECK(sc.update_trace.version == 5 && sc.update_trace.valid == 3);
  CHECK(sc.update_trace.operation == UO_DISABLE);
  CHECK(sc.update_trace.result==(uint32_t)error);
  if(failure==1) CHECK(sc.update_trace.phase==UT_SUBMIT&&
      sc.update_trace.submit_phase==ST_QUEUE);
  if (failure == 2 || failure == 5 || failure == 6) {
   CHECK(sc.update_trace.phase == UT_VBLANK &&
       sc.update_trace.submit_phase == ST_DONE);
   CHECK(sc.update_trace.elapsed_ns >= DE352_TIMEOUT_NS);
   CHECK(sc.update_trace.initial_baseline == sc.update_trace.tv0.raw_sequence);
   CHECK(sc.update_trace.tv0.valid == 0x48 &&
       sc.update_trace.tv0.irq_mode == 1 &&
       sc.update_trace.tv0.gint0 == 0x40000000 &&
       sc.update_trace.tv0.debug == 0x40000000 &&
       sc.update_trace.tv0.underflow_pending == 1 &&
       sc.update_trace.tv0.underflow_events == 3);
   const struct de352_tv0_timeout *t = &sc.update_trace.tv0_timeout;
   CHECK(output_samples == 1 && t->attempted == 1 && t->sample_error == 0);
   CHECK(t->sample.valid == 0xff && t->sample.words[6] == 10 &&
       t->sample.words[7] == 74);
   if (failure == 5) {
    CHECK(t->before_error == 0 && t->after_error == 0);
    CHECK(t->raw_before == late_irqs[2] && t->raw_after == late_irqs[3]);
    CHECK(irq_index == irq_samples);
    irq_script = NULL;
    irq_sample_pause_ns = 0;
   } else if (failure == 6) {
    CHECK(t->before_error == 0 && t->after_error == 0);
    CHECK(t->raw_before == expired_extra_irqs[4] &&
        t->raw_after == expired_extra_irqs[5]);
    CHECK(irq_index == irq_samples && vblank_index == vblank_samples);
    CHECK(sc.update_trace.last_validated == extra_observed[1].sequence);
    irq_script = NULL;
    irq_sample_pause_ns = 0;
    irq_cv_supported = false;
    vblank_script = NULL;
   } else {
    CHECK(t->before_error == EOPNOTSUPP && t->after_error == EOPNOTSUPP);
   }
  } else {
   CHECK(sc.update_trace.tv0_timeout.attempted == 0);
  }
  if (failure == 0 || failure == 4) {
   const struct de352_rcq_trace *rcq = &sc.update_trace.rcq;
   CHECK(rcq_requests == previous_requests + 1 && output_samples == 0);
   CHECK(rcq->request_samples == 1 && rcq->request_busy == 1 &&
       rcq->request_first == 0x10 && rcq->request_last == 0x10 &&
       rcq->request_control == 0);
   CHECK(rcq->poll_us >= DE352_TIMEOUT_NS / 1000);
   CHECK(rcq->status_and == 0x10);
   if (failure == 0) {
    CHECK(rcq->poll_samples == 2 && rcq->poll_last == 0x14 &&
        rcq->status_or == 0x14);
    delay_rcq_finish = false;
   } else {
    CHECK(error == ETIMEDOUT && sc.update_trace.phase == UT_SUBMIT &&
        sc.update_trace.submit_phase == ST_POLL);
    CHECK(rcq->poll_samples > 1 && rcq->poll_last == 0x10 &&
        rcq->status_or == 0x10);
   }
  }
  if(failure==3) CHECK(sc.update_trace.phase==UT_SUBMIT&&
      sc.update_trace.submit_phase==ST_COPY&&
      sc.update_trace.reg==0x1c1000&&
      sc.update_trace.observed!=sc.update_trace.expected);
  struct sysctlnode node={.sysctl_data=&sc};
  int old_reads=reads,old_writes=writes,old_maps=space_maps;
  CHECK(de352_sysctl_update_trace(&node,NULL)==0);
  CHECK(de352_sysctl_update_trace(&node,&sc)==EROFS);
  CHECK(reads==old_reads&&writes==old_writes&&space_maps==old_maps);
  if(failure) {
   CHECK(error!=0&&f.held==1&&f.drops==0&&posts==0);
   CHECK(memcmp(&done,&saved,sizeof(done))==0);
   CHECK(sc.pending.dma&&sc.pending.dma->published&&sc.pending.dma->disabled);
  } else {
   CHECK(error==0&&f.held==0&&f.drops==1&&posts==2);
   CHECK(sc.active.dma->disabled&&!sc.active.held);
   CHECK(de[0x1c1000/4]==0&&de[0x281000/4]==0x001);
   CHECK(de[0x281004/4]==0xff000000);
   CHECK(done.observed_sequence>=saved.observed_sequence+2);
   CHECK(sun60i_a733_de352_submit(client,&frame,&done)==0);
   CHECK(f.held==1&&f.drops==1&&!sc.active.dma->disabled);
   CHECK(de[0x281000/4]==0x100&&posts==3);
  }
  reboot_fixture(&sc);
 }
}
static void
no_sink_checks(void)
{
 struct sun60i_de352_softc sc;
 init(&sc);de352_provider=&sc;mode_error=EAGAIN;
 CHECK(sun60i_a733_de352_start(1)==EAGAIN);
 CHECK(sc.discovery_pending&&sc.retained&&sc.stage==0);
 CHECK(!sc.mapped&&sc.dma==NULL&&writes==0&&memory_writes==0&&faults==0);
 int old_begins=begins;
 CHECK(sun60i_a733_de352_start(1)==EAGAIN);
 CHECK(begins==old_begins&&writes==0&&memory_writes==0&&faults==0);
 mode_error=0;CHECK(sun60i_a733_de352_start(1)==0);
 CHECK(sc.stage==1&&sc.result==0&&!sc.discovery_pending&&sc.dma->published);
 int old_writes=writes;
 CHECK(sun60i_a733_de352_start(1)==0&&writes==old_writes);
 reboot_fixture(&sc);
}

static void
output_stop_checks(void)
{
 struct sun60i_de352_softc sc;
 struct sun60i_a733_de352_state state;
 struct sun60i_a733_de352_client *client;
 struct sun60i_a733_de352_completion done,saved;
 struct frame_fixture f;
 struct sun60i_a733_de352_frame frame;
 for(unsigned failure=0;failure<4;failure++) {
  init(&sc);stop_error=0;stop_calls=0;de352_provider=&sc;
  CHECK(de352_run(&sc)==0);sc.stage=1;
  CHECK(sun60i_a733_de352_get_state(1,&state)==0);
  CHECK(sun60i_a733_de352_acquire(1,&sc,&client)==0);
  frame=frame_input(&f,state.dmat,0x20000000);
  CHECK(sun60i_a733_de352_submit(client,&frame,&done)==0);saved=done;
  if(failure==1)stop_error=EIO;
  if(failure==2)no_vblank=true;
  int error=sun60i_a733_de352_stop(client,&done);
  if(failure==1||failure==2) {
   CHECK(error!=0&&!sc.output_stopped&&f.held==1&&f.drops==0);
   CHECK(stop_calls==(failure==1?1u:0u));
   CHECK(sc.result!=0&&sc.pending.dma&&sc.pending.dma->published);
   CHECK(memcmp(&done,&saved,sizeof(done))==0);
  } else {
   CHECK(error==0&&sc.output_stopped&&!started&&stop_calls==1);
   CHECK(f.held==0&&f.drops==1&&sc.active.dma->disabled);
   int old_writes=writes;
   CHECK(sun60i_a733_de352_stop(client,&done)==0);
 CHECK(sc.update_trace.operation == UO_STOP);
   CHECK(stop_calls==1&&writes==old_writes);
   if(failure==3)start_error=EIO;
   error=sun60i_a733_de352_submit(client,&frame,&done);
   if(failure==3) {
    CHECK(error==EIO&&sc.output_stopped&&sc.result==EIO);
    CHECK(f.held==0&&f.drops==2);
   } else {
    CHECK(error==0&&!sc.output_stopped&&started);
    CHECK(f.held==1&&!sc.active.dma->disabled);
   }
  }
  reboot_fixture(&sc);
 }
 stop_error=0;
}

/* A 320x240 planar frame, scaled to 640x480 at (40,0) on 720x480. */
static struct sun60i_a733_de352_frame
video_input(struct frame_fixture *f, bus_dma_tag_t tag, uint64_t address)
{
 struct sun60i_a733_de352_frame frame=frame_input(f,tag,address);
 f->map.dm_mapsize=f->map.dm_segs[0].ds_len=frame.bytes=115200;
 frame.width=320;frame.height=240;frame.pitch=320;
 frame.video=(struct sun60i_a733_de352_video){A733_DE352_BT601,false,
  {76800,96000},{160,160},40,0,640,480};
 return frame;
}

static void
video_update_checks(void)
{
 struct sun60i_de352_softc sc;
 struct sun60i_a733_de352_state state;
 struct sun60i_a733_de352_client *client;
 struct sun60i_a733_de352_completion done;
 struct frame_fixture f[3],bad;
 struct sun60i_a733_de352_frame rgb,v[2],out;
 struct sun60i_a733_de352_dma old,next;
 init(&sc);de352_provider=&sc;CHECK(de352_run(&sc)==0);sc.stage=1;
 CHECK(sun60i_a733_de352_get_state(1,&state)==0);
 CHECK(sun60i_a733_de352_acquire(1,&sc,&client)==0);
 rgb=frame_input(&f[0],state.dmat,0x20000000);
 v[0]=video_input(&f[1],state.dmat,0x21000000);
 v[1]=video_input(&f[2],state.dmat,0x22000000);
 /* Rectangles outside of the mode change nothing. */
 for(unsigned i=0;i<4;i++){
  out=video_input(&bad,state.dmat,0x23000000);
  if(i==0)out.video.x=81;
  if(i==1)out.video.y=1;
  if(i==2)out.video.width=722;
  if(i==3)out.video.height=482;
  int before=writes;
  CHECK(sun60i_a733_de352_submit(client,&out,&done)==EINVAL);
  CHECK(writes==before&&bad.retains==0&&sc.result==0);
 }
 CHECK(sun60i_a733_de352_submit(client,&rgb,&done)==0);
 CHECK(de[0x1c1010/4]==0x20000000&&de[0x281080/4]==3&&de[0x121000/4]==0);
 old=*sc.active.dma;
 CHECK(sun60i_a733_de352_submit(client,&v[0],&done)==0);
 CHECK(sc.active.dma->video&&f[0].held==0&&f[1].held==1);
 CHECK(sc.edge.address_reg==0x121018&&sc.edge.address==0x21000000);
 CHECK(de[0x1c1000/4]==0&&de[0x281080/4]==1&&de[0x28100c/4]==40);
 CHECK(de[0x121000/4]==0xff000a03&&de[0x121018/4]==0x21000000&&
     de[0x12101c/4]==0x21012c00&&de[0x121020/4]==0x21017700);
 CHECK(de[0x120800/4]==1&&de[0x124000/4]==1);
 /* RGB to video is never an address-only flip. */
 next=*sc.active.dma;
 sc.bsp_vblank=sc.field_probe=true;
 sc.active.fast=true;
 sc.pending=(struct de352_frame){.dma=&next,.held=true,.fast=true};
 struct sun60i_a733_de352_dma *video=sc.active.dma;
 sc.active.dma=&old;
 mutex_enter(&sc.lock);
 CHECK(!de352_address_flip(&sc,&next));
 sc.active.dma=video;
 /* Video to video may change the three plane addresses only. */
 next.words[A733_DE352_VIDEO_ADDRESS]+=0x1000000;
 next.words[A733_DE352_VIDEO_ADDRESS+1]+=0x1000000;
 next.words[A733_DE352_VIDEO_ADDRESS+2]+=0x1000000;
 CHECK(de352_address_flip(&sc,&next));
 next.words[A733_DE352_W_PIPE+3]++;
 CHECK(!de352_address_flip(&sc,&next));
 next.words[A733_DE352_W_PIPE+3]--;
 apply_words(next.words);
 log_reads=true;read_count=0;
 CHECK(de352_verify_dma(&sc,&next,false,NULL)==0);
 log_reads=false;
 CHECK(read_count==3&&read_log[0]==0x121018&&read_log[1]==0x12101c&&
     read_log[2]==0x121020);
 apply_words(video->words);
 sc.pending=(struct de352_frame){0};
 sc.active.fast=false;
 mutex_exit(&sc.lock);
 sc.bsp_vblank=sc.field_probe=false;
 CHECK(sun60i_a733_de352_submit(client,&v[1],&done)==0);
 CHECK(de[0x121018/4]==0x22000000&&f[1].held==0&&f[2].held==1);
 /* The RGB layer, the pipe control and the new video addresses. */
 CHECK(blocks_loaded==3);
 rgb=frame_input(&f[0],state.dmat,0x20000000);
 CHECK(sun60i_a733_de352_submit(client,&rgb,&done)==0);
 CHECK(sc.edge.address_reg==0x1c1010&&f[2].held==0&&f[0].held==1);
 CHECK(de[0x1c1010/4]==0x20000000&&de[0x281080/4]==3);
 CHECK(de[0x121000/4]==0&&de[0x120800/4]==0&&de[0x124000/4]==0);
 reboot_fixture(&sc);
}

static void
managed_init(struct sun60i_de352_softc *sc)
{
 init(sc);iommu[0x10/4]=0x20;iommu[0x804/4]=0;
 nsi[0x410/4]=0x1003;nsi[0x414/4]=0x880;nsi[0x418/4]=0x100;
}
static void
managed_checks(void)
{
 struct sun60i_de352_softc sc;
 managed_init(&sc);CHECK(de352_run(&sc)==0);
 CHECK(memory_writes==4&&memory_order[0]==0x20804&&memory_order[1]==0x30410&&memory_order[2]==0x30418&&memory_order[3]==0x20010);
 CHECK(iommu[0x10/4]==0x24&&iommu[0x804/4]==1&&nsi[0x410/4]==0x1000&&nsi[0x414/4]==0x880&&nsi[0x418/4]==0x101);
 CHECK(isolation_claimed&&sc.retained&&sc.dma&&sc.dma->published&&space_maps==space_unmaps+1);reboot_fixture(&sc);
 for(unsigned i=0;i<4;i++){
  init(&sc);if(i==0)iommu[0x10/4]=0;if(i==1)iommu[0x804/4]=0;if(i==2)nsi[0x410/4]=3;if(i==3)nsi[0x418/4]=0;
  CHECK(de352_run(&sc)==0&&memory_writes==1);reboot_fixture(&sc);
 }
 managed_init(&sc);isolation_error=EBUSY;CHECK(de352_run(&sc)==EBUSY&&!sc.retained&&begins==0&&writes==0&&memory_writes==0&&releases==1&&power_releases==1);
 for(unsigned i=1;i<=4;i++){
  managed_init(&sc);memory_write_fault=i;CHECK(de352_run(&sc)==EIO&&memory_writes==i&&writes==0&&sc.retained&&sc.dma==NULL&&releases==0&&ccu_faults==1);
  managed_init(&sc);memory_readback_fault=i;CHECK(de352_run(&sc)==EIO&&memory_writes==i&&writes==0&&sc.retained&&sc.dma==NULL&&releases==0&&ccu_faults==1);
 }
 for(unsigned i=1;i<=6;i++){
  managed_init(&sc);isolation_fault_call=i;CHECK(de352_run(&sc)==EBUSY&&memory_writes==(i<=2?0:i-2)&&writes==0&&sc.retained&&sc.dma==NULL);
  managed_init(&sc);cold_change_call=i;CHECK(de352_run(&sc)==EBUSY&&memory_writes==(i<=2?0:i-2)&&writes==0&&sc.retained&&sc.dma==NULL);
 }
 for(unsigned i=2;i<=6;i++){
  managed_init(&sc);memory_change_call=i;CHECK(de352_run(&sc)==EBUSY&&memory_writes==i-2&&writes==0&&sc.retained&&sc.dma==NULL);
 }
 for(unsigned i=2;i<=3;i++){
  managed_init(&sc);memory_map_fault=i;CHECK(de352_run(&sc)==ENOMEM&&memory_writes==0&&writes==0&&sc.retained&&space_maps==space_unmaps+1);
 }
 managed_init(&sc);de[0x8004/4]=1;CHECK(de352_run(&sc)==EBUSY&&memory_writes==0&&writes==0&&sc.retained);
 managed_init(&sc);de[0x8000/4]=1;CHECK(de352_run(&sc)==EBUSY&&memory_writes==0&&writes==0&&sc.retained);
 managed_init(&sc);iommu[0x14/4]=2;CHECK(de352_run(&sc)==EOPNOTSUPP&&begins==0&&memory_writes==0&&writes==0&&!sc.retained);
}
static void cold_init(struct sun60i_de352_softc *sc) {
 init(sc);cold_test=true;memset(iommu,0,sizeof(iommu));iommu[0]=0x16;
 iommu[0x10/4]=0xffffffc0; /* Preserve all unrelated reset bits. */
 iommu[0x2c/4]=0x3007f;iommu[0x80/4]=3;
 for(unsigned i=0;i<6;i++)iommu[(0x400+i*0x200+0x30)/4]=1;
}
static void
memory_mapping_checks(void)
{
	struct sun60i_de352_softc sc;
	int maps, unmaps, samples;

	for (unsigned int cold = 0; cold <= 1; cold++) {
		if (cold)
			cold_init(&sc);
		else
			init(&sc);
		CHECK(de352_run(&sc) == 0 && sc.step == 10);
		CHECK(!sc.memory_mapped && space_maps == space_unmaps + 1);

		maps = space_maps;
		unmaps = space_unmaps;
		samples = memory_calls;
		CHECK(de352_memory(&sc) == 0);
		CHECK(sc.memory_mapped && space_maps == maps + 2);
		CHECK(space_unmaps == unmaps);
		CHECK(de352_memory(&sc) == 0 && memory_calls == samples + 2);
		CHECK(space_maps == maps + 2 && space_unmaps == unmaps);

		/* Cached VAs must never be a cached register verdict. */
		read_fault_region = 3;
		read_fault_reg = 0x414;
		CHECK(de352_memory(&sc) == EIO && sc.memory.valid == 1);
		read_fault_region = 0;
		if (cold) {
			read_fault_region = 2;
			read_fault_reg = de352_cold_reg(CI_TTB);
			CHECK(de352_memory(&sc) == EIO);
			CHECK(sc.memory.valid == 3);
		}
		CHECK(sc.memory_mapped && space_maps == maps + 2);
		CHECK(space_unmaps == unmaps);
		reboot_fixture(&sc);
	}

	init(&sc);
	CHECK(de352_run(&sc) == 0 && !sc.memory_mapped);
	maps = space_maps;
	unmaps = space_unmaps;
	memory_map_fault = 3;
	CHECK(de352_memory(&sc) == ENOMEM && !sc.memory_mapped);
	CHECK(space_maps == maps + 1 && space_unmaps == unmaps + 1);
	memory_map_fault = 0;
	CHECK(de352_memory(&sc) == 0 && sc.memory_mapped);
	CHECK(space_maps == maps + 3 && space_unmaps == unmaps + 1);
	reboot_fixture(&sc);
}

static void cold_checks(void) {
 struct sun60i_de352_softc sc;unsigned count;
 cold_init(&sc);CHECK(de352_run(&sc)==0&&sc.cold_initialized&&sc.guard->published);
 CHECK(iommu[0x14/4]==1&&iommu[0x10/4]==UINT32_MAX&&iommu[0x1c/4]==0);
 CHECK(iommu[0x20/4]==sc.guard->directory.address>>14);
 for(unsigned i=0;i<16384;i++)CHECK(((unsigned char *)sc.guard->directory.cpu)[i]==0);
 CHECK(sun60i_a733_de352_guard_destroy(sc.guard)==EBUSY);
 CHECK(sequence>=2&&started&&sc.dma->published);
 CHECK(sc.cold_trace.version==1&&sc.cold_trace.phase==CT_DONE&&sc.cold_trace.error==0);
 CHECK(sc.cold_trace.op==UINT32_MAX&&sc.cold_trace.valid==0);
 CHECK(sc.cold_trace.capture_attempt==31&&sc.cold_trace.capture_generation==31);
 CHECK(sc.cold_trace.capture_words==2*CI_COUNT&&sc.cold_trace.capture_valid==7);
 CHECK(memcmp(&sc.cold_trace.snapshot,&sc.cold,sizeof(sc.cold))==0);
 static const uint32_t expected_regs[]={0x80,0x430,0x630,0x830,0xa30,0xc30,0xe30,
  0x404,0x604,0x804,0xa04,0xc04,0xe04,0x20,0x2c,0x40,0x60,0x10,0x30,
  0x418,0x618,0x818,0xa18,0xc18,0xe18,0x30,0x14};
 static const uint32_t expected_values[]={0,0,0,0,0,0,0,1,1,1,1,1,1,0xc000,0,1,1,UINT32_MAX,3,1,1,1,1,1,1,0,1};
 count=cold_writes;CHECK(count==__arraycount(expected_regs));
 CHECK(memcmp(cold_write_regs,expected_regs,sizeof(expected_regs))==0);
 CHECK(memcmp(cold_write_values,expected_values,sizeof(expected_values))==0);
 for(unsigned i=0;i<6;i++){CHECK(iommu[(0x404+i*0x200)/4]==1);CHECK(iommu[(0x430+i*0x200)/4]==0);}
 CHECK(de352_memory(&sc)==0);
 iommu[0xe38/4]=1;CHECK(de352_memory(&sc)==EBUSY);
 reboot_fixture(&sc);
 for(unsigned fault=1;fault<=count;fault++)for(unsigned kind=0;kind<3;kind++){
  cold_init(&sc);if(kind==0)cold_fault_write=fault;if(kind==1)cold_readback_write=fault;if(kind==2)cold_change_write=fault;
  int result=de352_run(&sc);
  if(result==0||!sc.retained||!sc.guard||!sc.guard->published||sc.dma!=NULL)fprintf(stderr,"cold fault=%u kind=%u result=%d writes=%u\n",fault,kind,result,cold_writes);
  CHECK(result!=0&&sc.retained&&sc.guard&&sc.guard->published&&sc.dma==NULL);
  CHECK(cold_writes==fault&&writes==0&&!started&&ccu_faults==1&&releases==0);
  CHECK(sc.cold_trace.error==(uint32_t)result&&sc.cold_trace.capture_valid==7);
  if(kind<2){
   CHECK(sc.cold_trace.reg==expected_regs[fault-1]);
   CHECK(sc.cold_trace.requested==expected_values[fault-1]);
   CHECK(sc.cold_trace.phase==(kind==0?CT_WRITE:CT_AFTER));
   CHECK(sc.cold_trace.valid==(kind==0?7U:15U));
   if(kind==1)CHECK(sc.cold_trace.after!=sc.cold_trace.requested);
  }else CHECK(sc.cold_trace.phase==CT_STEP_COMPARE||sc.cold_trace.phase==CT_FINAL_COMPARE);
  reboot_fixture(&sc);
 }
 for(unsigned i=0;i<CI_COUNT;i++){
  cold_init(&sc);uint32_t reg=de352_cold_reg(i);
  if(i==CI_RESET)continue;
  if(i==CI_VERSION||i==CI_ENABLE)iommu[reg/4]=2;
  else if(i==CI_AUTOGATE)iommu[reg/4]=1;
  else if(i==CI_TTB)iommu[reg/4]=0x40000;
  else if(i==CI_PREFETCH)iommu[reg/4]=0x80000000;
  else if(i==CI_TLB_MODE||i==CI_PTW_MODE)iommu[reg/4]=2;
  else if(i==CI_IRQ_MASK)iommu[reg/4]=4;
  else if(i>=CI_MIC_BASE&&(i-CI_MIC_BASE)%4==0)iommu[reg/4]=2;
  else if(i>=CI_MIC_BASE&&(i-CI_MIC_BASE)%4==2)iommu[reg/4]=2;
  else iommu[reg/4]=1;
  CHECK(de352_run(&sc)!=0&&cold_writes==0&&writes==0&&sc.guard==NULL);
  reboot_fixture(&sc);
 }
 for(unsigned i=0;i<CI_COUNT;i++){
  cold_init(&sc);read_fault_region=2;read_fault_reg=de352_cold_reg(i);
  CHECK(de352_run(&sc)==EIO&&cold_writes==0&&writes==0&&sc.guard==NULL);reboot_fixture(&sc);
 }
 cold_init(&sc);peer_power_error=ETIMEDOUT;
 CHECK(de352_run(&sc)==ETIMEDOUT&&!peer_power_on&&cold_writes==0&&sc.guard==NULL);
 CHECK(sc.cold_trace.phase==CT_PEER_ACCESS&&sc.cold_trace.error==ETIMEDOUT);
 CHECK(sc.cold_trace.op==UINT32_MAX&&sc.cold_trace.valid==0&&sc.cold_trace.capture_attempt==0);
 CHECK(sc.cold_trace.capture_valid==0&&sc.cold_trace.capture_generation==0);
 reboot_fixture(&sc);
 cold_init(&sc);iommu[0x1c/4]=0x7fff0003;
 CHECK(de352_run(&sc)==0&&iommu[0x1c/4]==0x7fff0003);reboot_fixture(&sc);
 cold_init(&sc);cold_flush_clear=true;
 CHECK(de352_run(&sc)==0&&sc.cold_initialized);reboot_fixture(&sc);
 for(int f=1;f<=5;f++){
  cold_init(&sc);fail_call=f;
  CHECK(de352_run(&sc)==EIO&&cold_writes==0&&sc.guard==NULL);reboot_fixture(&sc);
 }
}
/* Global request readback is state only. Every path must still deassert it. */
static void cold_global_checks(void) {
 struct sun60i_de352_softc sc;
 for(unsigned phase=0;phase<4;phase++){
  cold_init(&sc);cold_global_clear_phase=phase;
  iommu[0x10/4]=0x37fff;iommu[0x804/4]=1;
  int error=de352_run(&sc);
  if(error!=0)fprintf(stderr,"global phase=%u error=%d step=%d op=%u reg=%#x requested=%u after=%u\n",phase,error,sc.step,sc.cold_trace.op,sc.cold_trace.reg,sc.cold_trace.requested,sc.cold_trace.after);
  CHECK(error==0&&sc.cold_initialized&&sc.step==10);
  CHECK(cold_global_deasserts==1&&cold_flush_masters==0x3f&&!cold_global_pending);
  CHECK(iommu[0x30/4]==0&&iommu[0x14/4]==1&&sc.guard->published&&sc.dma->published);
  CHECK(sc.cold_trace.phase==CT_DONE&&sc.cold_trace.error==0);
  unsigned globals=0;
  for(unsigned i=0;i<cold_writes;i++)if(cold_write_regs[i]==0x30){
   CHECK(globals<2&&cold_write_values[i]==(globals==0?3U:0U));globals++;
  }
  CHECK(globals==2);reboot_fixture(&sc);
 }
 static const uint32_t malformed[]={1,2,4,0x80000000,UINT32_MAX};
 for(unsigned i=0;i<__arraycount(malformed);i++){
  cold_init(&sc);cold_global_bad=malformed[i];
  CHECK(de352_run(&sc)==EIO&&sc.step==4&&!sc.cold_initialized);
  CHECK(sc.cold_trace.phase==CT_AFTER&&sc.cold_trace.op==19&&sc.cold_trace.valid==15);
  CHECK(sc.cold_trace.reg==0x30&&sc.cold_trace.before==0&&sc.cold_trace.requested==3&&sc.cold_trace.after==malformed[i]);
  CHECK(sc.guard&&sc.guard->published&&sc.retained&&sc.dma==NULL&&writes==0);
  CHECK(cold_flush_masters==0&&cold_global_deasserts==0&&releases==0);
  reboot_fixture(&sc);
 }
 for(unsigned phase=4;phase<=5;phase++){
  cold_init(&sc);cold_global_clear_phase=phase;
  CHECK(de352_run(&sc)==EBUSY&&sc.step==4&&!sc.cold_initialized);
  CHECK(sc.cold_trace.op==20&&sc.cold_trace.phase==(phase==4?CT_STEP_COMPARE:CT_STEP_CAPTURE));
  CHECK(sc.guard&&sc.guard->published&&sc.retained&&sc.dma==NULL&&writes==0);
  CHECK(cold_flush_masters==0&&cold_global_deasserts==0&&releases==0);
  reboot_fixture(&sc);
 }
 /* Only an outstanding full request can fall to zero in a later snapshot. */
 for(unsigned prior=0;prior<=4;prior++)for(unsigned after=0;after<=4;after++){
  struct de352_cold_state expected={0},actual={0};
  expected.words[0][CI_FLUSH]=expected.words[1][CI_FLUSH]=prior;
  actual.words[0][CI_FLUSH]=actual.words[1][CI_FLUSH]=after;
  struct de352_cold_state saved=expected;
  int error=de352_cold_same(&expected,&actual);
  bool accepted=prior==after||(prior==3&&after==0);
  CHECK(error==(accepted?0:EBUSY));
  CHECK(memcmp(&expected,accepted?&actual:&saved,sizeof(expected))==0);
 }
}
/* A failed new capture cannot publish uninitialized partial words. */
static void cold_trace_checks(void) {
 struct sun60i_de352_softc sc;struct de352_cold_state out, saved;
 struct de352_cold_trace trace={0};
 cold_init(&sc);CHECK(de352_run(&sc)==0);
 CHECK(de352_cold_read(&sc,2,&out,&trace)==0);
 CHECK(trace.capture_attempt==1&&trace.capture_generation==1&&trace.capture_valid==7);
 CHECK(trace.capture_words==2*CI_COUNT);saved=trace.snapshot;
 memset(&out,0xa5,sizeof(out));struct de352_cold_state sentinel=out;
 read_fault_region=2;read_fault_reg=0xe38;
 CHECK(de352_cold_read(&sc,2,&out,&trace)==EIO);
 CHECK(trace.capture_attempt==2&&trace.capture_generation==1&&trace.capture_valid==7);
 CHECK(trace.capture_words==CI_COUNT-1&&trace.capture_reg==0xe38);
 CHECK(memcmp(&trace.snapshot,&saved,sizeof(saved))==0&&memcmp(&out,&sentinel,sizeof(out))==0);
 struct sysctlnode node={&sc,sizeof(sc.cold_trace)};
 struct de352_cold_trace before=sc.cold_trace;
 int old_reads=reads,old_writes=writes,old_maps=space_maps;
 CHECK(de352_sysctl_cold_trace(&node,NULL)==0);
 CHECK(de352_sysctl_cold_trace(&node,&sc)==EROFS);
 CHECK(reads==old_reads&&writes==old_writes&&space_maps==old_maps);
 CHECK(memcmp(&sc.cold_trace,&before,sizeof(before))==0);
 reboot_fixture(&sc);
}
/* Released MIC reset bits with a bypass that is already set. */
static void cold_reset_checks(void) {
 struct sun60i_de352_softc sc;
 cold_init(&sc);iommu[0x10/4]=0x37fff;iommu[0x804/4]=1;
 CHECK(de352_run(&sc)==0&&sc.cold_initialized&&sc.step==10);
 CHECK(cold_write_regs[0]==0x10&&cold_write_values[0]==0x37fc0);
 CHECK(iommu[0x10/4]==0x37fff&&iommu[0x804/4]==1);
 for(unsigned i=0;i<cold_writes;i++)CHECK(cold_write_regs[i]!=0x804);
 reboot_fixture(&sc);
 for(unsigned kind=0;kind<3;kind++){
  cold_init(&sc);iommu[0x10/4]=0x37fff;iommu[0x804/4]=1;
  if(kind==0)cold_fault_write=1;
  if(kind==1)cold_readback_write=1;
  if(kind==2)cold_change_write=1;
  CHECK(de352_run(&sc)!=0&&sc.retained&&sc.guard&&sc.guard->published&&sc.dma==NULL);
  CHECK(cold_writes==1&&cold_write_regs[0]==0x10&&writes==0&&!started&&ccu_faults==1&&releases==0);
  reboot_fixture(&sc);
 }
}
static void
run_trace_checks(void)
{
	static const uint32_t regs[] = { 0x8050, 0x810c, 0x8100 };
	static const uint32_t phases[] = {
		RT_CONFIGURE, RT_MIXER_ENABLE, RT_DE_ENABLE
	};
	struct sun60i_de352_softc sc;
	struct de352_run_trace saved;
	int old_reads, old_writes, old_maps;

	init(&sc);
	prepare_error = EIO;
	CHECK(de352_run(&sc) == EIO && sc.step == 7 && !started);
	CHECK(sc.run_trace.phase == RT_OUTPUT && sc.run_trace.field_valid == 0);
	CHECK(sc.run_trace.result == EIO && sc.run_trace.valid == 3);
	CHECK(sc.run_trace.width == 720 && sc.run_trace.height == 480);
	CHECK(sc.run_trace.pixel_clock_hz == 27000000);
	for (unsigned i = 0; i < __arraycount(regs); i++) {
		init(&sc);
		run_readback_reg = regs[i];
		CHECK(de352_run(&sc) == EIO && sc.step == 7 && !started);
		CHECK(sc.run_trace.version == 1 && sc.run_trace.valid == 3);
		CHECK(sc.run_trace.phase == phases[i] && sc.run_trace.reg == regs[i]);
		CHECK(sc.run_trace.result == EIO && sc.run_trace.field_valid == 15);
		CHECK((sc.run_trace.after & sc.run_trace.mask) != sc.run_trace.requested);
		CHECK(sc.dma == NULL && sc.retained && releases == 0);
		saved = sc.run_trace;
		old_reads = reads;
		old_writes = writes;
		old_maps = space_maps;
		struct sysctlnode node = { &sc, sizeof(saved) };
		CHECK(de352_sysctl_run_trace(&node, NULL) == 0);
		CHECK(de352_sysctl_run_trace(&node, &sc) == EROFS);
		CHECK(de352_sysctl_output_trace(&node, NULL) == 0);
		CHECK(de352_sysctl_output_trace(&node, &sc) == EROFS);
		CHECK(de352_sysctl_observe_trace(&node, NULL) == 0);
		CHECK(de352_sysctl_observe_trace(&node, &sc) == EROFS);
		CHECK(de352_sysctl_phy_trace(&node, NULL) == 0);
		CHECK(de352_sysctl_phy_trace(&node, &sc) == EROFS);
		CHECK(memcmp(&saved, &sc.run_trace, sizeof(saved)) == 0);
		CHECK(reads == old_reads && writes == old_writes && space_maps == old_maps);
	}
	for (unsigned i = 0; i < 3; i++) {
		init(&sc);
		if (i < 2)
			run_read_fault = i + 1;
		else
			write_fault = 0x8050;
		CHECK(de352_run(&sc) == EIO && sc.step == 7);
		CHECK(sc.run_trace.phase == RT_CONFIGURE && sc.run_trace.reg == 0x8050);
		CHECK(sc.run_trace.field_valid == (i == 0 ? 5U : 7U));
		CHECK(sc.run_trace.after == 0 && sc.run_trace.result == EIO);
	}
	init(&sc);
	start_error = EIO;
	CHECK(de352_run(&sc) == EIO && sc.step == 8);
	CHECK(sc.run_trace.phase == RT_DONE && sc.run_trace.result == 0);
	CHECK(sc.run_trace.valid == 3);
	CHECK(sc.submit_trace.phase == ST_START && sc.submit_trace.result == EIO);
	CHECK(sc.submit_trace.valid == 3 && sc.submit_trace.rcq.request_samples == 0);
	CHECK(sc.submit_trace.regs_valid == 0x3ff && output_samples == 1);
}

static void
submit_trace_timeout(struct sun60i_de352_softc *sc, uint32_t phase)
{
	struct sysctlnode node = { .sysctl_data = sc };
	const struct de352_submit_trace *t = &sc->submit_trace;

	CHECK(t->version == 1 && t->valid == 3 && t->phase == phase);
	CHECK(t->result == ETIMEDOUT && t->rcq.request_samples > 0);
	CHECK(t->regs_valid == 0x3ff && t->regs[1] == de[0x8104 / 4]);
	CHECK(t->regs[7] == 224 && t->sample_error == 0 && output_samples == 1);
	CHECK(t->sample.version == 1 && t->sample.words[7] == 74);
	CHECK(de352_sysctl_submit_trace(&node, NULL) == 0);
	CHECK(de352_sysctl_submit_trace(&node, sc) == EROFS);
}

int main(void)
{
 post_phase_checks();
 irq_ticket_checks();
 address_flip_checks();
 steady_field_checks();
 fast_checks();
 replacement_wait_checks();
 replacement_irq_checks();
	replacement_extra_checks();
 run_trace_checks();
 guard_checks();
 cold_global_checks();
 cold_checks();
 memory_mapping_checks();
 cold_reset_checks();
 cold_trace_checks();
 struct sun60i_de352_softc sc;struct fdt_attach_args faa={1,NULL,(void *)(uintptr_t)2};
 init(&sc);CHECK(de352_match(NULL,NULL,&faa));de352_attach(NULL,&sc,&faa);CHECK(sc.valid&&reads==0&&writes==0&&space_maps==0);
 CHECK(de352_bindings(&sc));iommu_status="okay";CHECK(!de352_bindings(&sc));iommu_status=NULL;CHECK(!de352_bindings(&sc));iommu_status="disabled";
 nsi_status="okay";CHECK(!de352_bindings(&sc));nsi_status="disabled";
 for(int i=4;i<=5;i++){bad_base=i;CHECK(!de352_bindings(&sc));bad_base=0;wrong_compatible=i;CHECK(!de352_bindings(&sc));wrong_compatible=0;}
 for(int i=1;i<=3;i++){translated=i;CHECK(!de352_bindings(&sc));}translated=0;
 cell_override=3;CHECK(!de352_bindings(&sc));cell_override=0;property_length=8;CHECK(!de352_bindings(&sc));property_length=0;
 iommu_cells[1]=be32toh(7);CHECK(!de352_bindings(&sc));iommu_cells[1]=be32toh(8);nsi_cells[1]=be32toh(3);CHECK(!de352_bindings(&sc));
 init(&sc);power_cells[1]=be32toh(0);sc.valid=false;de352_attach(NULL,&sc,&faa);CHECK(!sc.valid&&reads==0&&writes==0);
 init(&sc);iommu_status="okay";sc.valid=false;de352_attach(NULL,&sc,&faa);CHECK(!sc.valid&&clock_puts==1&&reads==0&&writes==0);
 init(&sc);CHECK(de352_run(&sc)==0);CHECK(sc.step==10&&sc.retained&&sc.dma&&sc.dma->published&&sc.vblank==2&&releases==0&&faults==0);
 CHECK(de[0x281004/4]==0xff000000);
 CHECK(sc.submit_trace.version==1&&sc.submit_trace.valid==3&&sc.submit_trace.phase==ST_DONE&&sc.submit_trace.result==0);
 CHECK(sc.submit_trace.rcq.poll_us > 0 && sc.submit_trace.rcq.poll_us < 10000);
 CHECK(sc.submit_trace.rcq.request_busy>=1&&sc.submit_trace.rcq.poll_samples>=1&&sc.submit_trace.regs_valid==0&&output_samples==0);CHECK(de352_run(&sc)==EBUSY);reboot_fixture(&sc);
 for(unsigned i=0;i<7;i++){init(&sc);clocks[0][i]^=1;CHECK(de352_run(&sc)==EBUSY&&reads==0&&writes==0&&begins==0&&releases==1&&power_releases==1);}
 for(unsigned i=0;i<7;i++){init(&sc);clocks[0][i]=clocks[1][i]=0;CHECK(de352_run(&sc)==EOPNOTSUPP&&reads==0&&writes==0&&releases==1&&power_releases==1);}
 init(&sc);power_error=EBUSY;CHECK(de352_run(&sc)==EBUSY&&reads==0&&writes==0&&releases==0&&power_releases==0);
 init(&sc);reserve_error=EBUSY;CHECK(de352_run(&sc)==EBUSY&&reads==0&&writes==0&&releases==0&&power_releases==1);
 init(&sc);memory_error=EBUSY;CHECK(de352_run(&sc)==EBUSY&&reads==0&&begins==0&&releases==1&&power_releases==1);
 init(&sc);memory_error=EBUSY;ccu_release_error=EIO;
 CHECK(de352_run(&sc)==EBUSY&&sc.reserved&&sc.power_reserved&&claimed&&power_claimed&&power_releases==0&&sc.release_error==EIO);
 CHECK(de352_run(&sc)==EBUSY&&releases==1&&power_releases==0);
 init(&sc);memory_error=EBUSY;pck_release_error=EIO;
 CHECK(de352_run(&sc)==EBUSY&&!sc.reserved&&sc.power_reserved&&!claimed&&power_claimed&&power_releases==1&&sc.release_error==EIO);
 CHECK(de352_run(&sc)==EBUSY&&releases==1&&power_releases==1);
 const unsigned ir[]={0,0x14,0x838};for(unsigned i=0;i<3;i++){init(&sc);iommu[ir[i]/4]=i==2?1:(i==1?2:0);CHECK(de352_run(&sc)==EOPNOTSUPP&&writes==0&&begins==0&&releases==1&&power_releases==1);}
 init(&sc);iommu[0x804/4]=2;CHECK(de352_run(&sc)==EOPNOTSUPP&&writes==0&&releases==1&&power_releases==1);
 init(&sc);read_fault_region=2;CHECK(de352_run(&sc)==EIO&&writes==0&&releases==1&&power_releases==1);
 init(&sc);attempt_begin=false;begin_error=EBUSY;CHECK(de352_run(&sc)==EBUSY&&!sc.retained&&releases==1&&power_releases==1&&writes==0);
 init(&sc);begin_error=EIO;CHECK(de352_run(&sc)==EIO&&sc.retained&&releases==0&&faults==1&&ccu_faults==1&&writes==0);
 const unsigned idle_bad[]={0x8004,0x8100,0x8110,0x80d0,0x8020,0x281000,0x105000,0x105100,0x105400,0x125400,0x1c5400,0x1e5400,0x101000,0x121030,0x141090,0x1c1060,0x1e1000,0x201040,0x221060,0x285000,0x289040,0x28b000};
 for(unsigned i=0;i<__arraycount(idle_bad);i++){init(&sc);de[idle_bad[i]/4]=1;CHECK(de352_run(&sc)==EBUSY&&sc.retained&&sc.dma==NULL&&releases==0);}
 init(&sc);de[0x8000/4]=1;CHECK(de352_run(&sc)==EBUSY&&sc.retained&&writes==0&&sc.dma==NULL);
 init(&sc);de[0x8028/4]=1;CHECK(de352_run(&sc)==EOPNOTSUPP&&writes==0&&sc.retained);
 init(&sc);de[0x8010/4]=0x40;CHECK(de352_run(&sc)==EBUSY&&writes==0&&sc.retained);
 /* Only TV0 mux value 4 is a conflict. Unused value 3 in another field is not. */
 init(&sc);de[0x8010/4]=0xfff0;CHECK(de352_run(&sc)==0&&de[0x8010/4]==0xfff4);reboot_fixture(&sc);
 init(&sc);de[0x8010/4]=0x30;CHECK(de352_run(&sc)==0&&(de[0x8010/4]&0xf)==4);reboot_fixture(&sc);
 init(&sc);write_fault=0x8004;CHECK(de352_run(&sc)==EIO&&sc.retained&&sc.dma==NULL&&releases==0);
 init(&sc);mode_error=ENXIO;CHECK(de352_run(&sc)==ENXIO&&sc.retained&&sc.dma==NULL);
 init(&sc);prepare_error=EIO;CHECK(de352_run(&sc)==EIO&&sc.retained&&sc.dma==NULL);reset();
 init(&sc);write_fault=0x8114;CHECK(de352_run(&sc)==EIO&&sc.retained&&sc.dma&&sc.dma->published&&releases==0);reboot_fixture(&sc);
 init(&sc);de[0x8104/4]=0xc;no_finish=true;CHECK(de352_run(&sc)==ETIMEDOUT&&sc.dma&&sc.dma->published);reboot_fixture(&sc);
 init(&sc);bad_w1c=true;de[0x8104/4]=0xc;CHECK(de352_run(&sc)==EIO&&sc.dma&&sc.dma->published);reboot_fixture(&sc);
 init(&sc);no_busy=true;CHECK(de352_run(&sc)==ETIMEDOUT&&sc.dma&&sc.dma->published);
 submit_trace_timeout(&sc,ST_REQUEST);CHECK(sc.submit_trace.rcq.request_busy==0&&sc.submit_trace.rcq.poll_samples==0);
 CHECK(sc.submit_trace.rcq.request_control==0&&(sc.submit_trace.rcq.status_or&0x10)==0);reboot_fixture(&sc);
 init(&sc);no_finish=true;CHECK(de352_run(&sc)==ETIMEDOUT&&sc.dma&&sc.dma->published);
 submit_trace_timeout(&sc,ST_POLL);CHECK(sc.submit_trace.rcq.request_busy==1&&sc.submit_trace.rcq.poll_samples>1);
 CHECK((sc.submit_trace.rcq.poll_last&4)==0&&(sc.submit_trace.rcq.status_and&0x10)==0x10);reboot_fixture(&sc);
 init(&sc);no_busy=true;output_sample_error=EFAULT;CHECK(de352_run(&sc)==ETIMEDOUT);
 CHECK(sc.submit_trace.sample_error==EFAULT&&sc.submit_trace.valid==3&&output_samples==1);reboot_fixture(&sc);
 init(&sc);no_copy=true;CHECK(de352_run(&sc)==EIO&&sc.dma&&sc.dma->published);reboot_fixture(&sc);
 init(&sc);no_vblank=true;CHECK(de352_run(&sc)==ETIMEDOUT&&sc.dma&&sc.dma->published);reboot_fixture(&sc);
 init(&sc);same_sequence=true;CHECK(de352_run(&sc)==ETIMEDOUT&&sc.dma&&sc.dma->published);reboot_fixture(&sc);
 init(&sc);memory_fault_call=3;CHECK(de352_run(&sc)==EIO&&sc.dma&&sc.dma->published&&sc.memory.valid==0&&ccu_faults==1);reboot_fixture(&sc);
 init(&sc);clocks[1][0]=0;CHECK(de352_run(&sc)==EBUSY&&sc.memory.version==1&&sc.memory.valid==1&&sc.memory.clocks[1][0]==0);
 struct sysctlnode memnode={&sc,sizeof(sc.memory)};CHECK(de352_sysctl_memory(&memnode,NULL)==0);CHECK(de352_sysctl_memory(&memnode,&sc)==EROFS);
 init(&sc);read_fault_region=3;read_fault_reg=0x414;CHECK(de352_run(&sc)==EIO&&sc.memory.valid==1&&sc.memory.iommu[0][0]==0&&sc.memory.nsi[0][0]==0);
 init(&sc);de352_provider=&sc;struct sysctlnode n={&sc.stage,sizeof(sc.stage)};u_int stage=2;CHECK(de352_sysctl(&n,&stage)==EINVAL&&writes==0);stage=1;CHECK(de352_sysctl(&n,&stage)==0&&sc.result==0);CHECK(de352_sysctl(&n,&stage)==0&&sc.result==0);reboot_fixture(&sc);
 managed_checks();
 scanout_checks();video_update_checks();plane_disable_checks();output_stop_checks();no_sink_checks();
 printf("A733 DE3.52 native coordinator: %u checks passed\n",checks);return 0;
}
