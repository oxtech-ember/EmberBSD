#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Exercise actual CO5300 parser, row, byte order and mmap boundary code."""
import argparse
import os
from pathlib import Path
import subprocess
import sys

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--source', required=True, type=Path)
p.add_argument('--host-prefix', required=True, type=Path)
p.add_argument('--work', required=True, type=Path)
a = p.parse_args()
host = a.host_prefix.resolve(strict=True)
cc = (host / 'bin/clang').resolve(strict=True)
ld = (host / 'bin' / ('ld64.lld' if sys.platform == 'darwin' else 'ld.lld')).resolve(strict=True)
if not cc.is_relative_to(host) or not ld.is_relative_to(host):
    p.error('compiler and linker must resolve within host prefix')
env = dict(os.environ, PATH=os.pathsep.join((str(host / 'bin'), str(host / 'gnu/bin'))))
src = (a.source / 'sys/dev/spi/co5300.c').read_text()
def extract(name):
    pos = src.index('\n' + name + '(')
    start = src.rfind('\nstatic ', 0, pos)
    end = src.index('\n}', pos) + 2
    return src[start + 1:end] + '\n'
prefix = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
#include <setjmp.h>
#include <stdarg.h>
#include <sys/types.h>
#include <time.h>
#define PAGE_MASK 4095
#define PROT_EXEC 4
#define BUS_SPACE_MAP_LINEAR 1
#define BUS_SPACE_MAP_CACHEABLE 2
#define CO5300_INLINE_BYTES 64
#define CO5300_DIAG_DELAYS 4
#define CO5300_MAX_HEIGHT 480
#define CO5300_ACTIVE_RATE 60
#define KM_SLEEP 0
struct co5300_row_diag { bool valid, fingerprinted; unsigned int y, rows, x, columns; uint32_t nonzero;
    bool dirty, different, sample_valid; unsigned int sample_x; uint16_t sample_raw;
    unsigned int sample_y;
    uint8_t sample_wire[2]; uint64_t raw_hash, wire_hash;
    uint16_t raw_first[4], raw_last[4]; uint8_t wire_first[8], wire_last[8]; int result; };
struct co5300_delay_diag { char phase; unsigned int command, requested_ms; int ticks;
    uint64_t elapsed_us; bool cold; };
typedef uintptr_t vaddr_t;
typedef uint64_t paddr_t;
#define MAX(a,b) ((a) > (b) ? (a) : (b))
#define MIN(a,b) ((a) < (b) ? (a) : (b))
#ifndef howmany
#define howmany(x,y) (((x) + (y) - 1) / (y))
#endif
#define __arraycount(a) (sizeof(a) / sizeof((a)[0]))
struct co5300_softc { void *sc_spi, *sc_bst, *sc_dev; unsigned int sc_width, sc_height;
    uint32_t sc_tx_width;
    uintptr_t sc_fb; size_t sc_rowbytes, sc_alloc;
    uint8_t *sc_shadow, *sc_snapshot, *sc_wire, *sc_dirty;
    int sc_lock, sc_cv; uint32_t sc_rows_changed, sc_rows_sent, sc_row_errors;
    int sc_last_error; struct co5300_row_diag sc_first_row, sc_first_nonzero_row,
        sc_latest_row; struct co5300_delay_diag sc_delays[CO5300_DIAG_DELAYS];
    unsigned int sc_delay_count; bool sc_ready, sc_stop; };
struct sysctlnode { void *sysctl_data; size_t sysctl_size; };
#define SYSCTLFN_ARGS struct sysctlnode *rnode
#define SYSCTLFN_CALL(node) node
static char status_text[4096];
static void *kmem_alloc(size_t n, int flags) { (void)flags; return malloc(n); }
static void kmem_free(void *p, size_t n) { (void)n; free(p); }
static int dt_width_present, dt_width_error;
static uint32_t dt_width_value;
static bool of_hasprop(int phandle, const char *name) {
    assert(phandle==42 && !strcmp(name,"spi-tx-bus-width"));
    return dt_width_present;
}
static int of_getprop_uint32(int phandle, const char *name, uint32_t *value) {
    assert(phandle==42 && !strcmp(name,"spi-tx-bus-width"));
    if (dt_width_error) return dt_width_error;
    *value=dt_width_value; return 0;
}
static int sysctl_lookup(struct sysctlnode *n) {
    assert(n->sysctl_size <= sizeof(status_text));
    memcpy(status_text, n->sysctl_data, n->sysctl_size); return 0;
}
struct call { uint8_t op,cmd; size_t len, wire_len; unsigned int width;
    int flags, chunks; uint8_t data[8], wire[4096]; };
static struct call calls[8]; static int ncalls, fail_call, fail_errno, delays, last_ms;
static uint16_t *mutate_fb;
#define SPI_F_ERROR 2
#define SPI_XFER_3WIRE 4
#define SPI_MODE_0 0
struct spi_chunk { struct spi_chunk *chunk_next; const uint8_t *chunk_write;
    uint8_t *chunk_read; int chunk_count; unsigned int chunk_bus_width; };
struct spi_transfer { struct spi_chunk *first; int st_flags, st_errno; };
static void spi_transfer_init(struct spi_transfer *st) { memset(st,0,sizeof(*st)); }
static void spi_chunk_init(struct spi_chunk *c, int n, const uint8_t *data, void *rx) {
    memset(c,0,sizeof(*c)); c->chunk_write=data;c->chunk_read=rx;
    c->chunk_count=n;c->chunk_bus_width=1;
}
static void spi_transfer_add(struct spi_transfer *st, struct spi_chunk *c) {
    if (!st->first) st->first=c;
    else { struct spi_chunk *last=st->first;
        while (last->chunk_next) last=last->chunk_next;
        last->chunk_next=c; }
}
static int spi_transfer(void *bus, struct spi_transfer *st) {
    (void)bus; assert(ncalls < 8); struct call *c=&calls[ncalls++];
    memset(c,0,sizeof(*c));
    struct spi_chunk *head=st->first;
    assert(head != NULL && head->chunk_write != NULL &&
        head->chunk_count >= 4 && head->chunk_bus_width == 1);
    c->op=head->chunk_write[0]; c->cmd=head->chunk_write[2];
    c->flags=st->st_flags;
    for (struct spi_chunk *chunk=head; chunk != NULL;
        chunk=chunk->chunk_next) {
        assert(c->chunks < 2 && chunk->chunk_count > 0);
        c->chunks++;
        c->width=chunk->chunk_bus_width;
        if (chunk->chunk_write != NULL) {
            assert(c->wire_len + (size_t)chunk->chunk_count <= sizeof(c->wire));
            memcpy(c->wire + c->wire_len, chunk->chunk_write,
                (size_t)chunk->chunk_count);
            c->wire_len += (size_t)chunk->chunk_count;
            if (c->chunks == 1 && chunk->chunk_count > 4)
                c->len=(size_t)chunk->chunk_count - 4;
            else if (c->chunks == 2)
                c->len=(size_t)chunk->chunk_count;
            if (c->len <= sizeof(c->data) && c->len != 0)
                memcpy(c->data, chunk->chunk_write +
                    (c->chunks == 1 ? 4 : 0), c->len);
        }
        if (chunk->chunk_read != NULL) {
            const uint8_t id[]={0x9a,0xbc,0xde};
            c->len=(size_t)chunk->chunk_count;
            for (int i=0;i<chunk->chunk_count;i++)
                chunk->chunk_read[i] = c->cmd==0x04 ? id[i] :
                    c->cmd==0x0a ? 0x11 : c->cmd==0x0c ? 0x22 : 0x33;
        }
    }
    assert(head->chunk_write[1]==0 && head->chunk_write[3]==0);
    if (mutate_fb && ncalls == 3) { mutate_fb[0]=0xffff; mutate_fb=NULL; }
    if (fail_call==ncalls) { st->st_flags|=SPI_F_ERROR;st->st_errno=fail_errno ? fail_errno : EIO; }
    return 0;
}
static void spi_wait(struct spi_transfer *st) {
    struct call *c=&calls[ncalls-1]; size_t off=0;
    for (struct spi_chunk *chunk=st->first; chunk != NULL;
        chunk=chunk->chunk_next) {
        if (chunk->chunk_write != NULL) {
            assert(memcmp(c->wire + off, chunk->chunk_write,
                (size_t)chunk->chunk_count)==0);
            off += (size_t)chunk->chunk_count;
        }
    }
    assert(off==c->wire_len);
}
static int config_calls, config_speeds[4], fail_config_call;
static int spi_configure(void *dev, void *spi, int mode, int speed) {
    (void)dev; (void)spi; assert(mode==SPI_MODE_0 && config_calls<4);
    config_speeds[config_calls++]=speed;
    return config_calls==fail_config_call ? EIO : 0;
}
static unsigned int extracts, maps;
static bool extract_ok = true;
static void *pmap_kernel(void) { return (void *)0x1234; }
static bool pmap_extract(void *p, vaddr_t va, paddr_t *pa) {
    assert(p == (void *)0x1234); extracts++;
    if (!extract_ok) return false;
    *pa = (paddr_t)va + 0x80000000; return true;
}
static paddr_t bus_space_mmap(void *tag, paddr_t pa, off_t off, int prot, int flags) {
    assert(tag == (void *)0x5678 && off == 0 && prot == 3);
    assert(flags == (BUS_SPACE_MAP_LINEAR | BUS_SPACE_MAP_CACHEABLE));
    maps++; return (pa >> 12) | 0x40000000;
}
static int hz = 1000;
static unsigned int fake_ticks;
static int expected_wait_ticks = 51;
static int getticks(void) { return (int)fake_ticks; }
static int cold = 1;
static uint64_t fake_elapsed_us;
static void getnanouptime(struct timespec *ts) {
    ts->tv_sec=(time_t)(fake_elapsed_us/1000000);
    ts->tv_nsec=(long)(fake_elapsed_us%1000000)*1000;
}
#define CO5300_RATE 20
static struct co5300_softc *worker_sc;
static jmp_buf worker_return;
static int reports, waits;
static void mutex_enter(int *p) { (void)p; }
static void mutex_exit(int *p) { (void)p; }
static void cv_wait(int *c, int *m) { (void)c; (void)m; assert(!"unexpected wait"); }
static int cv_timedwait(int *c, int *m, int ticks) {
    (void)c; (void)m; assert(ticks==expected_wait_ticks); waits++; worker_sc->sc_stop=true; return 0;
}
#define aprint_error_dev(dev, ...) ((void)(dev), reports++)
static char status_log[256];
static void aprint_normal_dev(void *dev, const char *fmt, ...) {
    (void)dev; va_list ap; va_start(ap,fmt);
    vsnprintf(status_log,sizeof(status_log),fmt,ap); va_end(ap);
}
static _Noreturn void kthread_exit(int e) { assert(e==0); longjmp(worker_return,1); }

static int kpause(const char *name, bool intr, int ticks, void *lock) {
    (void)name;(void)intr;(void)lock;delays++;last_ms=ticks;
    fake_elapsed_us += (uint64_t)ticks * 1000000 / hz; return 0;
}
'''
suffix = r'''
int main(void) {
    uint8_t init[] = {0x11,0,0,80, 0x36,2,0,5,0x12,0x34};
    struct co5300_softc sc = {0};
    bool worked;
    uint32_t selected_width;
    assert(co5300_get_tx_width(42,&selected_width)==0 && selected_width==4);
    dt_width_present=1; dt_width_value=1;
    assert(co5300_get_tx_width(42,&selected_width)==0 && selected_width==1);
    dt_width_value=4;
    assert(co5300_get_tx_width(42,&selected_width)==0 && selected_width==4);
    dt_width_value=2;
    assert(co5300_get_tx_width(42,&selected_width)==EINVAL);
    dt_width_value=0;
    assert(co5300_get_tx_width(42,&selected_width)==EINVAL);
    dt_width_error=EIO;
    assert(co5300_get_tx_width(42,&selected_width)==EINVAL);
    dt_width_error=0;
    assert(co5300_get_tx_width(42,NULL)==EINVAL);
    dt_width_present=0;
    uint8_t maxinit[1028]={0};
    assert(co5300_init_valid(maxinit,1024));
    assert(!co5300_init_valid(maxinit,0) && !co5300_init_valid(maxinit,1028));
    uint8_t maxdelay[]={0,0,0x13,0x88};
    assert(co5300_init_valid(maxdelay,sizeof(maxdelay)));
    maxdelay[3]++; assert(!co5300_init_valid(maxdelay,sizeof(maxdelay)));
    uint8_t twodelays[]={0,0,0x09,0xc4,0,0,0x09,0xc5};
    assert(!co5300_init_valid(twodelays,sizeof(twodelays)));
    assert(co5300_init_valid(init,sizeof(init)));
    assert(!co5300_init_valid(init,3)); assert(!co5300_init_valid(init,sizeof(init)-1));
    assert(co5300_init_sequence(&sc,init,sizeof(init)-1)==EINVAL && ncalls==0);
    assert(co5300_init_sequence(&sc,init,sizeof(init))==0 && ncalls==2);
    assert(sc.sc_delay_count==2 && sc.sc_delays[0].requested_ms==80 &&
        sc.sc_delays[0].ticks==81 && sc.sc_delays[0].elapsed_us==81000 &&
        sc.sc_delays[0].cold);
    const uint8_t reset_wire[]={0x02,0,0x11,0};
    assert(calls[0].op==2 && calls[0].cmd==0x11 && calls[0].chunks==1 &&
        calls[0].wire_len==4 &&
        !memcmp(calls[0].wire,reset_wire,sizeof(reset_wire)));
    assert(calls[1].cmd==0x36 && calls[1].len==2 && calls[1].chunks==1 &&
        calls[1].wire_len==6 && calls[1].wire[4]==0x12 &&
        calls[1].wire[5]==0x34);
    uint8_t one=0x5a, boundary[60], over_boundary[61], quad[1]={0xa5};
    const uint8_t one_wire[]={0x02,0,0x52,0,0x5a};
    const uint8_t boundary_header[]={0x02,0,0x31,0};
    const uint8_t over_header[]={0x02,0,0x32,0};
    for (size_t i=0;i<sizeof(boundary);i++) boundary[i]=(uint8_t)i;
    for (size_t i=0;i<sizeof(over_boundary);i++) over_boundary[i]=(uint8_t)(i+1);
    ncalls=0;
    assert(co5300_send(&sc,0x02,0x52,NULL,1,1)==EINVAL && ncalls==0);
    assert(co5300_send(&sc,0x02,0x52,&one,1,1)==0 && ncalls==1);
    assert(calls[0].chunks==1 && calls[0].wire_len==5 &&
        !memcmp(calls[0].wire,one_wire,sizeof(one_wire)));
    assert(co5300_send(&sc,0x02,0x31,boundary,sizeof(boundary),1)==0 &&
        ncalls==2);
    assert(calls[1].chunks==1 && calls[1].wire_len==64 &&
        !memcmp(calls[1].wire,boundary_header,sizeof(boundary_header)) &&
        !memcmp(calls[1].wire+4,boundary,sizeof(boundary)));
    assert(co5300_send(&sc,0x02,0x32,over_boundary,
        sizeof(over_boundary),1)==0 && ncalls==3);
    assert(calls[2].chunks==2 && calls[2].wire_len==65 &&
        calls[2].len==sizeof(over_boundary) && calls[2].width==1 &&
        !memcmp(calls[2].wire,over_header,sizeof(over_header)) &&
        !memcmp(calls[2].wire+4,over_boundary,sizeof(over_boundary)));
    assert(co5300_send(&sc,0x32,0x2c,quad,sizeof(quad),4)==0 && ncalls==4);
    assert(calls[3].chunks==2 && calls[3].wire_len==5 &&
        calls[3].width==4 && calls[3].len==1 && calls[3].data[0]==0xa5);
    ncalls=0;
    assert(delays==2 && last_ms==6);
    ncalls=0; fail_call=0; fail_errno=0; config_calls=0; fail_config_call=0;
    assert(co5300_init_sequence(&sc,init,sizeof(init))==0 && ncalls==2);
    assert(co5300_read_status(&sc,12000000)==0);
    assert(config_calls==2 && config_speeds[0]==1000000 &&
        config_speeds[1]==12000000 && ncalls==6);
    assert(calls[0].op==2 && calls[0].cmd==0x11 && calls[1].cmd==0x36);
    const uint8_t regs[]={0x04,0x0a,0x0c,0x52};
    const size_t lengths[]={3,1,1,1};
    for (int i=0;i<4;i++) {
        assert(calls[i+2].op==0x03 && calls[i+2].cmd==regs[i] &&
            calls[i+2].flags==SPI_XFER_3WIRE &&
            calls[i+2].len==lengths[i]);
    }
    assert(strstr(status_log,"post-init status"));
    assert(strstr(status_log,"id=9a:bc:de") && strstr(status_log,"power=11") &&
        strstr(status_log,"format=22") && strstr(status_log,"brightness=33"));
    ncalls=0; config_calls=0; fail_call=2; fail_errno=EIO; status_log[0]=0;
    assert(co5300_read_status(&sc,12000000)==0);
    assert(config_calls==2 && config_speeds[1]==12000000 && ncalls==4);
    assert(strstr(status_log,"power=11/error=5"));
    ncalls=0; config_calls=0; fail_call=1; fail_errno=EOPNOTSUPP;
    assert(co5300_read_status(&sc,12000000)==0);
    assert(config_calls==2 && config_speeds[1]==12000000 && ncalls==1);
    ncalls=0; config_calls=0; fail_call=0; fail_errno=0;
    fail_config_call=1; status_log[0]=0;
    assert(co5300_read_status(&sc,12000000)==0);
    assert(config_calls==2 && config_speeds[0]==1000000 &&
        config_speeds[1]==12000000 && ncalls==0);
    assert(strstr(status_log,"id=00:00:00/error=5"));
    config_calls=0; fail_config_call=2;
    assert(co5300_read_status(&sc,12000000)==EIO);
    assert(config_calls==2 && config_speeds[1]==12000000 && ncalls==4);
    fail_config_call=0;
    fail_call=0; fail_errno=0;
    hz=128; assert(co5300_ticks(10)==3 && co5300_ticks(50)==8);
    assert(co5300_height_valid(480) && co5300_height_valid(2) &&
        !co5300_height_valid(0) && !co5300_height_valid(1) &&
        !co5300_height_valid(479) && !co5300_height_valid(481));
    static uint16_t fb[480*480];
    static uint8_t shadow[480*480*2], snapshot[1920], wire[1920],
        dirty[480];
    uint8_t expected[1920];
    for (size_t i=0;i<960;i++) {
        fb[i]=(uint16_t)(i+1);
        expected[i*2]=(uint8_t)(fb[i]>>8);
        expected[i*2+1]=(uint8_t)fb[i];
    }
    sc.sc_width=480; sc.sc_height=480; sc.sc_tx_width=4;
    sc.sc_fb=(uintptr_t)fb; sc.sc_rowbytes=960;
    sc.sc_shadow=shadow;sc.sc_snapshot=snapshot;sc.sc_wire=wire;
    sc.sc_dirty=dirty; memset(dirty,1,sizeof(dirty));
    ncalls=0; fail_call=3;
    assert(co5300_row(&sc,0,&worked)==EIO && worked && ncalls==3);
    assert(calls[0].cmd==0x2a && calls[0].data[3]==0xdf && calls[0].width==1);
    assert(calls[1].cmd==0x2b && calls[1].wire_len==8 &&
        calls[1].wire[4]==0 && calls[1].wire[5]==0 &&
        calls[1].wire[6]==0 && calls[1].wire[7]==1);
    assert(calls[2].op==0x32 && calls[2].cmd==0x2c &&
        calls[2].width==4 && calls[2].chunks==2 && calls[2].len==1920 &&
        calls[2].wire_len==1924 &&
        !memcmp(calls[2].wire+4,expected,sizeof(expected)));
    assert(dirty[0] && dirty[1] &&
        memcmp(shadow,fb,1920)!=0);
    assert(sc.sc_first_row.valid && sc.sc_first_row.y==0 &&
        sc.sc_first_row.rows==2 && sc.sc_first_row.nonzero==960 &&
        sc.sc_first_row.dirty && sc.sc_first_row.different &&
        sc.sc_first_row.result==EIO && sc.sc_first_row.raw_first[0]==1 &&
        sc.sc_first_row.raw_last[3]==960 &&
        sc.sc_first_row.wire_first[0]==0 &&
        sc.sc_first_row.wire_last[7]==(uint8_t)960);
    assert(sc.sc_first_nonzero_row.valid &&
        sc.sc_first_nonzero_row.sample_valid &&
        sc.sc_first_nonzero_row.sample_y==0 &&
        sc.sc_first_nonzero_row.sample_x==0 &&
        sc.sc_first_nonzero_row.sample_raw==1 &&
        sc.sc_first_nonzero_row.sample_wire[0]==0 &&
        sc.sc_first_nonzero_row.sample_wire[1]==1 &&
        sc.sc_first_nonzero_row.raw_hash==co5300_fingerprint((const uint8_t *)fb,1920) &&
        sc.sc_first_nonzero_row.wire_hash==co5300_fingerprint(expected,1920));
    ncalls=0; fail_call=0;
    assert(co5300_row(&sc,0,&worked)==0 && worked && ncalls==3 && !dirty[0] && !dirty[1]);
    assert(calls[0].data[1]==0 && calls[0].data[3]==0xdf &&
        calls[2].len==1920 && calls[2].wire_len==1924);
    ncalls=0;
    assert(co5300_row(&sc,0,&worked)==0 && !worked && ncalls==0);
    assert(!memcmp(shadow,fb,1920));
    fb[8]=0x2222; fb[480+5]=0x1234; ncalls=0;
    assert(co5300_row(&sc,0,&worked)==0 && worked && ncalls==3 && !dirty[0] && !dirty[1]);
    assert(calls[0].data[0]==0 && calls[0].data[1]==4 &&
        calls[0].data[2]==0 && calls[0].data[3]==9 &&
        calls[2].len==24 && calls[2].wire_len==28 &&
        calls[2].wire[4]==0 && calls[2].wire[5]==5 &&
        calls[2].wire[6]==0 && calls[2].wire[7]==6 &&
        calls[2].wire[8]==0 && calls[2].wire[9]==7 &&
        calls[2].wire[10]==0 && calls[2].wire[11]==8 &&
        calls[2].wire[12]==0x22 && calls[2].wire[13]==0x22 &&
        calls[2].wire[14]==0 && calls[2].wire[15]==10 &&
        calls[2].wire[16]==1 && calls[2].wire[17]==0xe5 &&
        calls[2].wire[18]==0x12 && calls[2].wire[19]==0x34 &&
        !memcmp(shadow,fb,1920));
    assert(sc.sc_latest_row.x==4 && sc.sc_latest_row.columns==6);
    fb[480+479]=0x4567; ncalls=0;
    assert(co5300_row(&sc,0,&worked)==0 && worked && ncalls==3);
    assert(calls[0].data[1]==0xde && calls[0].data[3]==0xdf &&
        calls[2].len==8 && calls[2].wire_len==12 &&
        calls[2].wire[10]==0x45 && calls[2].wire[11]==0x67);
    assert(sc.sc_latest_row.x==478 && sc.sc_latest_row.columns==2);
    fb[480+7]=0x6abc; fail_call=3; ncalls=0;
    assert(co5300_row(&sc,0,&worked)==EIO && worked && ncalls==3 &&
        dirty[0] && dirty[1]);
    assert(calls[0].data[1]==6 && calls[0].data[3]==7 &&
        calls[2].len==8 && calls[2].wire_len==12 &&
        memcmp(shadow,fb,1920)!=0);
    fail_call=0; ncalls=0;
    assert(co5300_row(&sc,0,&worked)==0 && worked && ncalls==3 &&
        !dirty[0] && !dirty[1]);
    assert(calls[0].data[1]==0 && calls[0].data[3]==0xdf &&
        calls[2].len==1920 && calls[2].wire_len==1924 &&
        !memcmp(shadow,fb,1920));
    fb[480+6]=0xabcd; dirty[1]=1; fail_call=3; ncalls=0;
    assert(co5300_row(&sc,0,&worked)==EIO && worked && ncalls==3 && dirty[0] && dirty[1]);
    assert(calls[0].data[1]==0 && calls[0].data[3]==0xdf &&
        calls[2].len==1920 && calls[2].wire_len==1924);
    assert(memcmp(shadow,fb,1920)!=0);
    fail_call=0; ncalls=0;
    assert(co5300_row(&sc,0,&worked)==0 && worked && ncalls==3 && !dirty[0] && !dirty[1]);
    fb[478*480]=0x1111; fb[479*480+479]=0x2222;
    dirty[478]=dirty[479]=1; ncalls=0;
    assert(co5300_row(&sc,478,&worked)==0 && worked && ncalls==3);
    assert(calls[1].wire[4]==1 && calls[1].wire[5]==0xde &&
        calls[1].wire[6]==1 && calls[1].wire[7]==0xdf);
    assert(calls[2].len==1920 && !dirty[478] && !dirty[479]);
    ncalls=0;
    assert(co5300_row(&sc,479,&worked)==EINVAL && !worked && ncalls==0);
    assert(co5300_row(&sc,480,&worked)==EINVAL && !worked && ncalls==0);
    assert(sc.sc_rows_changed==18 && sc.sc_rows_sent==12 &&
        sc.sc_row_errors==6 && sc.sc_last_error==EIO);
    struct sysctlnode status_node={ .sysctl_data=&sc };
    assert(co5300_sysctl_status(&status_node)==0);
    char expected_status[128];
    snprintf(expected_status,sizeof(expected_status),
        "rows_changed=18 rows_sent=12 errors=6 last_error=%d",EIO);
    assert(!strcmp(status_text,expected_status));
    assert(co5300_sysctl_diagnostic(&status_node)==0 &&
        strstr(status_text,"first=y0:nz960:d1/x1:h1:") != NULL &&
        strstr(status_text,"x0+480:rows2:p1@y0,x0=0001/0001") != NULL &&
        strstr(status_text,"nonzero=y0:nz960:") != NULL &&
        strstr(status_text,"latest=y478:nz2:d1/x1:h0:") != NULL &&
        strstr(status_text,"d0=i11:80ms/81t/81000us/c1") != NULL);
    sc.sc_delay_count=CO5300_DIAG_DELAYS;
    sc.sc_delays[2]=(struct co5300_delay_diag){.phase='s',.command=0x11,
        .requested_ms=120,.ticks=121,.elapsed_us=121000,.cold=false};
    sc.sc_delays[3]=(struct co5300_delay_diag){.phase='i',.command=0x29,
        .requested_ms=10,.ticks=11,.elapsed_us=11000,.cold=false};
    assert(co5300_sysctl_diagnostic(&status_node)==0 &&
        strstr(status_text,"first=y0:") != NULL &&
        strstr(status_text,"nonzero=y0:") != NULL &&
        strstr(status_text,"latest=y478:nz2:d1/x1:h0:") != NULL &&
        strstr(status_text,"x0+480:rows2:p1@y0,x0=0001/0001") != NULL &&
        strstr(status_text,"d3=i29:10ms/11t/11000us/c0") != NULL);
    assert(strlen(status_text)<2048);
    char short_row[8];
    assert(co5300_format_row(short_row,sizeof(short_row),"nonzero",
        &sc.sc_first_nonzero_row)==EOVERFLOW);
    hz=1000; fake_ticks=100;
    assert(co5300_scan_ticks(fake_ticks,60)==17);
    fake_ticks=108;
    assert(co5300_scan_ticks(100,60)==9);
    fake_ticks=117;
    assert(co5300_scan_ticks(100,60)==1);
    fake_ticks=3;
    assert(co5300_scan_ticks(UINT_MAX-2,60)==11);
    fake_ticks=108;
    assert(co5300_scan_ticks(100,20)==42);
    struct co5300_softc black_sc={0};
    uint16_t black_fb[16]={0}; uint8_t black_shadow[32]={0}, black_snap[16],
        black_wire[16], black_dirty[4]={1,1,1,1};
    black_sc.sc_width=4; black_sc.sc_height=4; black_sc.sc_tx_width=4;
    black_sc.sc_fb=(uintptr_t)black_fb; black_sc.sc_rowbytes=8;
    black_sc.sc_shadow=black_shadow; black_sc.sc_snapshot=black_snap;
    black_sc.sc_wire=black_wire; black_sc.sc_dirty=black_dirty;
    ncalls=0; assert(co5300_row(&black_sc,0,&worked)==0 && worked && ncalls==3);
    assert(black_sc.sc_first_row.valid && black_sc.sc_first_row.nonzero==0 &&
        !black_sc.sc_first_nonzero_row.valid);
    black_fb[0]=0x2345; ncalls=0;
    assert(co5300_row(&black_sc,0,&worked)==0 && worked && ncalls==3);
    assert(calls[0].data[1]==0 && calls[0].data[3]==1 &&
        calls[2].len==8 && calls[2].wire_len==12 &&
        calls[2].wire[4]==0x23 && calls[2].wire[5]==0x45);
    black_fb[8]=0x1234; ncalls=0;
    assert(co5300_row(&black_sc,2,&worked)==0 && worked && ncalls==3);
    assert(black_sc.sc_first_nonzero_row.valid &&
        black_sc.sc_first_nonzero_row.y==0 &&
        black_sc.sc_first_nonzero_row.sample_y==0 &&
        black_sc.sc_first_nonzero_row.nonzero==1 &&
        black_sc.sc_latest_row.y==2);
    assert(co5300_mmap_valid(0,8192) && co5300_mmap_valid(4096,8192));
    assert(!co5300_mmap_valid(-1,8192) && !co5300_mmap_valid(1,8192));
    assert(!co5300_mmap_valid(8192,8192));
    sc.sc_fb=0x100000; sc.sc_alloc=8192; sc.sc_bst=(void *)0x5678;
    assert(co5300_mmap(&sc,NULL,4096,3)==((0x80101000ULL>>12)|0x40000000));
    assert(extracts==1 && maps==1);
    assert(co5300_mmap(&sc,NULL,0,PROT_EXEC)==(paddr_t)-1);
    assert(co5300_mmap(&sc,NULL,-1,3)==(paddr_t)-1);
    assert(co5300_mmap(&sc,NULL,1,3)==(paddr_t)-1);
    assert(co5300_mmap(&sc,NULL,8192,3)==(paddr_t)-1);
    assert(extracts==1 && maps==1);
    extract_ok=false; assert(co5300_mmap(&sc,NULL,0,3)==(paddr_t)-1);
    assert(extracts==2 && maps==1);
    uint16_t fb3[16]={0}; uint8_t sh3[32]={0}, snap3[16], wire3[16],
        dirty3[4]={1,1,1,1};
    sc.sc_width=4; sc.sc_height=4; sc.sc_rowbytes=8; sc.sc_tx_width=4;
    sc.sc_fb=(uintptr_t)fb3; sc.sc_shadow=sh3; sc.sc_snapshot=snap3;
    sc.sc_wire=wire3;sc.sc_dirty=dirty3;
    sc.sc_ready=true;sc.sc_stop=false;worker_sc=&sc;ncalls=0;fail_call=1;hz=1000;
    reports=0; waits=0;
    if (setjmp(worker_return)==0) co5300_worker(&sc);
    assert(ncalls==1 && reports==1 && waits==1 && sc.sc_stop);
    sc.sc_stop=false; ncalls=0; fail_call=0; reports=0; waits=0;
    expected_wait_ticks=17;
    if (setjmp(worker_return)==0) co5300_worker(&sc);
    assert(ncalls==6 && reports==0 && waits==1 && sc.sc_stop);
    puts("PASS CO5300 width selection, pixel wire format, init and mmap bounds");
}
'''
a.work.mkdir(parents=True, exist_ok=True)
cfile = a.work / 'co5300-test.c'
exe = a.work / 'co5300-test'
names = ('co5300_get_tx_width', 'co5300_height_valid', 'co5300_send', 'co5300_read_reg', 'co5300_read_status', 'co5300_ticks', 'co5300_scan_ticks', 'co5300_fingerprint', 'co5300_pause', 'co5300_init_valid', 'co5300_init_sequence', 'co5300_to_wire', 'co5300_row', 'co5300_sysctl_status', 'co5300_format_row', 'co5300_sysctl_diagnostic', 'co5300_mmap_valid', 'co5300_mmap', 'co5300_worker')
cfile.write_text(prefix + ''.join(extract(n) for n in names) + suffix)
subprocess.run([str(cc), '-fuse-ld=lld', '-std=c11', '-Wall', '-Wextra', '-Werror',
                '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                str(cfile), '-o', str(exe)], env=env, check=True)
subprocess.run([str(exe)], env=env, check=True)
