/* SPDX-License-Identifier: BSD-2-Clause */
/* Origin: EmberBSD; AI-assisted actual-source native output adapter checks. */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <time.h>

typedef unsigned u_int;
typedef uintptr_t bus_addr_t;
typedef size_t bus_size_t;
typedef unsigned bus_space_handle_t;
typedef void *bus_space_tag_t;
typedef void *device_t;
typedef void *cfdata_t;
struct clk { int value; };
struct fdtbus_regulator { unsigned rail; };
struct syscon { unsigned locked; };
struct device_compatible_entry { const char *compat; };
struct fdt_attach_args { int faa_phandle; bus_space_tag_t faa_bst; };
#define DEVICE_COMPAT_EOL { .compat = NULL }
#define CTASSERT(c) _Static_assert(c, #c)
#ifndef __BIT
#define __BIT(n) (UINT32_C(1) << (n))
#endif
#ifndef __arraycount
#define __arraycount(a) (sizeof(a) / sizeof((a)[0]))
#endif
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define container_of(p,t,m) ((t *)((char *)(p) - offsetof(t,m)))
#define BUS_SPACE_BARRIER_WRITE 2
#define I2C_OP_READ_WITH_STOP 1
#define DDC_ADDR 0x50
#ifndef be32toh
#define be32toh(x) __builtin_bswap32(x)
#endif
#define CFATTACH_DECL_NEW(n,s,m,a,d,r)
#define DRM_MODE_FLAG_PHSYNC 1
#define DRM_MODE_FLAG_NHSYNC 2
#define DRM_MODE_FLAG_PVSYNC 4
#define DRM_MODE_FLAG_NVSYNC 8
#define MUTEX_DEFAULT 0
#define IPL_VM 6
#define FDT_INTR_MPSAFE 1
typedef struct { int held, ipl, init; } kmutex_t;
typedef struct { bool initialized; } kcondvar_t;

static unsigned checks;
#define CHECK(c) do { checks++; if (!(c)) { \
 fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); abort(); } } while (0)
#include "sun60i_a733_output.h"
#include "sun60i_a733_hdmi_phy.h"
#include "sun60i_a733_tv0.h"
#include "sun60i_a733_ccu.h"
#include "sunxi_rtcvar.h"
#include "videomode.h"
#include "edidvar.h"
#include "sun60i_a733_output.c"
#include "sun60i_a733_hdmi_plan.c"

struct drm_display_mode {
 int clock, crtc_clock, hdisplay, crtc_hdisplay, hsync_start, crtc_hsync_start;
 int hsync_end, crtc_hsync_end, htotal, crtc_htotal, vdisplay, crtc_vdisplay;
 int vsync_start, crtc_vsync_start, vsync_end, crtc_vsync_end, vtotal, crtc_vtotal;
 unsigned flags;
};
struct dwhdmi_softc {
 bool sc_native_initialized;
 device_t sc_dev;
 bus_space_tag_t sc_bst;
 bus_space_handle_t sc_bsh;
 u_int sc_reg_width, sc_scl_hcnt, sc_scl_lcnt;
 int sc_io_error;
 void *sc_ic;
 int (*sc_read)(struct dwhdmi_softc *, bus_size_t, uint8_t *);
 int (*sc_write)(struct dwhdmi_softc *, bus_size_t, uint8_t);
};
static const int owner_cookie;
static struct clk clock_de0;
static struct syscon syscfg;
static struct fdtbus_regulator rails[2] = {{0}, {1}};
static struct dwhdmi_softc *ddc_dw;
static unsigned calls, fail, reads, writes, maps, unmaps, clock_puts, faults, releases;
static unsigned map_failure, wrong_node, bad_range, missing_property, reject_syscfg;
static unsigned syscfg_writes, rail_voltage[2], rail_enabled[2], bad_name;
static void (*voltage_delay_hook)(void);
static bool retained, ccu_hdmi, ccu_tv0, dw_started, tv_started, registered;
static bool dcxo_drift, hpd_loss, hpd_after_ddc, ddc_io_error;
static unsigned transient_step;
static uint32_t sfr_hz, sysreg[2], core8[0x8000], top[17], tvregs[0x341/4+1], vo1[9];
static uint32_t power_cells[2];
static unsigned event[512], events;
static int step(unsigned id) { CHECK(events < 512);event[events++]=id;calls++;return id==transient_step?EAGAIN:calls==fail?EIO:0; }
static void *device_private(device_t dev) { return dev; }
static void aprint_naive(const char *s) { (void)s; }
static void aprint_normal(const char *s) { (void)s; }
static void aprint_error_dev(device_t d,const char *s,...) { (void)d;(void)s; }
static void delay(unsigned n) { CHECK(n>0); }
static void clk_put(struct clk *c) { CHECK(c==&clock_de0);clock_puts++; }
static int of_compatible_match(int node,const struct device_compatible_entry *t)
{
 const char *value=node==1?"allwinner,sun60i-a733-hdmi":node==2?"allwinner,sun60i-a733-pck-600":node==3?"allwinner,sun60i-a733-rtc":node==4?"syscon":node==8?"x-powers,axp8191":"invalid";
 return wrong_node==(unsigned)node?0:strcmp(value,t[0].compat)==0;
}
static bool of_hasprop(int node,const char *name)
{ CHECK(node==1);return missing_property != (strcmp(name,"netbsd,consumer-managed-power")==0?1u:2u); }
static int fdtbus_get_reg(int node,unsigned index,bus_addr_t *address,bus_size_t *size)
{ CHECK(index==0);*address=node==2?0x07060000:node==3?0x07090000:0x03000000;*size=node==2?0xb000:node==3?0x400:0x1000;if(bad_range==(unsigned)node)(*address)++;return 0; }
static int fdtbus_get_reg_byname(int node,const char *name,bus_addr_t *address,bus_size_t *size)
{ CHECK(node==1);*address=strcmp(name,"hdmi")==0?0x05520000:strcmp(name,"vo1")==0?0x05510000:0x05730000;*size=strcmp(name,"hdmi")==0?0x100000:0x1000;if(bad_range==1)(*size)--;return 0; }
static int fdtbus_get_phandle(int node,const char *name)
{ CHECK(node==1);return strcmp(name,"netbsd,dcxo-source")==0?3:strcmp(name,"syscon")==0?4:strcmp(name,"vdd08-supply")==0?5:6; }
static int fdtbus_get_phandle_from_native(uint32_t v) { return (int)v; }
static const void *fdtbus_get_prop(int node,const char *name,int *len)
{ CHECK(node==1&&strcmp(name,"power-domains")==0);*len=8;return power_cells; }
static const char *fdtbus_get_string(int node,const char *name)
{ CHECK(strcmp(name,"regulator-name")==0);return bad_name==(unsigned)node?"wrong":node==5?"dcdc2":"cldo2"; }
static int OF_parent(int node) { return node==5||node==6?7:node==7?8:0; }
static struct clk *fdtbus_clock_get(int node,const char *name)
{ CHECK(node==1&&strcmp(name,"de0")==0);return &clock_de0; }
static struct syscon *fdtbus_syscon_acquire(int node,const char *name)
{ CHECK(node==1&&strcmp(name,"syscon")==0);return &syscfg; }
static struct fdtbus_regulator *fdtbus_regulator_acquire(int node,const char *name)
{ CHECK(node==1&&retained);if(step(3))return NULL;return &rails[strcmp(name,"vdd08-supply")==0?0:1]; }
static int fdtbus_regulator_is_enabled(struct fdtbus_regulator *r,bool *out)
{ int e=step(4);if(!e)*out=rail_enabled[r->rail]!=0;return e; }
static int fdtbus_regulator_get_voltage(struct fdtbus_regulator *r,u_int *out)
{
	int error = step(5);
	if (voltage_delay_hook != NULL)
		voltage_delay_hook();
	if (error == 0)
		*out = rail_voltage[r->rail];
	return error;
}
int sunxi_rtc_dcxo_query(int node,struct sunxi_rtc_dcxo_state *out)
{ CHECK(node==3);int e=step(2);if(!e)*out=(struct sunxi_rtc_dcxo_state){{0x183fb0f7,0x183fb0f7},dcxo_drift?24000000:26000000};return e; }
int sun60i_a733_ccu_display_ready(struct clk *c,const void *owner)
{ CHECK(c==&clock_de0&&owner==&owner_cookie&&retained);return step(1); }
int sun60i_a733_ccu_display_fault(struct clk *c,const void *owner,int error)
{ CHECK(c==&clock_de0&&owner==&owner_cookie&&retained&&error);faults++;return 0; }
int sun60i_a733_ccu_display_begin_hdmi(struct clk *c,const void *owner)
{ CHECK(c==&clock_de0&&owner==&owner_cookie&&retained&&!ccu_hdmi);int e=step(6);if(!e)ccu_hdmi=true;return e; }
int sun60i_a733_ccu_display_begin_tv0(struct clk *c,const void *owner)
{ CHECK(c==&clock_de0&&owner==&owner_cookie&&retained&&ccu_hdmi&&!ccu_tv0);int e=step(7);if(!e)ccu_tv0=true;return e; }
int sun60i_a733_ccu_display_hdmi_clock_state(struct clk *c,const void *owner,struct sun60i_a733_display_hdmi_clock *out)
{ CHECK(c==&clock_de0&&owner==&owner_cookie&&retained&&ccu_hdmi);int e=step(8);if(!e)*out=(struct sun60i_a733_display_hdmi_clock){0,1,sfr_hz};return e; }
static int bus_space_map(bus_space_tag_t t,bus_addr_t a,bus_size_t size,int flags,bus_space_handle_t *out)
{ (void)t;(void)flags;CHECK(size==(a==0x05520000?0x100000u:0x1000u));maps++;if(maps==map_failure)return ENOMEM;*out=a==0x05520000?1:a==0x05510000?2:3;return 0; }
static void bus_space_unmap(bus_space_tag_t t,bus_space_handle_t h,bus_size_t size)
{ (void)t;CHECK(h>=1&&h<=3&&size==(h==1?0x100000u:0x1000u));unmaps++; }
static int bus_space_peek_1(bus_space_tag_t t,bus_space_handle_t h,bus_size_t off,uint8_t *out)
{ (void)t;CHECK(retained&&ccu_hdmi&&h==1&&off<0x8000);reads++;int e=step(9);if(!e)*out=off==0x3004?(hpd_loss?0:3):core8[off];return e; }
static int bus_space_poke_1(bus_space_tag_t t,bus_space_handle_t h,bus_size_t off,uint8_t value)
{ (void)t;CHECK(retained&&ccu_hdmi&&h==1&&off<0x8000);writes++;int e=step(10);core8[off]=value;return e; }
static int bus_space_peek_4(bus_space_tag_t t,bus_space_handle_t h,bus_size_t off,uint32_t *out)
{ (void)t;CHECK(retained&&ccu_hdmi&&off%4==0);reads++;int e=step(11);if(!e){if(h==1){CHECK(off>=0xe0000&&off<=0xe0040);*out=top[(off-0xe0000)/4];}else if(h==2){CHECK(off==0||off==0x20);*out=vo1[off/4];}else{CHECK(h==3&&ccu_tv0&&off<=0x340);*out=tvregs[off/4];}}return e; }
static int bus_space_poke_4(bus_space_tag_t t,bus_space_handle_t h,bus_size_t off,uint32_t value)
{ (void)t;CHECK(retained&&ccu_hdmi&&off%4==0);writes++;int e=step(12);if(h==1){CHECK(off>=0xe0000&&off<=0xe0040);top[(off-0xe0000)/4]=value;}else if(h==2){CHECK(off==0||off==0x20);vo1[off/4]=value;}else{CHECK(h==3&&ccu_tv0&&off<=0x340);tvregs[off/4]=value;}return e; }
static void bus_space_barrier(bus_space_tag_t t,bus_space_handle_t h,bus_size_t off,bus_size_t size,int flags)
{ (void)t;(void)off;CHECK(h>=1&&h<=3&&(size==1||size==4)&&flags==BUS_SPACE_BARRIER_WRITE); }
static void syscon_lock(struct syscon *s) { CHECK(s==&syscfg&&!s->locked);s->locked=1; }
static void syscon_unlock(struct syscon *s) { CHECK(s==&syscfg&&s->locked);s->locked=0; }
static uint32_t syscon_read_4(struct syscon *s,bus_size_t off)
{ CHECK(s->locked&&retained&&(off==0x160||off==0x164));reads++;return sysreg[(off-0x160)/4]; }
static void syscon_write_4(struct syscon *s,bus_size_t off,uint32_t value)
{ CHECK(s->locked&&retained&&(off==0x160||off==0x164));writes++;syscfg_writes++;if(syscfg_writes!=reject_syscfg)sysreg[(off-0x160)/4]=value; }
int sun60i_a733_hdmi_hpd_prepare(struct sun60i_a733_hdmi_phy *p)
{ int e=p->io->ready(p->io->arg,p->owner);if(!e)e=step(13);if(!e)e=p->io->write(p->io->arg,A733_HDMI_CORE8,0x3000,0x16);if(!e)p->hpd_prepared=true;return e; }
int sun60i_a733_hdmi_phy_prepare(struct sun60i_a733_hdmi_phy *p,uint32_t dcxo,uint32_t pixel)
{ CHECK(p->hpd_prepared&&dcxo==26000000&&pixel==108000000);int e=p->io->ready(p->io->arg,p->owner);if(!e)e=step(14);if(!e)e=p->io->write(p->io->arg,A733_HDMI_TOP32,0x20,0xe80c3500);if(!e)p->phy_prepared=true;return e; }
int sun60i_a733_hdmi_phy_observe(struct sun60i_a733_hdmi_phy *p)
{ CHECK(p->phy_prepared);int e=p->io->ready(p->io->arg,p->owner);return e?e:step(15); }
int sun60i_a733_tv0_route(struct sun60i_a733_tv0 *p)
{ int e=p->io->ready(p->io->arg,p->owner);if(!e)e=step(16);if(!e)e=p->io->write(p->io->arg,A733_VO1_REGS,0x20,0x10100000);if(!e)p->routed=true;return e; }
int sun60i_a733_tv0_prepare(struct sun60i_a733_tv0 *p,const struct sun60i_a733_output_mode *mode,enum sun60i_a733_tv0_profile profile)
{ CHECK(p->routed&&ccu_tv0&&mode->pixel_clock_hz==108000000&&profile==A733_TV0_EXPERIMENT_VENDOR_ZERO);int e=p->io->ready(p->io->arg,p->owner);if(!e)e=step(17);if(!e)e=p->io->write(p->io->arg,A733_TV0_REGS,0x98,mode->vtotal*2);if(!e)p->prepared=true;return e; }
int sun60i_a733_tv0_start(struct sun60i_a733_tv0 *p)
{ CHECK(p->prepared&&dw_started);int e=p->io->ready(p->io->arg,p->owner);if(!e)e=step(18);if(!e)e=p->io->write(p->io->arg,A733_TV0_REGS,0x90,0x80000000);if(!e)tv_started=p->started=true;return e; }
int sun60i_a733_tv0_stop(struct sun60i_a733_tv0 *p)
{ CHECK(p->started&&tv_started&&dw_started);int e=p->io->ready(p->io->arg,p->owner);if(!e)e=step(28);if(!e)tv_started=p->started=false;return e; }
static int dwhdmi_native_stop(struct dwhdmi_softc *dw)
{ (void)dw;CHECK(!tv_started);int e=step(29);if(!e)dw_started=false;return e; }
int sun60i_a733_tv0_observe(struct sun60i_a733_tv0 *p,uint64_t *out)
{ CHECK(p->started&&tv_started);int e=p->io->ready(p->io->arg,p->owner);if(!e)e=step(19);if(!e)*out=++p->sequence;return e; }
static int dwhdmi_native_init(struct dwhdmi_softc *dw)
{ CHECK(ccu_hdmi&&!dw->sc_native_initialized);int e=step(20);if(!e){dw->sc_native_initialized=true;dw->sc_ic=dw;ddc_dw=dw;}return e; }
static int dwhdmi_native_prepare(struct dwhdmi_softc *dw,const struct drm_display_mode *m)
{ (void)dw;CHECK(m->clock==108000&&m->clock==m->crtc_clock&&m->hdisplay==1280&&m->htotal==1688&&m->vdisplay==1024&&m->vtotal==1066&&m->flags==5);return step(21); }
static int dwhdmi_native_start(struct dwhdmi_softc *dw)
{ (void)dw;int e=step(22);if(!e)dw_started=true;return e; }
static int iic_acquire_bus(void *tag,int flags) { (void)flags;CHECK(tag==ddc_dw);return step(23); }
static void iic_release_bus(void *tag,int flags) { (void)flags;CHECK(tag==ddc_dw);releases++; }
static int iic_exec(void *tag,int op,int address,const void *cmd,size_t cmdlen,void *out,size_t len,int flags)
{ (void)flags;CHECK(tag==ddc_dw&&op==I2C_OP_READ_WITH_STOP&&address==0x50&&cmdlen==1&&*(const uint8_t *)cmd==0&&len==128);CHECK(ddc_dw->sc_scl_hcnt==221&&ddc_dw->sc_scl_lcnt==245);int e=step(24);if(ddc_io_error)e=ddc_dw->sc_io_error=EFAULT;if(!e){memset(out,0,len);if(hpd_after_ddc)hpd_loss=true;}return e; }
static const struct videomode fixture_mode = {108000,1280,1328,1440,1688,1024,1025,1028,1066,5,"test"};
int edid_parse_quiet(uint8_t *data,struct edid_info *out)
{ (void)data;CHECK(out->edid_nmodes==0);if(step(25))return -1;out->edid_modes[0]=fixture_mode;out->edid_modes[0].dot_clock=74250;out->edid_modes[1]=fixture_mode;out->edid_nmodes=2;out->edid_preferred_mode=&out->edid_modes[0];return 0; }
int sun60i_a733_tv0_observe_count(struct sun60i_a733_tv0 *p,uint64_t count,uint64_t *out)
{ CHECK(p->started&&tv_started);int e=p->io->ready(p->io->arg,p->owner);if(!e)e=step(27);if(e)return e;p->observe_valid=0x68;p->observe_gint0=tvregs[1];p->observe_gctl=tvregs[0x90/4];p->observe_debug=tvregs[0xfc/4];if(count<p->sequence)return EIO;if(count==p->sequence)return ENOENT;p->sequence=count;*out=count;return 0; }
static bool intr_present;
static unsigned intr_establish, intr_disestablish, irq_reads, irq_writes, cb_calls;
static unsigned line_writes;
static uint32_t line_value;
static int line_trim;
int sun60i_a733_output_line_trim(void) { return line_trim; }
static int (*intr_fn)(void *);
static void *intr_arg;
static uint64_t cb_sequence;
static int intr_cookie;
static kmutex_t *cb_lock;
static void mutex_init(kmutex_t *m,int type,int ipl) { CHECK(type==MUTEX_DEFAULT&&ipl==IPL_VM);m->held=0;m->ipl=ipl;m->init=1; }
static void mutex_spin_enter(kmutex_t *m) { CHECK(m->init&&m->ipl==IPL_VM&&!m->held);m->held=1; }
static void mutex_spin_exit(kmutex_t *m) { CHECK(m->held);m->held=0; }
static void mutex_enter(kmutex_t *m) { mutex_spin_enter(m); }
static void mutex_exit(kmutex_t *m) { mutex_spin_exit(m); }

static uint64_t now_ns;
static unsigned cv_waits, cv_signals;
static void (*cv_wait_hook)(void);

static void cv_init(kcondvar_t *cv, const char *name)
{ CHECK(!cv->initialized && name != NULL); cv->initialized = true; }
static void cv_destroy(kcondvar_t *cv)
{ CHECK(cv->initialized); cv->initialized = false; }
static void cv_signal(kcondvar_t *cv)
{ CHECK(cv->initialized); cv_signals++; }
static void nanouptime(struct timespec *now)
{ now->tv_sec = now_ns / 1000000000; now->tv_nsec = now_ns % 1000000000; }
static int tstohz(const struct timespec *ts)
{ return ts->tv_sec * 100 + (ts->tv_nsec + 9999999) / 10000000; }
static int cv_timedwait(kcondvar_t *cv, kmutex_t *m, int ticks)
{
	CHECK(cv->initialized && m->held && ticks > 0);
	cv_waits++;
	mutex_spin_exit(m);
	if (cv_wait_hook != NULL)
		cv_wait_hook();
	else
		now_ns += (uint64_t)ticks * 10000000;
	mutex_spin_enter(m);
	return cv_wait_hook != NULL ? 0 : EWOULDBLOCK;
}
static const char *device_xname(device_t d) { (void)d;return "sun60ihdmi0"; }
static void aprint_normal_dev(device_t d,const char *s,...) { (void)d;(void)s; }
static void *fdtbus_intr_establish_xname(int node,unsigned index,int ipl,int flags,int (*fn)(void *),void *arg,const char *name)
{ CHECK(node==1&&index==0&&ipl==IPL_VM&&flags==FDT_INTR_MPSAFE&&fn&&arg&&strcmp(name,"sun60ihdmi0")==0);intr_establish++;if(!intr_present)return NULL;intr_fn=fn;intr_arg=arg;return &intr_cookie; }
static void fdtbus_intr_disestablish(int node,void *ih) { CHECK(node==1&&ih==&intr_cookie);intr_disestablish++; }
static uint32_t bus_space_read_4(bus_space_tag_t t,bus_space_handle_t h,bus_size_t off)
{ (void)t;CHECK(h==3&&off==4&&ccu_tv0);irq_reads++;return tvregs[1]; }
static void bus_space_write_4(bus_space_tag_t t,bus_space_handle_t h,bus_size_t off,uint32_t v)
{ (void)t;CHECK(h==3&&(off==4||off==0xa0)&&ccu_tv0);
 if(off==0xa0){line_writes++;line_value=v;return;}irq_writes++;tvregs[1]=(v&UINT32_C(0x5f000000))|(tvregs[1]&v&UINT32_C(0x5f00)); }
static void
consumer(void *arg, uint64_t sequence, const struct sun60i_a733_irq_window *window)
{
	CHECK(arg == &cb_sequence && cb_lock != NULL && cb_lock->held);
	CHECK(window != NULL && window->blank_line != NULL);
	cb_calls++;
	cb_sequence = sequence;
}
int sun60i_a733_output_register(int node,const struct sun60i_a733_output_ops *ops,void *arg)
{ CHECK(node==1&&ops&&arg);int e=step(26);if(!e)registered=true;return e; }
#include "sun60i_a733_hdmi_fdt.c"

static struct sun60i_a733_hdmi_softc sc;
static void fixture(void)
{
 memset(&sc,0,sizeof(sc));memset(core8,0,sizeof(core8));memset(top,0,sizeof(top));memset(tvregs,0,sizeof(tvregs));memset(vo1,0,sizeof(vo1));
 calls=fail=reads=writes=maps=unmaps=clock_puts=faults=releases=0;
 map_failure=wrong_node=bad_range=missing_property=reject_syscfg=syscfg_writes=bad_name=events=0;
 hpd_after_ddc=ddc_io_error=false;transient_step=0;
 now_ns=cv_waits=cv_signals=0;cv_wait_hook=NULL;
 retained=true;ccu_hdmi=ccu_tv0=dw_started=tv_started=registered=dcxo_drift=hpd_loss=false;
 line_trim=0;line_writes=line_value=0;
 intr_present=false;intr_establish=intr_disestablish=irq_reads=irq_writes=cb_calls=0;intr_fn=NULL;intr_arg=NULL;cb_sequence=0;
 rail_voltage[0]=800000;rail_voltage[1]=1800000;rail_enabled[0]=rail_enabled[1]=1;
 syscfg.locked=0;sysreg[0]=0xa5a505a5;sysreg[1]=0xa5a5a5a5;sfr_hz=24000000;
 power_cells[0]=__builtin_bswap32(2);power_cells[1]=__builtin_bswap32(10);
}
static void attach(void)
{ struct fdt_attach_args fa={1,NULL};CHECK(sun60i_a733_hdmi_match(NULL,NULL,&fa)!=0);sun60i_a733_hdmi_attach(NULL,&sc,&fa); }
static int pipeline(struct sun60i_a733_output_mode *mode,uint64_t *sequence)
{ int e=native_get_mode(&sc,&owner_cookie,mode);if(!e)e=native_prepare(&sc,&owner_cookie,mode);if(!e)e=native_start(&sc,&owner_cookie);if(!e)e=native_observe(&sc,&owner_cookie,sequence);return e; }
static void adapter_access_checks(void)
{
 struct sun60i_a733_output_mode mode;
 uint64_t sequence;
 uint32_t value;
 uint8_t byte;
 unsigned before;
 int error;

 for (unsigned which=0;which<5;which++) {
  for (unsigned reject=0;reject<2;reject++) {
   fixture();attach();CHECK(pipeline(&mode,&sequence)==0);
   calls=events=0;fail=reject;value=0x12345678;byte=0x42;before=reads;
   sc.trace.version = sc.trace.valid = 1;
   sc.trace.read_value = 0x11223344;
   sc.trace.read_valid = 1;
   core8[2]=0xa5;top[16]=0x11223344;vo1[0]=0x55667788;tvregs[0x340/4]=0x99aabbcc;
   switch(which) {
   case 0: error=native_phy_read(&sc,A733_HDMI_CORE8,2,&value);break;
   case 1: error=native_phy_read(&sc,A733_HDMI_TOP32,0x40,&value);break;
   case 2: error=native_tv_read(&sc,A733_VO1_REGS,0,&value);break;
   case 3: error=native_tv_read(&sc,A733_TV0_REGS,0x340,&value);break;
   default: error=native_dw_read(&sc.dw,2,&byte);break;
   }
   CHECK(reads==before+1&&calls==1);
   CHECK(sc.trace.read_valid == (reject ? 0U : 1U));
   CHECK(sc.trace.read_space == (which == 1 ? A733_OUTPUT_IO_TOP32 :
       which == 2 ? A733_OUTPUT_IO_VO1 : which == 3 ? A733_OUTPUT_IO_TV0 :
       A733_OUTPUT_IO_CORE8));
   if (reject)
    CHECK(sc.trace.read_value == 0);
   if(reject) CHECK(error==EFAULT&&value==0x12345678&&byte==0x42&&sc.fault==EFAULT);
   else {
    const uint32_t expected[]={0xa5,0x11223344,0x55667788,0x99aabbcc};
    CHECK(error==0&&sc.fault==0);
    if(which<4)CHECK(value==expected[which]);else CHECK(byte==0xa5);
   }
  }
 }
 fixture();attach();CHECK(pipeline(&mode,&sequence)==0);
 CHECK(native_dw_write(&sc.dw,2,0x7a)==0&&core8[2]==0x7a);
 calls=events=0;fail=1;CHECK(native_dw_write(&sc.dw,3,0x7b)==EFAULT&&core8[3]==0x7b);
 before=writes;CHECK(native_dw_write(&sc.dw,4,0)==EFAULT&&writes==before);
 fixture();attach();fail=1;CHECK(native_phy_read(&sc,A733_HDMI_CORE8,0,&value)==EACCES&&reads==0);
 fixture();fail=1;attach();CHECK(!registered&&maps==3&&unmaps==3&&clock_puts==1&&reads==0&&writes==0);
}

static void
prepare_trace_checks(void)
{
	static const struct { unsigned count; uint32_t phase; } groups[] = {
		{ 6, A733_OUTPUT_PREPARE_READY },
		{ 8, A733_OUTPUT_PREPARE_PHY },
		{ 1, A733_OUTPUT_PREPARE_TV0_CLOCK },
		{ 8, A733_OUTPUT_PREPARE_TV0_TIMING },
		{ 1, A733_OUTPUT_PREPARE_DW },
		{ 6, A733_OUTPUT_PREPARE_FINAL_READY }
	};
	struct sun60i_a733_output_mode mode;
	struct sun60i_a733_output_trace trace, saved, zero = { 0 };
	struct sun60i_a733_hdmi_phy_trace phy, phy_zero = { 0 };
	uint32_t value;
	unsigned n = 0, old_calls, old_reads, old_writes;

	fixture();
	attach();
	memset(&trace, 0xa5, sizeof(trace));
	native_cached_trace(&sc, &trace);
	CHECK(memcmp(&trace, &zero, sizeof(trace)) == 0);
	memset(&phy, 0xa5, sizeof(phy));
	native_cached_phy_trace(&sc, &phy);
	CHECK(memcmp(&phy, &phy_zero, sizeof(phy)) == 0);
	sc.phy.trace = (struct sun60i_a733_hdmi_phy_trace){
	    1, 15, 4, 14, 0x8160, 0x160, 2
	};
	old_calls = calls;
	old_reads = reads;
	old_writes = writes;
	native_fault(&sc, &owner_cookie, EIO);
	native_cached_phy_trace(&sc, &phy);
	CHECK(memcmp(&phy, &sc.phy.trace, sizeof(phy)) == 0);
	CHECK(calls == old_calls && reads == old_reads && writes == old_writes);
	for (unsigned g = 0; g < __arraycount(groups); g++) {
		for (unsigned i = 0; i < groups[g].count; i++) {
			fixture();
			attach();
			CHECK(native_get_mode(&sc, &owner_cookie, &mode) == 0);
			calls = events = 0;
			fail = ++n;
			CHECK(native_prepare(&sc, &owner_cookie, &mode) != 0);
			CHECK(calls == n && sc.trace.version == 1);
			CHECK(sc.trace.valid == 3 && sc.trace.done == 0);
			CHECK(sc.trace.phase == groups[g].phase);
			CHECK(sc.trace.result == (uint32_t)sc.fault);
			saved = sc.trace;
			old_calls = calls;
			old_reads = reads;
			old_writes = writes;
			native_fault(&sc, &owner_cookie, EINVAL);
			for (unsigned j = 0; j < 3; j++) {
				native_cached_trace(&sc, &trace);
				CHECK(memcmp(&trace, &saved, sizeof(trace)) == 0);
			}
			CHECK(calls == old_calls && reads == old_reads);
			CHECK(writes == old_writes);
		}
	}
	fixture();
	attach();
	CHECK(native_get_mode(&sc, &owner_cookie, &mode) == 0);
	calls = events = 0;
	CHECK(native_prepare(&sc, &owner_cookie, &mode) == 0);
	CHECK(calls == n && sc.trace.phase == A733_OUTPUT_PREPARE_DONE);
	CHECK(sc.trace.valid == 3 && sc.trace.done == 1 && sc.trace.result == 0);
	saved = sc.trace;
	old_calls = calls;
	old_reads = reads;
	old_writes = writes;
	for (unsigned i = 0; i < 3; i++) {
		native_cached_trace(&sc, &trace);
		CHECK(memcmp(&trace, &saved, sizeof(trace)) == 0);
	}
	CHECK(calls == old_calls && reads == old_reads && writes == old_writes);
	native_fault(&sc, &owner_cookie, EIO);
	CHECK(sc.fault == EIO);
	native_cached_trace(&sc, &trace);
	CHECK(memcmp(&trace, &saved, sizeof(trace)) == 0);
	/* Faulting reads keep the caller's value and invalidate cached data. */
	fixture();
	attach();
	CHECK(native_get_mode(&sc, &owner_cookie, &mode) == 0);
	sc.trace.version = sc.trace.valid = 1;
	sc.trace.read_value = 0x12345678;
	sc.trace.read_valid = 1;
	calls = events = 0;
	fail = 1;
	value = 0xabcdef01;
	CHECK(native_phy_read(&sc, A733_HDMI_TOP32, 0x20, &value) == EFAULT);
	CHECK(value == 0xabcdef01 && sc.trace.read_valid == 0);
	CHECK(sc.trace.read_value == 0 && sc.trace.read_reg == 0x20);
	CHECK(sc.trace.read_space == A733_OUTPUT_IO_TOP32);
}

static void
stop_restart_checks(void)
{
	struct sun60i_a733_output_mode mode;
	uint64_t sequence = 0;
	unsigned count;

	fixture(); intr_present = true; attach();
	CHECK(native_get_mode(&sc, &owner_cookie, &mode) == 0);
	CHECK(native_prepare(&sc, &owner_cookie, &mode) == 0);
	CHECK(native_start(&sc, &owner_cookie) == 0);
	/* A pending unobserved count must not be reused after restart. */
	tvregs[1] = UINT32_C(0x40004000);
	CHECK(intr_fn(&sc) == 1 && sc.irq_sequence == 1);
	CHECK(sc.tv.sequence == 0);
	calls = 0;
	CHECK(native_stop(&sc, &owner_cookie) == 0);
	count = calls;
	CHECK(sc.tv.sequence == 1);
	CHECK(!sc.irq_armed && !sc.irq_hw && !tv_started && !dw_started);
	CHECK(sc.tv.prepared && !sc.tv.started && retained);
	CHECK(native_start(&sc, &owner_cookie) == 0);
	CHECK(sc.irq_armed && sc.irq_hw && tv_started && dw_started);
	tvregs[1] = UINT32_C(0x40004000);
	CHECK(intr_fn(&sc) == 1);
	CHECK(native_observe(&sc, &owner_cookie, &sequence) == 0 && sequence == 2);
	for (unsigned failure = 1; failure <= count; failure++) {
		fixture(); intr_present = true; attach();
		CHECK(native_get_mode(&sc, &owner_cookie, &mode) == 0);
		CHECK(native_prepare(&sc, &owner_cookie, &mode) == 0);
		CHECK(native_start(&sc, &owner_cookie) == 0);
		calls = 0; fail = failure;
		CHECK(native_stop(&sc, &owner_cookie) != 0);
		CHECK(sc.fault != 0 && !sc.irq_armed && retained);
		CHECK(native_start(&sc, &owner_cookie) == sc.fault);
	}
}

static void
line_trim_checks(void)
{
	static const struct { int trim; unsigned writes; } steps[] = {
		{ 0, 0 }, { 3, 1 }, { 3, 1 }, { -2, 2 }, { -2, 2 }, { 0, 3 }
	};
	struct sun60i_a733_output_mode mode;

	fixture(); intr_present = true; attach();
	CHECK(native_get_mode(&sc, &owner_cookie, &mode) == 0);
	CHECK(native_prepare(&sc, &owner_cookie, &mode) == 0);
	CHECK(native_start(&sc, &owner_cookie) == 0);
	for (unsigned i = 0; i < __arraycount(steps); i++) {
		line_trim = steps[i].trim;
		tvregs[1] = UINT32_C(0x40004000);
		CHECK(intr_fn(&sc) == 1 && line_writes == steps[i].writes);
		/* htotal 1688 and hsync_start 1328: the back interval stays. */
		if (line_writes != 0)
			CHECK(line_value == (((uint32_t)(1687 + line_trim) << 16) |
			    359));
	}
	/* No pending vblank, or a disarmed handler: no write. */
	line_trim = 5;
	tvregs[1] = UINT32_C(0x40000000);
	CHECK(intr_fn(&sc) == 0 && line_writes == 3);
	native_fault(&sc, &owner_cookie, EIO);
	tvregs[1] = UINT32_C(0x40004000);
	CHECK(intr_fn(&sc) == 1 && line_writes == 3);
}

static void
irq_checks(void)
{
	struct sun60i_a733_output_mode mode;
	uint64_t sequence = 0;

	/* Without an interrupt property the provider stays polled. */
	fixture(); attach();
	CHECK(registered && intr_establish == 1 && sc.ih == NULL);
	CHECK(native_set_vblank_handler(&sc, &owner_cookie, consumer,
	    &cb_sequence) == EBUSY);
	CHECK(native_get_mode(&sc, &owner_cookie, &mode) == 0);
	CHECK(native_set_vblank_handler(&sc, &owner_cookie, consumer,
	    &cb_sequence) == EOPNOTSUPP);
	/* The handler does no MMIO before the started output proved clocks. */
	fixture(); intr_present = true; attach();
	CHECK(registered && sc.ih == &intr_cookie && intr_arg == &sc);
	CHECK(intr_fn(&sc) == 0 && irq_reads == 0 && irq_writes == 0);
	CHECK(native_get_mode(&sc, &owner_cookie, &mode) == 0);
	CHECK(native_prepare(&sc, &owner_cookie, &mode) == 0);
	CHECK(intr_fn(&sc) == 0 && irq_reads == 0);
	CHECK(native_start(&sc, &owner_cookie) == 0);
	CHECK(sc.irq_hw && sc.irq_armed && sc.irq_sequence == 0);
	CHECK(native_observe(&sc, &owner_cookie, &sequence) == ENOENT);
	CHECK(native_set_vblank_handler(&sc, &cb_sequence, consumer,
	    &cb_sequence) == EBUSY);
	cb_lock = &sc.intr_lock;
	CHECK(native_set_vblank_handler(&sc, &owner_cookie, consumer,
	    &cb_sequence) == 0);
	/* Enabled and pending: acknowledge, count and call back once. */
	for (unsigned i = 1; i <= 3; i++) {
		tvregs[1] = UINT32_C(0x40004100);
		CHECK(intr_fn(&sc) == 1 && !sc.intr_lock.held);
		CHECK(sc.irq_sequence == i && cb_calls == i && cb_sequence == i);
		CHECK(tvregs[1] == UINT32_C(0x40000100));
	}
	CHECK(native_observe(&sc, &owner_cookie, &sequence) == 0 && sequence == 3);
	sc.tv.underflow_pending = true;
	sc.tv.underflow_events = 9;
	tvregs[0xfc / 4] = UINT32_C(0x10000000);
	CHECK(native_observe(&sc, &owner_cookie, &sequence) == ENOENT);
	struct sun60i_a733_output_tv0_trace trace;
	unsigned before_reads = irq_reads, before_writes = irq_writes;
	native_cached_tv0_trace(&sc, &trace);
	CHECK(irq_reads == before_reads && irq_writes == before_writes);
	CHECK(trace.raw_sequence == 3 && trace.valid == 0x68 &&
	    trace.irq_mode == 1 && trace.gint0 == 0x40000100 &&
	    trace.debug == 0x10000000 && trace.underflow_events == 9 &&
	    trace.underflow_pending == 1 && trace.reserved == 0);
	/* No pending flag, or no enable: not this source. */
	tvregs[1] = UINT32_C(0x40000000);
	CHECK(intr_fn(&sc) == 0 && sc.irq_sequence == 3);
	tvregs[1] = UINT32_C(0x00004000);
	CHECK(intr_fn(&sc) == 0 && sc.irq_sequence == 3);
	/* A removed callback is not called. */
	CHECK(native_set_vblank_handler(&sc, &owner_cookie, NULL, NULL) == 0);
	CHECK(sc.vblank_fn == NULL && sc.vblank_arg == NULL);
	tvregs[1] = UINT32_C(0x40004000);
	CHECK(intr_fn(&sc) == 1 && sc.irq_sequence == 4 && cb_calls == 3);
	CHECK(native_observe(&sc, &owner_cookie, &sequence) == 0 && sequence == 4);
	/* A fault disarms. A later source is masked, not counted. */
	CHECK(native_set_vblank_handler(&sc, &owner_cookie, consumer,
	    &cb_sequence) == 0);
	native_fault(&sc, &owner_cookie, EIO);
	CHECK(sc.fault == EIO && !sc.irq_armed && !sc.intr_lock.held);
	tvregs[1] = UINT32_C(0x40004000);
	CHECK(intr_fn(&sc) == 1 && sc.irq_sequence == 4 && cb_calls == 3);
	CHECK((tvregs[1] & UINT32_C(0x40004000)) == 0);
	CHECK(intr_fn(&sc) == 0);
	CHECK(native_set_vblank_handler(&sc, &owner_cookie, consumer,
	    &cb_sequence) == EIO);
	/* A counter at its limit masks the source and stops counting. */
	fixture(); intr_present = true; attach();
	CHECK(native_get_mode(&sc, &owner_cookie, &mode) == 0);
	CHECK(native_prepare(&sc, &owner_cookie, &mode) == 0);
	CHECK(native_start(&sc, &owner_cookie) == 0);
	sc.irq_sequence = UINT64_MAX;
	tvregs[1] = UINT32_C(0x40004000);
	CHECK(intr_fn(&sc) == 1 && !sc.irq_armed && sc.irq_sequence == UINT64_MAX);
	CHECK((tvregs[1] & UINT32_C(0x40004000)) == 0);
	/* A failed start disarms. */
	fixture(); intr_present = true; attach();
	CHECK(native_get_mode(&sc, &owner_cookie, &mode) == 0);
	CHECK(native_prepare(&sc, &owner_cookie, &mode) == 0);
	calls = events = 0; fail = 4;
	CHECK(native_start(&sc, &owner_cookie) != 0 && !sc.irq_armed);
	/* Keep the first failed observation readable after the provider faults. */
	fixture(); intr_present = true; attach();
	CHECK(native_get_mode(&sc, &owner_cookie, &mode) == 0);
	CHECK(native_prepare(&sc, &owner_cookie, &mode) == 0);
	CHECK(native_start(&sc, &owner_cookie) == 0);
	tvregs[1] = 0;
	sc.tv.sequence = 1;
	CHECK(native_observe(&sc, &owner_cookie, &sequence) == EIO);
	CHECK(sc.fault == EIO && !sc.irq_armed);
	struct sun60i_a733_output_observe_trace observed = { 0 };
	native_cached_observe_trace(&sc, &observed);
	CHECK(observed.version == 1 && observed.valid == 3 &&
	    observed.phase == A733_OBSERVE_TV0 && observed.result == EIO);
	CHECK(observed.sample_error == 0 && observed.sample.version == 1 &&
	    observed.sample.valid == 0x68 && observed.sample.words[3] == 0 &&
	    (observed.sample.words[5] & UINT32_C(0x80000000)) != 0);
	unsigned prior_reads = reads;
	native_cached_observe_trace(&sc, &observed);
	CHECK(reads == prior_reads);
	/* A registration failure removes the interrupt. */
	fixture(); intr_present = true; fail = 26 + 0; calls = 0;
	{
		unsigned n;
		for (n = 1; n < 64; n++) {
			fixture(); intr_present = true; fail = n; attach();
			if (!registered && intr_establish == 1)
				break;
		}
		CHECK(n < 64 && intr_disestablish == 1 && sc.ih == NULL);
	}
}

static void
voltage_delay_irq(void)
{
	/* One real handler invocation while slow rail validation is in flight. */
	voltage_delay_hook = NULL;
	tvregs[1] = UINT32_C(0x40004000);
	CHECK(intr_fn(&sc) == 1);
}

static void
observation_ready_checks(void)
{
	struct sun60i_a733_output_mode mode;
	uint64_t sequence = UINT64_MAX;
	unsigned first, rail_enable_calls = 0, rail_voltage_calls = 0;
	unsigned clock_calls = 0, dcxo_calls = 0, saved_reads, saved_writes;

	fixture();
	intr_present = true;
	attach();
	CHECK(native_get_mode(&sc, &owner_cookie, &mode) == 0);
	CHECK(native_prepare(&sc, &owner_cookie, &mode) == 0);
	CHECK(native_start(&sc, &owner_cookie) == 0);
	first = events;
	voltage_delay_hook = voltage_delay_irq;
	CHECK(native_observe(&sc, &owner_cookie, &sequence) == 0);
	CHECK(sequence == 1 && sc.irq_sequence == 1);
	saved_reads = reads;
	saved_writes = writes;
	unsigned saved_events = events;
	CHECK(native_sample_vblank_irq(&sc, &owner_cookie, &sequence) == 0);
	CHECK(sequence == 1 && events == saved_events &&
	    reads == saved_reads && writes == saved_writes);
	CHECK(native_sample_vblank_irq(&sc, &sequence, &sequence) == EBUSY);
	CHECK(!sc.observing_ready && voltage_delay_hook == NULL);
	for (unsigned i = first; i < events; i++) {
		switch (event[i]) {
		case 1: clock_calls++; break;
		case 2: dcxo_calls++; break;
		case 4: rail_enable_calls++; break;
		case 5: rail_voltage_calls++; break;
		}
	}
	CHECK(clock_calls == 1 && dcxo_calls == 1 &&
	    rail_enable_calls == 2 && rail_voltage_calls == 2);
	/* A new observation must revalidate the shared resources. */
	rail_enabled[1] = 0;
	saved_reads = reads;
	saved_writes = writes;
	CHECK(native_observe(&sc, &owner_cookie, &sequence) == EOPNOTSUPP);
	CHECK(!sc.observing_ready && reads == saved_reads && writes == saved_writes);
	/* The retained fault stops all later observation calls. */
	first = events;
	rail_enabled[1] = 1;
	CHECK(native_observe(&sc, &owner_cookie, &sequence) == EOPNOTSUPP);
	CHECK(events == first && !sc.observing_ready);
	CHECK(native_sample_vblank_irq(&sc, &owner_cookie, &sequence) ==
	    EOPNOTSUPP);
	CHECK(events == first);
}

static void
test_wait_irq(void)
{
	struct sun60i_a733_output_mode mode;
	uint64_t sequence = UINT64_MAX;
	unsigned before;

	fixture(); intr_present = true; attach();
	CHECK(native_get_mode(&sc, &owner_cookie, &mode) == 0);
	CHECK(native_prepare(&sc, &owner_cookie, &mode) == 0);
	CHECK(native_start(&sc, &owner_cookie) == 0);

	/* An IRQ before entering the waiter must not be lost. */
	voltage_delay_irq();
	CHECK(native_wait_vblank_irq(&sc, &owner_cookie, 1, 5000000,
	    &sequence) == 0 && sequence == 1 && cv_waits == 0);
	before = irq_writes;
	/* Deadline is below one tick. Return raw without performing MMIO. */
	CHECK(native_wait_vblank_irq(&sc, &owner_cookie, 2, 5000000,
	    &sequence) == 0 && sequence == 1 && cv_waits == 1 &&
	    now_ns >= 5000000 && irq_writes == before);
	CHECK(native_wait_vblank_irq(&sc, &owner_cookie, 2, now_ns,
	    &sequence) == 0 && sequence == 1 && cv_waits == 1);

	/* Only the IRQ path publishes progress while the lock is released. */
	cv_wait_hook = voltage_delay_irq;
	before = cv_signals;
	CHECK(native_wait_vblank_irq(&sc, &owner_cookie, 3, now_ns + 5000000,
	    &sequence) == 0 && sequence == 3 && cv_waits == 3 &&
	    cv_signals == before + 2);
	CHECK(native_wait_vblank_irq(&sc, &sequence, 4, now_ns + 5000000,
	    &sequence) == EBUSY && sequence == 3);

	/* Disarm on counter overflow must wake a waiter with an error. */
	sc.irq_sequence = UINT64_MAX - 1;
	CHECK(native_wait_vblank_irq(&sc, &owner_cookie, UINT64_MAX,
	    now_ns + 5000000, &sequence) == 0 && sequence == UINT64_MAX);
	voltage_delay_irq();
	CHECK(native_wait_vblank_irq(&sc, &owner_cookie, UINT64_MAX, now_ns,
	    &sequence) == EIO && sequence == UINT64_MAX);
}

int main(void)
{
 struct sun60i_a733_output_mode mode, saved;
 struct videomode bad;
 uint64_t sequence;
 unsigned count, h, l, old_reads, old_writes, old_calls;
 int error;
 fixture();attach();CHECK(registered&&maps==3&&unmaps==0&&reads==0&&writes==0);calls=events=0;
 CHECK(pipeline(&mode,&sequence)==0&&sequence==1&&mode.pixel_clock_hz==108000000);
 CHECK(sc.written&&sc.phy.phy_prepared&&sc.tv.prepared&&tv_started&&faults==0);
 CHECK(sysreg[0]==0xa5a515a5&&sysreg[1]==0x00a5a5a5);count=calls;
 for(unsigned n=1;n<=count;n++) {
  fixture();attach();calls=events=0;fail=n;memset(&mode,0x5a,sizeof(mode));saved=mode;sequence=0x1234;
  error=pipeline(&mode,&sequence);
  if(event[n-1]==24||event[n-1]==25) { /* An unreadable EDID permits a retry. */
   CHECK(error==EAGAIN&&sc.fault==0&&!sc.mode_valid&&memcmp(&mode,&saved,sizeof(mode))==0);
   fail=0;CHECK(native_get_mode(&sc,&owner_cookie,&mode)==0&&sc.mode_valid);
   continue;
  }
  if(!(error!=0&&sc.fault==error&&faults==1&&calls==n&&sequence==0x1234))
   fprintf(stderr,"failure %u: error=%d fault=%d faults=%u calls=%u sequence=%llu\n",n,error,sc.fault,faults,calls,(unsigned long long)sequence);
  CHECK(error!=0&&sc.fault==error&&faults==1&&calls==n&&sequence==0x1234);
  old_reads=reads;old_writes=writes;old_calls=calls;
  CHECK(native_get_mode(&sc,&owner_cookie,&mode)==error);
  CHECK(native_prepare(&sc,&owner_cookie,&mode)==error);
  CHECK(native_start(&sc,&owner_cookie)==error);
  CHECK(native_observe(&sc,&owner_cookie,&sequence)==error);
  native_fault(&sc,&owner_cookie,EFAULT);CHECK(sc.fault==error&&faults==1);
  CHECK(reads==old_reads&&writes==old_writes&&calls==old_calls);
  if(!sc.mode_valid)CHECK(memcmp(&mode,&saved,sizeof(mode))==0);
 }
 for(unsigned n=1;n<=3;n++){fixture();map_failure=n;attach();CHECK(!registered&&maps==n&&unmaps==n-1&&clock_puts==1&&reads==0&&writes==0);}
 for(unsigned n=2;n<=8;n++){if(n==5||n==6||n==7)continue;fixture();wrong_node=n;attach();CHECK(!registered&&maps==0&&reads==0&&writes==0);}
 for(unsigned n=1;n<=4;n++){fixture();bad_range=n;attach();CHECK(!registered&&maps==0&&reads==0&&writes==0);}
 for(unsigned n=1;n<=2;n++){fixture();missing_property=n;attach();CHECK(!registered&&maps==0&&reads==0&&writes==0);}
 for(unsigned n=5;n<=6;n++){fixture();bad_name=n;attach();CHECK(!registered&&maps==0&&reads==0&&writes==0);}
 for(unsigned n=1;n<=2;n++){fixture();attach();reject_syscfg=n;CHECK(native_get_mode(&sc,&owner_cookie,&mode)==EIO&&syscfg_writes==n&&!sc.syscfg_ready);}
 for(unsigned n=0;n<2;n++){fixture();attach();rail_enabled[n]=0;CHECK(native_get_mode(&sc,&owner_cookie,&mode)==EOPNOTSUPP&&writes==0);}
 for(unsigned n=0;n<2;n++){fixture();attach();rail_voltage[n]++;CHECK(native_get_mode(&sc,&owner_cookie,&mode)==EOPNOTSUPP&&writes==0);}
 fixture();attach();hpd_loss=true;
 mode=(struct sun60i_a733_output_mode){.pixel_clock_hz=42};
 CHECK(native_get_mode(&sc,&owner_cookie,&mode)==EAGAIN&&sc.dw.sc_ic==NULL&&sc.fault==0);
 CHECK(mode.pixel_clock_hz==42&&sc.owner==&owner_cookie&&sc.phy.hpd_prepared);
 old_writes=writes;
 transient_step=4; /* A disconnected receiver must not read either regulator. */
 CHECK(native_get_mode(&sc,&owner_cookie,&mode)==EAGAIN&&writes==old_writes&&sc.fault==0);
 transient_step=0;
 CHECK(native_get_mode(&sc,&mode,&mode)==EINVAL&&sc.fault==0);
 hpd_loss=false;CHECK(native_get_mode(&sc,&owner_cookie,&mode)==0&&sc.mode_valid);
 CHECK(mode.pixel_clock_hz==108000000&&sc.dw.sc_native_initialized);
 CHECK(native_prepare(&sc,&owner_cookie,&mode)==0&&native_start(&sc,&owner_cookie)==0);
 fixture();attach();hpd_after_ddc=true;
 mode=(struct sun60i_a733_output_mode){.pixel_clock_hz=42};
 CHECK(native_get_mode(&sc,&owner_cookie,&mode)==EAGAIN&&sc.fault==0&&!sc.mode_valid);
 CHECK(sc.dw.sc_native_initialized&&mode.pixel_clock_hz==42);
 hpd_after_ddc=hpd_loss=false;
 CHECK(native_get_mode(&sc,&owner_cookie,&mode)==0&&sc.mode_valid);
 fixture();attach();fail=0;ddc_io_error=true; /* A register error is not a sink state. */
 CHECK(native_get_mode(&sc,&owner_cookie,&mode)==EFAULT&&sc.fault==EFAULT);
 for(unsigned which=0;which<2;which++) {
  fixture();attach();transient_step=which==0?1:23;
  CHECK(native_get_mode(&sc,&owner_cookie,&mode)==EIO&&sc.fault==EIO);
  unsigned saved_calls=calls;transient_step=0;
  CHECK(native_get_mode(&sc,&owner_cookie,&mode)==EIO&&calls==saved_calls);
 }
 fixture();attach();CHECK(native_get_mode(&sc,&owner_cookie,&mode)==0);dcxo_drift=true;old_writes=writes;CHECK(native_prepare(&sc,&owner_cookie,&mode)==EBUSY&&writes==old_writes);
 fixture();attach();CHECK(native_get_mode(&sc,&owner_cookie,&mode)==0);sysreg[1]|=0x01000000;old_writes=writes;CHECK(native_prepare(&sc,&owner_cookie,&mode)==EBUSY&&writes==old_writes);
 CHECK(native_ddc_counts(24000000,&h,&l)==0&&h==221&&l==245);
 CHECK(native_ddc_counts(25000000,&h,&l)==0&&h==230&&l==256);
 CHECK(native_ddc_counts(26000000,&h,&l)==0&&h==239&&l==266);
 h=42;l=43;CHECK(native_ddc_counts(0,&h,&l)==EINVAL&&h==42&&l==43);
 CHECK(native_ddc_counts(24000000,NULL,&l)==EINVAL&&l==43);
 for(unsigned bit=4;bit<31;bit++){bad=fixture_mode;bad.flags|=1u<<bit;CHECK(native_mode(26000000,&bad,&mode)==EINVAL);}
 bad=fixture_mode;bad.dot_clock=74250;CHECK(native_mode(26000000,&bad,&mode)==EOPNOTSUPP);CHECK(native_mode(24000000,&bad,&mode)==0);
 bad=fixture_mode;bad.vtotal=bad.vdisplay+5;CHECK(native_mode(26000000,&bad,&mode)==EINVAL);
 bad=fixture_mode;bad.hsync_start=-1;CHECK(native_mode(26000000,&bad,&mode)!=0);
 CHECK(native_mode(26000000,NULL,&mode)==EINVAL);
 fixture();attach();CHECK(native_get_mode(&sc,&owner_cookie,&mode)==0);old_reads=reads;old_writes=writes;CHECK(native_phy_write(&sc,A733_HDMI_CORE8,0x8000,0)==ERANGE&&reads==old_reads&&writes==old_writes);
 adapter_access_checks();
 prepare_trace_checks();
 irq_checks();
 line_trim_checks();
 observation_ready_checks();
 test_wait_irq();
 stop_restart_checks();
 printf("A733 native HDMI adapter: %u checks passed (%u fallible calls)\n",checks,count);
 return 0;
}
