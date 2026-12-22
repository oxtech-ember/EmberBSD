#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD (AI-assisted), a full TX queue and a restart of iwx.
"""Run the actual TX completion, flush, watchdog and firmware load paths.

A queue with frames on it keeps its watchdog until the firmware releases
them.  A full send queue starts again after each pause.  A restart does
not need new contiguous memory.
"""
import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

NAMES = (("void", "iwx_txq_advance"), ("void", "iwx_clear_oactive"),
         ("void", "iwx_rx_tx_cmd"), ("void", "iwx_rx_ba_notif"),
         ("void", "iwx_reset_tx_ring"), ("int", "iwx_flush_sta_tids"),
         ("int", "iwx_flush_sta"), ("void", "iwx_watchdog"),
         ("int", "iwx_ctxt_info_alloc_dma"), ("int", "iwx_get_num_sections"),
         ("int", "iwx_init_fw_sec"), ("int", "iwx_load_firmware"),
         ("void", "iwx_tx_resume"), ("int", "iwx_dma_contig_keep"))

PRELUDE = r'''
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#define IFF_UP 1
#define IFF_RUNNING 2
#define IFF_OACTIVE 4
#define IFF_DEBUG 8
#define IWX_FLAG_TXFLUSH 0x40
#define IWX_FLAG_SHUTDOWN 0x100
#define IWX_DEVICE_FAMILY_AX210 7
#define IWX_UCODE_TYPE_REGULAR 1
#define IWX_CPU1_CPU2_SEPARATOR_SECTION 0xFFFFCCCC
#define IWX_PAGING_SEPARATOR_SECTION 0xAAAABBBB
#define IWX_CMD_WANT_RESP 1
#define IWX_CMD_FAILED_MSK 0x40
#define IWX_TXPATH_FLUSH 0x1e
#define IWX_TX_STATUS_MSK 0xff
#define IWX_TX_STATUS_SUCCESS 0x01
#define IWX_TX_STATUS_DIRECT_DONE 0x02
#define IWX_RBUF_SIZE 2048
#define IWX_TX_FLUSH_QUEUE_RSP 16
#define EINVAL_ 22
#define ENOMEM 12
#define EIO 5
#define EINVAL 22
#define M_DEVBUF 0
#define M_ZERO 1
#define M_NOWAIT 2
#define BUS_DMASYNC_POSTREAD 2
#define BUS_DMASYNC_PREWRITE 4
#define BUS_DMASYNC_POSTWRITE 8
#define SEC_TO_NSEC(n) (n)
/* Some hosts define these in headers that <stdlib.h> includes. */
#ifndef le16toh
#define le16toh(x) (x)
#endif
#ifndef le32toh
#define le32toh(x) (x)
#endif
#ifndef htole16
#define htole16(x) (x)
#endif
#ifndef htole32
#define htole32(x) (x)
#endif
#ifndef htole64
#define htole64(x) (x)
#endif
#define nitems(a) (sizeof(a) / sizeof((a)[0]))
#define IC2IFP(ic) ((ic)->ic_ifp)
#define DPRINTF(x) do { } while (0)
#define KASSERT(x) CHECK(x)
#define splassert(x) do { } while (0)
#define __packed __attribute__((__packed__))
struct mbuf { int unused; };
struct ifqueue { int ifq_len; };
#define IFQ_IS_EMPTY(q) ((q)->ifq_len == 0)
struct ifnet { void *if_softc; int if_flags, if_timer;
    struct ifqueue if_snd; void (*if_start)(struct ifnet *); };
struct ieee80211com { struct ifnet *ic_ifp; int ic_state; void *ic_bss; };
struct task { int pending; };
typedef void *bus_dma_tag_t;
typedef size_t bus_size_t;
struct iwx_dma_info { void *map, *vaddr; uint64_t paddr; size_t size; };
struct iwx_dmamap { size_t dm_mapsize; };
struct iwx_tx_data { struct mbuf *m; struct iwx_dmamap *map; void *in; };
struct iwx_node;
#define IWX_STATION_ID 0
struct iwx_tfh_tfd { uint64_t tbs; };
'''

TYPES = r'''
struct iwx_cmd_header { uint8_t code, flags, idx, qid; };
struct iwx_rx_packet { uint32_t len_n_flags; struct iwx_cmd_header hdr;
    uint8_t data[512]; };
struct iwx_rx_data { void *map; };
struct iwx_host_cmd { uint32_t id; const void *data[2]; int len[2], flags;
    size_t resp_pkt_len; struct iwx_rx_packet *resp_pkt; };
struct iwx_fw_onesect { const void *fws_data; uint32_t fws_len, fws_devoff; };
struct iwx_fw_sects { struct iwx_fw_onesect fw_sect[16]; int fw_count; };
struct iwx_fw_info { struct iwx_fw_sects fw_sects[2]; };
struct iwx_context_info_dram { uint64_t umac_img[8], lmac_img[8],
    virtual_img[8]; };
struct iwx_self_init_dram { struct iwx_dma_info *fw; int lmac_cnt, umac_cnt;
    struct iwx_dma_info *paging; int paging_cnt; };
struct iwx_softc {
    struct ieee80211com sc_ic; void *sc_dev; void *sc_dmat, *sc_initq;
    struct task init_task; int sc_flags, sc_device_family, sc_generation;
    struct iwx_tx_ring txq[IWX_NUM_TX_QUEUES];
    int sc_tx_timer[IWX_NUM_TX_QUEUES];
    uint32_t qfullmsk, qenablemsk; int aggqid[8], first_data_qid;
    int max_tfd_queue_size;
    uint32_t sc_txq_bad_idx; struct timeval sc_txq_bad_last;
    struct { int uc_intr, uc_ok; } sc_uc;
    struct iwx_fw_info sc_fw; struct iwx_self_init_dram init_dram;
    struct iwx_dma_info iml_dma;
    int sc_dbg_tx_ok, sc_dbg_tx_fail, sc_dbg_tx_retries, sc_dbg_tx_nstatus;
    uint32_t sc_dbg_tx_rate; uint16_t sc_dbg_tx_status[4];
};
'''

SUPPORT = r'''
static unsigned checks, failures;
static char message[256];
#define report(...) (snprintf(message, sizeof(message), __VA_ARGS__), \
    fputs(message, stdout))
#define CHECK(x) do { checks++; if (!(x)) { failures++; \
    fprintf(stderr, "%d: %s\n", __LINE__, #x); } } while (0)
static struct iwx_softc sc;
static struct ifnet the_if, *ifp = &the_if;
static struct mbuf frame;
static struct iwx_dmamap map;
static int restarts, started;
static struct iwx_rx_packet flush_answer;
static struct iwx_context_info_dram ctxt_dram;
static const char *device_xname(void *dev) { (void)dev; return "iwx0"; }
static void bus_dmamap_sync(void *t, void *m, int o, size_t l, int f)
{ (void)t; (void)m; (void)o; (void)l; (void)f; }
static void bus_dmamap_unload(void *t, void *m) { (void)t; (void)m; }
static void m_freem(struct mbuf *m) { (void)m; }
static void iwx_clear_tx_desc(struct iwx_softc *s, struct iwx_tx_ring *r,
    int i) { (void)s; (void)r; (void)i; }
static void iwx_tx_update_byte_tbl(struct iwx_softc *s,
    struct iwx_tx_ring *r, int i, int a, int b)
{ (void)s; (void)r; (void)i; (void)a; (void)b; }
static void iwx_txd_done(struct iwx_softc *s, struct iwx_tx_data *d)
{ (void)s; d->m = NULL; }
static void iwx_dbg_report(struct iwx_softc *s) { (void)s; }
static int ratecheck(struct timeval *last, const struct timeval *i)
{ (void)last; (void)i; return 1; }
static uint32_t iwx_rx_packet_len(const struct iwx_rx_packet *p)
{ return p->len_n_flags; }
static size_t iwx_rx_packet_payload_len(const struct iwx_rx_packet *p)
{ return p->len_n_flags - sizeof(p->hdr); }
static void if_statinc(struct ifnet *i, int what) { (void)i; (void)what; }
enum { if_oerrors };
static int iwx_send_cmd(struct iwx_softc *s, struct iwx_host_cmd *h)
{ (void)s; h->resp_pkt = &flush_answer; return 0; }
static void iwx_free_resp(struct iwx_softc *s, struct iwx_host_cmd *h)
{ (void)s; (void)h; }
static int iwx_drain_sta(struct iwx_softc *s, void *in, int drain)
{ (void)s; (void)in; (void)drain; return 0; }
static void ieee80211_watchdog(struct ieee80211com *ic) { (void)ic; }
static void iwx_nic_error(struct iwx_softc *s) { (void)s; }
static void iwx_dump_driver_status(struct iwx_softc *s) { (void)s; }
static void task_add(void *q, struct task *t) { (void)q; (void)t; restarts++; }
/* As the real one: nothing goes while flushing or with OACTIVE. */
static void start_model(struct ifnet *i)
{
    if (!(i->if_flags & IFF_RUNNING) || (i->if_flags & IFF_OACTIVE) ||
        (sc.sc_flags & IWX_FLAG_TXFLUSH))
        return;
    if (i->if_snd.ifq_len > 0) { started++; i->if_snd.ifq_len = 0; }
}

/* Contiguous DMA memory: none after hours of uptime. */
static bool fragmented;
static int allocations;
static uint8_t dma_memory[4096];
static size_t dma_used;
static int iwx_dma_contig_alloc(void *tag, struct iwx_dma_info *dma,
    size_t size, size_t align)
{
    (void)tag; (void)align;
    dma->size = size;
    if (fragmented)
        return ENOMEM;
    /* Bus memory is not heap memory. */
    if (size > sizeof(dma_memory) - dma_used)
        return ENOMEM;
    dma->vaddr = dma_memory + dma_used;
    dma_used += size;
    dma->paddr = (uintptr_t)dma->vaddr;
    allocations++;
    return 0;
}
static void iwx_dma_contig_free(struct iwx_dma_info *dma)
{ dma->vaddr = NULL; }
static void *mallocarray(size_t n, size_t s, int t, int f)
{ (void)t; (void)f; return calloc(n ? n : 1, s); }
static void iwx_free(void *p, int t, size_t s)
{ (void)t; (void)s; free(p); }
static int iwx_ctxt_info_alloc_dma(struct iwx_softc *,
    const struct iwx_fw_onesect *, struct iwx_dma_info *);
static int iwx_init_fw_sec(struct iwx_softc *, const struct iwx_fw_sects *,
    struct iwx_context_info_dram *);
static int iwx_get_num_sections(const struct iwx_fw_sects *, int);
static int iwx_ctxt_info_gen3_init(struct iwx_softc *s,
    const struct iwx_fw_sects *fws)
{ return iwx_init_fw_sec(s, fws, &ctxt_dram); }
static int iwx_ctxt_info_init(struct iwx_softc *s,
    const struct iwx_fw_sects *fws)
{ return iwx_init_fw_sec(s, fws, &ctxt_dram); }
static int tsleep_nsec(void *c, int p, const char *w, int t)
{ (void)c; (void)p; (void)w; (void)t; sc.sc_uc.uc_ok = 1; return 0; }
static void iwx_dump_fwload_state(struct iwx_softc *s) { (void)s; }
'''

TESTS = r'''
/* A ring of `queued' frames, its timer and the flags as iwx_tx leaves them. */
static struct iwx_tx_ring *
fill(int qid, int queued)
{
    static struct iwx_tfh_tfd desc[IWX_NUM_TX_QUEUES][IWX_TX_RING_COUNT];
    static uint8_t bc_tbl[IWX_NUM_TX_QUEUES][16];
    struct iwx_tx_ring *ring = &sc.txq[qid];

    memset(ring, 0, sizeof(*ring));
    memset(desc[qid], 0, sizeof(desc[qid]));
    memset(bc_tbl[qid], 0, sizeof(bc_tbl[qid]));
    ring->qid = qid;
    ring->desc = desc[qid];
    ring->desc_dma.size = 16;
    ring->bc_tbl.size = 16;
    ring->bc_tbl.vaddr = bc_tbl[qid];
    for (int i = 0; i < IWX_TX_RING_COUNT; i++)
        ring->data[i].map = &map;
    for (int i = 0; i < queued; i++)
        ring->data[i].m = &frame;
    ring->queued = queued;
    ring->cur = ring->cur_hw = queued;
    sc.qenablemsk |= 1 << qid;
    sc.sc_tx_timer[qid] = 15;
    ifp->if_timer = 1;
    if (queued > IWX_TX_RING_HIMARK) {
        sc.qfullmsk |= 1 << qid;
        ifp->if_flags |= IFF_OACTIVE;
        ifp->if_snd.ifq_len = 256;
    }
    return ring;
}

static void
reset(void)
{
    memset(&sc, 0, sizeof(sc));
    sc.sc_ic.ic_ifp = ifp;
    sc.max_tfd_queue_size = 65536;
    sc.sc_device_family = IWX_DEVICE_FAMILY_AX210;
    sc.first_data_qid = 1;
    memset(ifp, 0, sizeof(*ifp));
    ifp->if_softc = &sc;
    ifp->if_flags = IFF_UP | IFF_RUNNING;
    ifp->if_start = start_model;
    restarts = started = 0;
}

static void
ba(int qid, int index)
{
    struct iwx_rx_packet pkt;
    struct iwx_compressed_ba_notif *n = (void *)pkt.data;

    memset(&pkt, 0, sizeof(pkt));
    n->tfd_cnt = 1;
    n->tfd[0].q_num = qid;
    n->tfd[0].tfd_index = index;
    pkt.len_n_flags = sizeof(pkt.hdr) + sizeof(*n) + sizeof(n->tfd[0]);
    iwx_rx_ba_notif(&sc, &pkt);
}

/* The TX answer of an A-MPDU: it releases no frame by itself. */
static void
ampdu_answer(int qid)
{
    struct iwx_rx_packet pkt;
    struct iwx_rx_data data = { 0 };
    struct iwx_tx_resp *r = (void *)pkt.data;

    memset(&pkt, 0, sizeof(pkt));
    pkt.hdr.qid = qid;
    r->frame_count = 2;
    pkt.len_n_flags = sizeof(pkt.hdr) + sizeof(*r) + 4 +
        2 * sizeof(r->status);
    iwx_rx_tx_cmd(&sc, &pkt, &data);
}

/* Seconds until the driver asks for its restart, or 0. */
static int
seconds_to_restart(void)
{
    for (int i = 1; i <= 60; i++) {
        if (ifp->if_timer == 0)
            return 0;
        iwx_watchdog(ifp);
        if (restarts)
            return i;
    }
    return 0;
}

static void
test_stall(void)
{
    /* The firmware stops releasing a full queue. */
    reset();
    fill(2, 225);
    ampdu_answer(2);
    CHECK(seconds_to_restart() == 15);

    /* A part is released, the rest stays: the watchdog stays. */
    reset();
    fill(2, 225);
    iwx_watchdog(ifp);
    iwx_watchdog(ifp);
    ba(2, 100);
    CHECK(sc.txq[2].queued == 125);
    CHECK(sc.sc_tx_timer[2] == 15);
    CHECK(seconds_to_restart() == 15);

    /* An answer without a released frame is no progress. */
    reset();
    fill(2, 40);
    for (int i = 0; i < 5; i++)
        iwx_watchdog(ifp);
    ba(2, 0);
    CHECK(sc.sc_tx_timer[2] == 10);
    CHECK(seconds_to_restart() == 10);

    /* All released: nothing to watch. */
    reset();
    fill(2, 225);
    ba(2, 225);
    CHECK(sc.txq[2].queued == 0);
    CHECK(sc.qfullmsk == 0 && !(ifp->if_flags & IFF_OACTIVE));
    CHECK(started == 1);
    CHECK(seconds_to_restart() == 0);

    /* The default data queue gets a Block Ack release too. */
    reset();
    fill(1, 30);
    ba(1, 30);
    CHECK(sc.txq[1].queued == 0);
}

/* An index that the queue does not hold releases nothing. */
static void
test_index(void)
{
    struct iwx_tx_ring *ring;

    reset();
    ring = fill(2, 225);
    ba(2, 100);
    CHECK(ring->queued == 125 && ring->tail_hw == 100);
    iwx_watchdog(ifp);
    /* The same index again is not an error. */
    ba(2, 100);
    CHECK(ring->queued == 125 && sc.sc_txq_bad_idx == 0);
    /* An old index: one behind the tail. */
    ba(2, 99);
    CHECK(ring->queued == 125 && ring->tail_hw == 100);
    CHECK(sc.sc_txq_bad_idx == 1);
    CHECK(strstr(message, "release index 99") != NULL);
    /* The rejected index is no progress. */
    CHECK(sc.sc_tx_timer[2] == 14);
    /* An index past the last queued frame. */
    ba(2, 226);
    CHECK(ring->queued == 125 && ring->tail_hw == 100);
    CHECK(sc.sc_txq_bad_idx == 2);
    ba(2, 225);
    CHECK(ring->queued == 0 && sc.sc_txq_bad_idx == 2);

    /* Sixteen frames across the wrap of the hardware index. */
    reset();
    ring = fill(2, 0);
    ring->tail_hw = 65530;
    ring->cur_hw = 10;
    ring->tail = 65530 % IWX_TX_RING_COUNT;
    ring->cur = 10;
    for (int i = 0; i < 16; i++)
        ring->data[(ring->tail + i) % IWX_TX_RING_COUNT].m = &frame;
    ring->queued = 16;
    ba(2, 65529);
    CHECK(ring->queued == 16 && sc.sc_txq_bad_idx == 1);
    ba(2, 5);
    CHECK(ring->queued == 5 && ring->tail_hw == 5);
    CHECK(sc.sc_txq_bad_idx == 1);
}

static void
test_report(void)
{
    /* The count says 7 frames, three slots hold one. */
    reset();
    fill(2, 3)->queued = 7;
    CHECK(seconds_to_restart() == 15);
    CHECK(strstr(message, "keeps 7 frames in 3 slots") != NULL);
}

static void
test_flush(void)
{
    struct iwx_tx_path_flush_cmd_rsp *r = (void *)flush_answer.data;

    reset();
    fill(2, 225)->tid = 0;
    memset(&flush_answer, 0, sizeof(flush_answer));
    r->num_flushed_queues = 1;
    r->queues[0].queue_num = 2;
    r->queues[0].read_after_flush = 225;
    flush_answer.len_n_flags = sizeof(flush_answer.hdr) + sizeof(*r);
    CHECK(iwx_flush_sta(&sc, NULL) == 0);
    CHECK(sc.txq[2].queued == 0);
    CHECK(sc.qfullmsk == 0 && !(ifp->if_flags & IFF_OACTIVE));
    /* The send queue is full: nothing else calls if_start. */
    CHECK(started == 1);
    CHECK(sc.sc_tx_timer[2] == 0);

    /* A reset queue is empty and has no watchdog. */
    reset();
    fill(2, 10);
    iwx_reset_tx_ring(&sc, &sc.txq[2]);
    CHECK(sc.sc_tx_timer[2] == 0);
}

static void
test_memory(void)
{
    static const char lmac[64] = "lmac", umac[64] = "umac",
        page[64] = "page";
    struct iwx_fw_sects *f;
    uint64_t first;
    int before;

    reset();
    f = &sc.sc_fw.fw_sects[IWX_UCODE_TYPE_REGULAR];
    f->fw_sect[0] = (struct iwx_fw_onesect){ lmac, 64, 0 };
    f->fw_sect[1] = (struct iwx_fw_onesect){ NULL, 0,
        IWX_CPU1_CPU2_SEPARATOR_SECTION };
    f->fw_sect[2] = (struct iwx_fw_onesect){ umac, 64, 0 };
    f->fw_sect[3] = (struct iwx_fw_onesect){ NULL, 0,
        IWX_PAGING_SEPARATOR_SECTION };
    f->fw_sect[4] = (struct iwx_fw_onesect){ page, 64, 0 };
    f->fw_count = 5;
    fragmented = false;
    CHECK(iwx_load_firmware(&sc) == 0);
    first = ctxt_dram.virtual_img[0];
    before = allocations;
    /* The firmware writes its paging memory while it runs. */
    if (sc.init_dram.paging && sc.init_dram.paging[0].vaddr)
        memcpy(sc.init_dram.paging[0].vaddr, "used", 5);
    /* A stop releases nothing of it: check_callers(). */

    fragmented = true;
    CHECK(iwx_load_firmware(&sc) == 0);
    CHECK(allocations == before);
    CHECK(ctxt_dram.virtual_img[0] == first);
    CHECK(sc.init_dram.paging != NULL &&
        sc.init_dram.paging[0].vaddr != NULL &&
        !strcmp(sc.init_dram.paging[0].vaddr, "page"));

    /* The driver keeps these arrays for the life of the device. */
    iwx_free(sc.init_dram.fw, M_DEVBUF, 0);
    iwx_free(sc.init_dram.paging, M_DEVBUF, 0);
}

int
main(void)
{
    test_stall();
    test_index();
    test_report();
    test_flush();
    test_memory();
    printf("iwx txq: %u checks, %u failures\n", checks, failures);
    return failures != 0;
}
'''


def function(source, kind, name):
    found = re.search(rf"(?ms)^{kind}\n{name}\(.*?^}}\n", source)
    if found is None:
        raise SystemExit(f"not found: {name}")
    return found[0]


def struct(source, name):
    found = re.search(rf"(?ms)^struct {name} \{{.*?^\}}[^;]*;[^\n]*\n", source)
    if found is None:
        raise SystemExit(f"not found: struct {name}")
    return found[0]


def define(source, name):
    found = re.search(rf"(?m)^#define[ \t]+{name}[ \t].*$", source)
    if found is None:
        raise SystemExit(f"not found: {name}")
    return re.sub(r"/\*.*", "", found[0]) + "\n"


def check_callers(source):
    """The parts that this fixture does not run."""
    # The driver has no lock for its rings.  if_start, the watchdog, the
    # tasks and the callouts hold the kernel lock; so must the interrupt.
    found = re.search(r"softint_establish\(([^,]*),\s*iwx_softintr", source)
    if found is None:
        raise SystemExit("not found: the iwx softint")
    if "SOFTINT_MPSAFE" in found[1]:
        raise SystemExit("TX completion runs without the kernel lock")
    stop = function(source, "void", "iwx_stop")
    if "IFQ_PURGE(&ifp->if_snd)" not in stop:
        raise SystemExit("a restart keeps a full send queue")
    device = function(source, "void", "iwx_stop_device")
    if re.search(r"iwx_dma_contig_free|iwx_ctxt_info_free", device):
        raise SystemExit("a stop releases firmware load memory")
    tx = function(source, "int", "iwx_tx")
    if re.search(r"sc_tx_timer\[ring->qid\] == 0", tx) is None:
        raise SystemExit("each new frame restarts the TX watchdog")
    if function(source, "void", "iwx_newstate_task").count(
            "iwx_tx_resume(sc);") != 1:
        raise SystemExit("RUN does not start a waiting send queue")
    if re.search(r"sc->sc_sae_replacing = false;\s+iwx_tx_resume\(sc\);",
                 source) is None:
        raise SystemExit("a new SAE key does not start the send queue")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=os.environ.get("CC", "cc"))
    parser.add_argument("--cflags", default="")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    source = (root / "sys/dev/pci/if_iwx.c").read_text()
    reg = (root / "sys/dev/pci/if_iwxreg.h").read_text()
    var = (root / "sys/dev/pci/if_iwxvar.h").read_text()
    text = PRELUDE
    for name in ("IWX_MAX_TID_COUNT", "IWX_DQA_CMD_QUEUE",
                 "IWX_DQA_MGMT_QUEUE", "IWX_FIRST_AGG_TX_QUEUE",
                 "IWX_LAST_AGG_TX_QUEUE", "IWX_NUM_TX_QUEUES",
                 "IWX_TFD_QUEUE_SIZE_MAX", "IWX_DEFAULT_QUEUE_SIZE"):
        text += define(reg, name)
    for name in ("IWX_TX_RING_COUNT", "IWX_TX_RING_LOMARK",
                 "IWX_TX_RING_HIMARK"):
        text += define(var, name)
    found = re.search(r"(?m)^#define[ \t]+IWX_TX_WD_SECS[ \t].*$", var)
    text += found[0] + "\n" if found else ""
    head, rest = TYPES.split("struct iwx_cmd_header", 1)
    text += head + struct(var, "iwx_tx_ring")
    for name in ("iwx_agg_tx_status", "iwx_tx_resp", "iwx_compressed_ba_tfd",
                 "iwx_compressed_ba_ratid", "iwx_compressed_ba_notif",
                 "iwx_tx_path_flush_cmd", "iwx_flush_queue_info",
                 "iwx_tx_path_flush_cmd_rsp"):
        text += struct(reg, name)
    text += "struct iwx_cmd_header" + rest + SUPPORT
    bodies = [function(source, kind, name) for kind, name in NAMES]
    bodies = [b.replace("printf(", "report(")
              if re.search(r"\niwx_(watchdog|txq_advance)\(", b) else b
              for b in bodies]
    protos = "".join(
        re.match(r"(?s)^.*?\)\n\{", body)[0][:-2].replace("\n", " ", 1) + ";\n"
        for body in bodies)
    text += protos + "\n".join(bodies) + TESTS
    with tempfile.TemporaryDirectory(prefix="iwx-txq-") as work:
        path = Path(work) / "contract.c"
        test = Path(work) / "test"
        path.write_text(text)
        subprocess.run([*shlex.split(args.cc), "-std=gnu11", "-Wall",
                        "-Wextra", "-Werror", "-Wno-unused-function",
                        "-Wno-unused-parameter", "-Wno-sign-compare",
                        *shlex.split(args.cflags), str(path), "-o",
                        str(test)], check=True)
        runner = os.environ.get("TEST_RUNNER")
        status = subprocess.run(
            [*([runner] if runner else []), str(test)]).returncode
    if status:
        raise SystemExit(status)
    check_callers(source)


if __name__ == "__main__":
    main()
