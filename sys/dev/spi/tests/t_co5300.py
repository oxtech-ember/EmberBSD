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
#define KASSERT assert
#define PROT_EXEC 4
#define BUS_SPACE_MAP_LINEAR 1
#define BUS_SPACE_MAP_CACHEABLE 2
#define CO5300_INLINE_BYTES 64
#define CO5300_BRIGHTNESS 0x51
#define CO5300_SLEEP_IN 0x10
#define CO5300_SLEEP_OUT 0x11
#define CO5300_DISPLAY_OFF 0x28
#define CO5300_DISPLAY_ON 0x29
#define CO5300_SLEEP_MS 120
#define CO5300_DIAG_DELAYS 4
#define CO5300_DIAG_TEXT 512
#define CO5300_RUN_ROWS 32
#define CO5300_WINDOW_PIXELS 1024
#define CO5300_SURFACE_PIECE (512 * 1024)
#define CO5300_SURFACE_PIECES 8
#define CO5300_QUIET_RATE 5
#define PAGE_SIZE 4096
#define WSDISPLAYIO_MODE_EMUL 0
#define WSDISPLAYIO_MODE_DUMBFB 2
#define CO5300_MAX_HEIGHT 480
#define CO5300_ACTIVE_RATE 63
#define KM_SLEEP 0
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
struct vm_page { bool modified; };
struct wscompositor_op { uint32_t width, height, dst_pitch; };
struct genfb_softc { int unused; };
struct co5300_window { const uint8_t *data; unsigned int y, rows, x_first, x_last; };
struct co5300_softc { struct genfb_softc sc_gen; void *sc_spi, *sc_bst, *sc_dev, *sc_reset;
    const uint8_t *sc_init; int sc_initlen; uint32_t sc_speed; unsigned int sc_width, sc_height;
    uint32_t sc_tx_width;
    uintptr_t sc_fb; size_t sc_rowbytes, sc_alloc;
    uint8_t *sc_shadow, *sc_wire[2], *sc_dirty, *sc_touched, *sc_stale;
    uint16_t *sc_first, *sc_last; bool sc_scanning, sc_composing;
    struct { vaddr_t va; paddr_t pa; } sc_surface[CO5300_SURFACE_PIECES];
    unsigned int sc_surface_pieces;
    unsigned int sc_wire_next; struct co5300_window sc_window;
    bool sc_sending; int sc_send_error, sc_send_cv;
    struct vm_page **sc_pages; unsigned int sc_npages;
    bool sc_mapped; volatile unsigned int sc_rescan;
    int sc_lock, sc_cv; uint32_t sc_rows_changed, sc_rows_sent, sc_row_errors;
    int sc_brightness, sc_brightness_sent; bool sc_asleep;
    int sc_last_error; struct co5300_delay_diag sc_delays[CO5300_DIAG_DELAYS];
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
    int flags, chunks; uint8_t data[8], wire[32768]; };
static struct call calls[8]; static int ncalls, fail_call, fail_errno, delays, last_ms;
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
/* The compiler atomics are enough for this single-threaded model. */
#define atomic_store_relaxed(p, v) (*(p) = (v))
#define atomic_load_relaxed(p) (*(p))
#define atomic_load_acquire(p) (*(p))
static unsigned int atomic_swap_uint(volatile unsigned int *p, unsigned int v) {
    unsigned int old = *p; *p = v; return old;
}
static uint16_t *late_write;
static bool pmap_is_modified(struct vm_page *pg) { return pg->modified; }
static bool pmap_clear_modify(struct vm_page *pg) {
    bool old = pg->modified; pg->modified = false;
    /* A write after this point is not lost: the page is marked again. */
    if (late_write != NULL) { *late_write = 0x7777; late_write = NULL;
        pg->modified = true; }
    return old;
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
static int stops;
static struct co5300_softc *sender_sc;
static void co5300_send_window(struct co5300_softc *);
static void preempt_point(void) { }
static void cv_broadcast(int *c) { assert(c == &sender_sc->sc_send_cv ||
    (c == &sender_sc->sc_cv && !sender_sc->sc_scanning)); }
static void cv_wait(int *c, int *m) {
    (void)m;
    /* The sender runs when the worker waits for it, thus as late as possible. */
    if (c == &sender_sc->sc_send_cv) {
        assert(sender_sc->sc_sending); co5300_send_window(sender_sc); return;
    }
    assert(worker_sc != NULL && !worker_sc->sc_stop);
    stops++; worker_sc->sc_stop = true;
}
static char gpio_log[8];
static void fdtbus_gpio_write(void *pin, int value) {
    assert(pin == (void *)0x77); strcat(gpio_log, value ? "1" : "0");
}
static int config_error, config_speed;
static int spi_configure(void *dev, void *spi, int mode, int speed) {
    (void)dev; (void)spi; assert(mode == SPI_MODE_0);
    config_speed = speed; return config_error;
}
static int cv_timedwait(int *c, int *m, int ticks) {
    (void)c; (void)m; assert(ticks==expected_wait_ticks); waits++; worker_sc->sc_stop=true; return 0;
}
#define aprint_error_dev(dev, ...) ((void)(dev), reports++)
static int exit_error;
static _Noreturn void kthread_exit(int e) { exit_error=e; longjmp(worker_return,1); }

static int kpause(const char *name, bool intr, int ticks, void *lock) {
    (void)name;(void)intr;(void)lock;delays++;last_ms=ticks;
    fake_elapsed_us += (uint64_t)ticks * 1000000 / hz; return 0;
}
'''
suffix = r'''
/* The copy has the high byte of each pixel first. */
static bool copied(const uint8_t *copy, const uint16_t *pixels, size_t n) {
    for (size_t i=0;i<n;i++)
        if (copy[2*i]!=(uint8_t)(pixels[i]>>8) || copy[2*i+1]!=(uint8_t)pixels[i])
            return false;
    return true;
}
int main(void) {
    uint8_t init[] = {0x11,0,0,80, 0x36,2,0,5,0x12,0x34};
    struct co5300_softc sc = {0};
    sender_sc = &sc;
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
    ncalls=0; fail_call=0; fail_errno=0;
    assert(co5300_init_sequence(&sc,init,sizeof(init))==0 && ncalls==2);
    assert(calls[0].op==2 && calls[0].cmd==0x11 && calls[1].cmd==0x36);
    fail_call=0; fail_errno=0;
    hz=128; assert(co5300_ticks(10)==3 && co5300_ticks(50)==8);
    assert(co5300_height_valid(480) && co5300_height_valid(2) &&
        !co5300_height_valid(0) && !co5300_height_valid(1) &&
        !co5300_height_valid(479) && !co5300_height_valid(481));
    static _Alignas(4) uint16_t fb[480*480];
    static _Alignas(4) uint8_t shadow[480*480*2], wire[2][32*960], pair[1920];
    static uint8_t dirty[480], touched[240], stale[240];
    static uint16_t first[240], last[240];
    for (size_t i=0;i<1920;i++) {
        pair[i]=1;
        assert(co5300_differs(shadow,pair,1920));
        pair[i]=0;
        assert(!co5300_differs(shadow,pair,1920));
    }
    for (size_t i=0;i<480*480;i++) fb[i]=(uint16_t)(i*7+1);
    sc.sc_width=480; sc.sc_height=480; sc.sc_tx_width=4;
    sc.sc_fb=(uintptr_t)fb; sc.sc_rowbytes=960;
    sc.sc_shadow=shadow;sc.sc_wire[0]=wire[0];sc.sc_wire[1]=wire[1];sc.sc_touched=touched;
    sc.sc_stale=stale;
    sc.sc_dirty=dirty; sc.sc_first=first; sc.sc_last=last;
    for (size_t i=0;i<240;i++) co5300_all_columns(&sc,i);
    /* The first 64 rows go out in two full-width windows of 32 rows. */
    sc.sc_height=64; memset(dirty,1,64);
    ncalls=0;
    assert(co5300_scan(&sc,true,&worked)==0 && worked && ncalls==6);
    for (int w=0; w<2; w++) {
        const uint8_t rows[]={0,(uint8_t)(w*32),0,(uint8_t)(w*32+31)};
        assert(calls[w*3].cmd==0x2a && calls[w*3].data[1]==0 &&
            calls[w*3].data[2]==1 && calls[w*3].data[3]==0xdf);
        assert(calls[w*3+1].cmd==0x2b && calls[w*3+1].len==4 &&
            !memcmp(calls[w*3+1].data,rows,4));
        assert(calls[w*3+2].op==0x32 && calls[w*3+2].cmd==0x2c &&
            calls[w*3+2].width==4 && calls[w*3+2].len==32*960);
        for (size_t i=0;i<32*480;i++) {
            const uint16_t v=fb[(size_t)w*32*480+i];
            assert(calls[w*3+2].wire[4+i*2]==(uint8_t)(v>>8) &&
                calls[w*3+2].wire[5+i*2]==(uint8_t)v);
        }
    }
    assert(copied(shadow,fb,64*480) && sc.sc_rows_sent==64);
    for (int i=0;i<64;i++) assert(dirty[i]==0);
    ncalls=0;
    assert(co5300_scan(&sc,true,&worked)==0 && !worked && ncalls==0);
    /* Adjacent pairs share one window, which covers the columns of both. */
    fb[2*480+9]^=0x101; fb[5*480+4]^=0x101; ncalls=0;
    assert(co5300_scan(&sc,true,&worked)==0 && worked && ncalls==3);
    assert(calls[0].data[1]==4 && calls[0].data[3]==9 &&
        calls[1].data[1]==2 && calls[1].data[3]==5 && calls[2].len==4*6*2);
    for (size_t row=0;row<4;row++) for (size_t x=0;x<6;x++) {
        const uint16_t v=fb[(2+row)*480+4+x];
        assert(calls[2].wire[4+(row*6+x)*2]==(uint8_t)(v>>8) &&
            calls[2].wire[5+(row*6+x)*2]==(uint8_t)v);
    }
    /* An unchanged pair splits the window; the last row ends the last one. */
    fb[0]^=1; fb[63*480+479]^=1; ncalls=0;
    assert(co5300_scan(&sc,true,&worked)==0 && worked && ncalls==6);
    assert(calls[0].data[1]==0 && calls[0].data[3]==1 &&
        calls[1].data[1]==0 && calls[1].data[3]==1 && calls[2].len==8);
    assert(calls[3].data[0]==1 && calls[3].data[1]==0xde &&
        calls[3].data[3]==0xdf && calls[4].data[1]==62 &&
        calls[4].data[3]==63 && calls[5].len==8);
    /* A partial scan reads only touched pairs. */
    fb[10*480]^=1; fb[20*480]^=1; touched[5]=1; ncalls=0;
    assert(co5300_scan(&sc,false,&worked)==0 && worked && ncalls==3 &&
        calls[1].data[1]==10 && !touched[5]);
    /* It sends full rows from the framebuffer and leaves the old copy. */
    assert(calls[0].data[1]==0 && calls[0].data[3]==0xdf && calls[2].len==1920);
    for (size_t i=0;i<960;i++)
        assert(calls[2].wire[4+i*2]==(uint8_t)(fb[10*480+i]>>8) &&
            calls[2].wire[5+i*2]==(uint8_t)fb[10*480+i]);
    ncalls=0;
    assert(co5300_scan(&sc,false,&worked)==0 && !worked && ncalls==0);
    /* A pair that went back to its old copy must reach the panel too, also
     * when nothing marked its page: the panel has the direct pixels. */
    fb[10*480]^=1; ncalls=0;
    assert(co5300_scan(&sc,true,&worked)==0 && worked && ncalls==6 &&
        calls[1].data[1]==10 && calls[4].data[1]==20);
    ncalls=0;
    assert(co5300_scan(&sc,true,&worked)==0 && !worked && ncalls==0);
    /* A failure stops the scan; the retry sends the full width. */
    for (int step=1; step<=3; step++) {
        fb[20*480+7]^=0x10; fb[40*480]^=1; fail_call=step; ncalls=0;
        assert(co5300_scan(&sc,true,&worked)==EIO && worked && ncalls==step);
        /* The next window was ready but did not go out: it stays dirty. */
        assert(dirty[20] && dirty[21] && dirty[40] && dirty[41]);
        assert(sc.sc_window.rows==0 && !sc.sc_sending);
        fail_call=0; ncalls=0;
        assert(co5300_scan(&sc,false,&worked)==0 && worked && ncalls==6);
        assert(calls[0].data[1]==0 && calls[0].data[3]==0xdf &&
            calls[1].data[1]==20 && calls[2].len==1920 && !dirty[20]);
        assert(calls[4].data[1]==40 && calls[5].len==1920 && !dirty[40]);
        /* The retry did not update the copies, so a full scan sends once. */
        ncalls=0;
        assert(co5300_scan(&sc,true,&worked)==0 && worked && ncalls==6);
        ncalls=0;
        assert(co5300_scan(&sc,true,&worked)==0 && !worked && ncalls==0);
    }
    assert(copied(shadow,fb,64*480));
    /* The last pair of the full panel uses row numbers above 255. */
    sc.sc_height=480; for (size_t i=0;i<480*480;i++) { shadow[2*i]=(uint8_t)(fb[i]>>8); shadow[2*i+1]=(uint8_t)fb[i]; } fb[479*480]^=1; ncalls=0;
    assert(co5300_scan(&sc,true,&worked)==0 && worked && ncalls==3 &&
        calls[1].data[0]==1 && calls[1].data[1]==0xde &&
        calls[1].data[2]==1 && calls[1].data[3]==0xdf);
    assert(sc.sc_rows_changed==64+4+4+2+4+3*10+2 &&
        sc.sc_rows_sent==sc.sc_rows_changed-6 &&
        sc.sc_row_errors==6 && sc.sc_last_error==EIO);
    /* A written page marks every pair that it holds a part of. */
    {
        static struct vm_page pages[113]; static struct vm_page *list[113];
        for (size_t i=0;i<113;i++) list[i]=&pages[i];
        sc.sc_pages=list; sc.sc_npages=113;
        co5300_collect(&sc);
        for (size_t i=0;i<240;i++) assert(!touched[i]);
        pages[1].modified=true; pages[112].modified=true;
        co5300_collect(&sc);
        assert(!pages[1].modified && !pages[112].modified);
        /* Page 1 holds bytes 4096 to 8191; a pair takes 1920. */
        for (size_t i=0;i<240;i++)
            assert(touched[i]==((i>=2 && i<=4) || i>=238));
        memset(touched,0,sizeof(touched));
        /* A write between the state clear and the pixel read shows once now
         * and marks the page for the next scan. */
        pages[1].modified=true; late_write=&fb[5*480];
        co5300_collect(&sc);
        assert(pages[1].modified);
        ncalls=0;
        assert(co5300_scan(&sc,false,&worked)==0 && worked && ncalls==3);
        co5300_collect(&sc); ncalls=0;
        assert(co5300_scan(&sc,false,&worked)==0 && worked && ncalls==3);
        co5300_collect(&sc); ncalls=0;
        assert(co5300_scan(&sc,false,&worked)==0 && !worked && ncalls==0);
        sc.sc_npages=0;
    }
    /* What the compositor wrote goes out without the other columns. */
    {
        struct wscompositor_op op={ .width=21, .height=3, .dst_pitch=480 };
        const size_t at=(101*480+33)*2;
        const uint32_t counts[3]={ sc.sc_rows_changed, sc.sc_rows_sent, sc.sc_row_errors };
        assert(co5300_scan(&sc,true,&worked)==0);
        co5300_touch(&sc,&op,at);
        for (size_t i=0;i<240;i++)
            assert(touched[i]==(i==50 || i==51));
        for (size_t i=101;i<104;i++) for (size_t x=33;x<54;x++) fb[i*480+x]^=0x5a5a;
        ncalls=0;
        assert(co5300_scan(&sc,false,&worked)==0 && worked && ncalls==3);
        assert(calls[0].data[1]==32 && calls[0].data[3]==53 &&
            calls[1].data[1]==100 && calls[1].data[3]==103 &&
            calls[2].len==4*22*2);
        for (size_t row=0;row<4;row++) for (size_t x=0;x<22;x++) {
            const uint16_t v=fb[(100+row)*480+32+x];
            assert(calls[2].wire[4+(row*22+x)*2]==(uint8_t)(v>>8) &&
                calls[2].wire[5+(row*22+x)*2]==(uint8_t)v);
        }
        /* The columns stay for a retry, and more columns join them. */
        co5300_touch(&sc,&op,at); fail_call=3; ncalls=0;
        assert(co5300_scan(&sc,false,&worked)==EIO && dirty[100] && !touched[50]);
        fail_call=0; op.width=2; op.height=1;
        co5300_touch(&sc,&op,at+200); ncalls=0;
        assert(co5300_scan(&sc,false,&worked)==0 && ncalls==3 &&
            calls[0].data[1]==32 && calls[0].data[3]==135 &&
            calls[1].data[1]==100 && calls[1].data[3]==103);
        /* Sent rows start again with the columns of the next operation. */
        co5300_touch(&sc,&op,at); ncalls=0;
        assert(co5300_scan(&sc,false,&worked)==0 && ncalls==3 &&
            calls[0].data[1]==32 && calls[0].data[3]==35);
        /* A narrow part below a wide one gets its own window, when the unchanged
         * columns take longer than the commands of a window. */
        op.width=480; op.height=4; co5300_touch(&sc,&op,200*960);
        op.width=10; op.height=20; co5300_touch(&sc,&op,204*960); ncalls=0;
        assert(co5300_scan(&sc,false,&worked)==0 && ncalls==6 &&
            calls[2].len==960*6 && calls[3].data[3]==9 && calls[5].len==18*20);
        /* A write by the CPU sends the full row. */
        op.width=10; op.height=2; co5300_touch(&sc,&op,0);
        static struct vm_page page; static struct vm_page *one[1]={&page};
        sc.sc_pages=one; sc.sc_npages=1; page.modified=true; co5300_collect(&sc);
        sc.sc_npages=0; ncalls=0;
        assert(co5300_scan(&sc,false,&worked)==0 && calls[0].data[2]==1 &&
            calls[0].data[3]==0xdf);
        /* Another pitch or a rectangle past the row touches everything. */
        op.dst_pitch=240; co5300_touch(&sc,&op,0);
        for (size_t i=0;i<240;i++) assert(touched[i] && last[i]==479 && first[i]==0);
        memset(touched,0,sizeof(touched)); op.dst_pitch=480;
        co5300_touch(&sc,&op,475*2);
        for (size_t i=0;i<240;i++) assert(touched[i]);
        memset(touched,0,sizeof(touched));
        /* The last row pair of the panel. */
        op.width=1; op.height=1; co5300_touch(&sc,&op,(480*480-1)*2);
        for (size_t i=0;i<240;i++) assert(touched[i]==(i==239));
        assert(first[239]==478 && last[239]==479);
        memset(touched,0,sizeof(touched));
        sc.sc_rows_changed=counts[0]; sc.sc_rows_sent=counts[1]; sc.sc_row_errors=counts[2];
    }
    assert(co5300_setmode(&sc.sc_gen,WSDISPLAYIO_MODE_DUMBFB) &&
        sc.sc_mapped && sc.sc_rescan==1);
    assert(co5300_setmode(&sc.sc_gen,WSDISPLAYIO_MODE_EMUL) && !sc.sc_mapped);
    sc.sc_rescan=0;
    struct sysctlnode status_node={ .sysctl_data=&sc };
    assert(co5300_sysctl_status(&status_node)==0);
    char expected_status[128];
    snprintf(expected_status,sizeof(expected_status),
        "rows_changed=%u rows_sent=%u errors=6 last_error=%d",
        sc.sc_rows_changed,sc.sc_rows_sent,EIO);
    assert(!strcmp(status_text,expected_status));
    assert(co5300_sysctl_diagnostic(&status_node)==0 &&
        strstr(status_text," errors=6 last=") != NULL &&
        strstr(status_text,"d0=i11:80ms/81t/81000us/c1") != NULL);
    sc.sc_delay_count=CO5300_DIAG_DELAYS;
    sc.sc_delays[3]=(struct co5300_delay_diag){.phase='i',.command=0xff,
        .requested_ms=5000,.ticks=INT_MAX,.elapsed_us=UINT64_MAX,.cold=false};
    sc.sc_delays[0]=sc.sc_delays[1]=sc.sc_delays[2]=sc.sc_delays[3];
    assert(co5300_sysctl_diagnostic(&status_node)==0 &&
        strstr(status_text,"d3=iff:5000ms/") != NULL);
    hz=1000; fake_ticks=100;
    assert(co5300_scan_ticks(fake_ticks,63)==16);
    fake_ticks=108;
    assert(co5300_scan_ticks(100,63)==8);
    fake_ticks=117;
    assert(co5300_scan_ticks(100,63)==1);
    fake_ticks=3;
    assert(co5300_scan_ticks(UINT_MAX-2,63)==10);
    fake_ticks=108;
    assert(co5300_scan_ticks(100,20)==42);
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
    /* The surface memory follows, in pieces. */
    sc.sc_surface[0].pa=0x100000; sc.sc_surface[1].pa=0x900000;
    sc.sc_surface_pieces=2;
    assert(co5300_mmap(&sc,NULL,8192,3)==((0x100000>>12)|0x40000000));
    assert(co5300_mmap(&sc,NULL,8192+4096,3)==((0x101000>>12)|0x40000000));
    assert(co5300_mmap(&sc,NULL,8192+CO5300_SURFACE_PIECE,3)==((0x900000>>12)|0x40000000));
    assert(co5300_mmap(&sc,NULL,8192+4097,3)==(paddr_t)-1);
    assert(co5300_mmap(&sc,NULL,8192,PROT_EXEC)==(paddr_t)-1);
    assert(co5300_mmap(&sc,NULL,8192+2*CO5300_SURFACE_PIECE,3)==(paddr_t)-1);
    assert(extracts==1); maps=1;
    extract_ok=false; assert(co5300_mmap(&sc,NULL,0,3)==(paddr_t)-1);
    assert(extracts==2 && maps==1);
    _Alignas(4) uint16_t fb3[16]={0}; _Alignas(4) uint8_t sh3[32]={0}, wire3[2][32];
    uint8_t dirty3[4]={1,1,1,1}, touched3[2]={0}, stale3[2]={0};
    uint16_t first3[2]={0}, last3[2]={3,3};
    struct vm_page page3={0}, *pages3[1]={&page3};
    sc.sc_width=4; sc.sc_height=4; sc.sc_rowbytes=8; sc.sc_tx_width=4;
    sc.sc_fb=(uintptr_t)fb3; sc.sc_shadow=sh3; sc.sc_touched=touched3; sc.sc_stale=stale3;
    sc.sc_first=first3; sc.sc_last=last3;
    sc.sc_wire[0]=wire3[0];sc.sc_wire[1]=wire3[1];sc.sc_dirty=dirty3;
    sc.sc_ready=true;sc.sc_stop=false;worker_sc=&sc;ncalls=0;fail_call=1;hz=1000;
    sc.sc_brightness=sc.sc_brightness_sent=-1;
    reports=0; waits=0;
    if (setjmp(worker_return)==0) co5300_worker(&sc);
    assert(ncalls==1 && reports==1 && waits==1 && sc.sc_stop);
    /* Text gets a lower rate than a program that owns the screen. */
    sc.sc_stop=false; ncalls=0; fail_call=0; reports=0; waits=0;
    expected_wait_ticks=50;
    if (setjmp(worker_return)==0) co5300_worker(&sc);
    assert(ncalls==3 && reports==0 && waits==1 && sc.sc_stop && exit_error==0);
    sc.sc_mapped=true; fb3[0]=0x0f0f; sc.sc_stop=false; ncalls=0; waits=0;
    expected_wait_ticks=16;
    if (setjmp(worker_return)==0) co5300_worker(&sc);
    assert(ncalls==3 && reports==0 && waits==1 && sc.sc_stop && exit_error==0);

    /*
     * While a program owns the screen, a scan reads only written pages.  It
     * keeps the animation rate; once a second it reads all rows.
     */
    sc.sc_pages=pages3; sc.sc_npages=1; sc.sc_mapped=true; sc.sc_height=4;
    fake_ticks=500; fb3[0]=0x1234; sc.sc_stop=false; ncalls=0; waits=0;
    if (setjmp(worker_return)==0) co5300_worker(&sc);
    assert(ncalls==0 && waits==1);
    page3.modified=true; sc.sc_stop=false; ncalls=0;
    if (setjmp(worker_return)==0) co5300_worker(&sc);
    assert(ncalls==3 && !page3.modified);
    fb3[0]=0x4321; fake_ticks=1000; sc.sc_stop=false; ncalls=0;
    if (setjmp(worker_return)==0) co5300_worker(&sc);
    assert(ncalls==3);
    /* A mode change sends all rows, also those equal to an old copy. */
    fake_ticks=500; sc.sc_rescan=1; sc.sc_stop=false; ncalls=0;
    if (setjmp(worker_return)==0) co5300_worker(&sc);
    assert(ncalls==3 && calls[2].len==32);
    fb3[0]=0x1111; fake_ticks=500; sc.sc_rescan=1; sc.sc_stop=false; ncalls=0;
    if (setjmp(worker_return)==0) co5300_worker(&sc);
    assert(ncalls==3 && sc.sc_rescan==0);
    /* A full scan that fails is done again, not only its dirty rows. */
    fb3[0]=0x2222; fb3[8]=0x3333; sc.sc_rescan=1; sc.sc_stop=false; ncalls=0;
    fail_call=1; expected_wait_ticks=51;
    if (setjmp(worker_return)==0) co5300_worker(&sc);
    assert(ncalls==1 && sc.sc_rescan==1);
    fail_call=0; expected_wait_ticks=16; sc.sc_stop=false; ncalls=0;
    if (setjmp(worker_return)==0) co5300_worker(&sc);
    assert(ncalls==3 && sc.sc_rescan==0 && copied(sh3,fb3,16));
    /* A console that was still for a second gets the slow rate. */
    sc.sc_mapped=false; sc.sc_npages=0; fake_ticks=5000; sc.sc_stop=false;
    expected_wait_ticks=200; ncalls=0;
    if (setjmp(worker_return)==0) co5300_worker(&sc);
    assert(ncalls==0);
    /* The worker sends a new brightness once, and again after an error. */
    int level=-1;
    sc.sc_brightness=sc.sc_brightness_sent=-1;
    assert(co5300_get_brightness(&sc,&level)==0 && level==255);
    assert(co5300_set_brightness(&sc,0)==0 && ncalls==0);
    assert(co5300_get_brightness(&sc,&level)==0 && level==0);
    fail_call=1; sc.sc_stop=false;
    if (setjmp(worker_return)==0) co5300_worker(&sc);
    assert(ncalls==1 && sc.sc_brightness_sent==-1);
    assert(!sc.sc_asleep);
    /* Then the dark panel sleeps, and the worker does no more scans. */
    fail_call=0; sc.sc_stop=false; ncalls=0;
    if (setjmp(worker_return)==0) co5300_worker(&sc);
    assert(ncalls==3 && calls[0].op==0x02 && calls[0].cmd==0x51 &&
        calls[0].len==1 && calls[0].data[0]==0 && calls[1].cmd==0x28 &&
        calls[2].cmd==0x10 && sc.sc_asleep);
    sc.sc_stop=false; ncalls=0; stops=0; waits=0;
    if (setjmp(worker_return)==0) co5300_worker(&sc);
    assert(ncalls==0 && stops==1 && waits==0);
    /* A panel that does not answer sleeps on, and the worker tries again. */
    assert(co5300_set_brightness(&sc,0x40)==0);
    fail_call=1; expected_wait_ticks=51; sc.sc_stop=false; ncalls=0; reports=0;
    if (setjmp(worker_return)==0) co5300_worker(&sc);
    assert(ncalls==1 && calls[0].cmd==0x11 && sc.sc_asleep && waits==1 &&
        reports==1);
    /* A failed picture does not go on the display. */
    fail_call=2; sc.sc_stop=false; ncalls=0;
    if (setjmp(worker_return)==0) co5300_worker(&sc);
    assert(ncalls==2 && calls[0].cmd==0x11 && calls[1].cmd==0x2a &&
        sc.sc_brightness_sent==0);
    /* The whole picture comes first, then the display and its light. */
    fail_call=0; expected_wait_ticks=50; sc.sc_asleep=true;
    sc.sc_stop=false; ncalls=0;
    if (setjmp(worker_return)==0) co5300_worker(&sc);
    assert(ncalls==6 && calls[0].cmd==0x11 && calls[1].cmd==0x2a &&
        calls[3].cmd==0x2c && calls[3].len==32 && calls[4].cmd==0x29 &&
        calls[5].cmd==0x51 && calls[5].data[0]==0x40 && !sc.sc_asleep);
    /* Each command of the sleep can fail: 28 keeps the panel awake. */
    for (int step=2; step<=3; step++) {
        assert(co5300_set_brightness(&sc,0)==0);
        sc.sc_brightness_sent=0x40; sc.sc_asleep=false; fail_call=step;
        expected_wait_ticks=200; sc.sc_stop=false; ncalls=0; reports=0;
        if (setjmp(worker_return)==0) co5300_worker(&sc);
        assert(ncalls==step && sc.sc_asleep==(step==3) && reports==step-2);
    }
    /* Without 29 the display is dark, so the brightness waits. */
    assert(co5300_set_brightness(&sc,0x40)==0);
    fail_call=5; expected_wait_ticks=50; sc.sc_stop=false; ncalls=0;
    if (setjmp(worker_return)==0) co5300_worker(&sc);
    assert(ncalls==5 && calls[4].cmd==0x29 && sc.sc_brightness_sent==0);
    fail_call=0;
    stops=0;
    uint8_t bright[]={0x51,1,0,0,0x80};
    assert(co5300_init_sequence(&sc,bright,sizeof(bright))==0 &&
        sc.sc_brightness_sent==0x80);
    sc.sc_brightness=-1;
    fake_ticks=108; expected_wait_ticks=50;

    /* The thread resets and configures the panel before the first scan. */
    sc.sc_reset=(void *)0x77; sc.sc_init=init; sc.sc_initlen=sizeof(init);
    sc.sc_speed=40000000; sc.sc_stop=false; memset(dirty3,1,sizeof(dirty3));
    ncalls=0; waits=0; delays=0;
    if (setjmp(worker_return)==0) co5300_thread(&sc);
    assert(!strcmp(gpio_log,"10") && config_speed==40000000 && delays==4);
    assert(ncalls==5 && calls[0].cmd==0x11 && calls[1].cmd==0x36 &&
        calls[2].cmd==0x2a && waits==1 && stops==0 && exit_error==0);
    /* Without a reset line it sends the software reset first. */
    sc.sc_reset=NULL; sc.sc_stop=false; ncalls=0; waits=0; gpio_log[0]=0;
    expected_wait_ticks=50;
    if (setjmp(worker_return)==0) co5300_thread(&sc);
    assert(gpio_log[0]==0 && calls[0].cmd==0x01 && calls[1].cmd==0x11);
    /* A failed setup reports the error and waits for the stop request. */
    for (int step=0; step<2; step++) {
        sc.sc_stop=false; sc.sc_last_error=0; ncalls=0; reports=0; waits=0; stops=0;
        config_error=step==0 ? EIO : 0; fail_call=step==0 ? 0 : 2; fail_errno=EIO;
        if (setjmp(worker_return)==0) co5300_thread(&sc);
        assert(exit_error==EIO && sc.sc_last_error==EIO && reports==1 &&
            stops==1 && waits==0 && ncalls==(step==0 ? 0 : 2));
    }
    puts("PASS CO5300 width selection, pixel wire format, init and mmap bounds");
}
'''
a.work.mkdir(parents=True, exist_ok=True)
cfile = a.work / 'co5300-test.c'
exe = a.work / 'co5300-test'
names = ('co5300_get_tx_width', 'co5300_height_valid', 'co5300_send', 'co5300_ticks', 'co5300_scan_ticks', 'co5300_pause', 'co5300_init_valid', 'co5300_init_sequence', 'co5300_swap', 'co5300_differs', 'co5300_to_wire', 'co5300_capture', 'co5300_send_window', 'co5300_complete', 'co5300_flush', 'co5300_all_columns', 'co5300_split', 'co5300_touch', 'co5300_scan', 'co5300_sysctl_status', 'co5300_sysctl_diagnostic', 'co5300_mmap_valid', 'co5300_mmap', 'co5300_setmode', 'co5300_collect', 'co5300_get_brightness', 'co5300_set_brightness', 'co5300_update_brightness', 'co5300_sleep', 'co5300_wake', 'co5300_worker', 'co5300_panel_init', 'co5300_thread')
cfile.write_text(prefix + ''.join(extract(n) for n in names) + suffix)
subprocess.run([str(cc), '-fuse-ld=lld', '-std=c11', '-Wall', '-Wextra', '-Werror',
                '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                str(cfile), '-o', str(exe)], env=env, check=True)
subprocess.run([str(exe)], env=env, check=True)
