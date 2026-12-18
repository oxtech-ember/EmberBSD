/* $NetBSD: bwfm.c,v 1.46 2026/12/13 12:40:14 jmcneill Exp $ */
/* $OpenBSD: bwfm.c,v 1.5 2017/10/16 22:27:16 patrick Exp $ */
/*
 * Copyright (c) 2010-2016 Broadcom Corporation
 * Copyright (c) 2016,2017 Patrick Wildt <patrick@blueri.se>
 *
 * Permission to use, copy, modify, and/or distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#include <sys/param.h>
#include <sys/types.h>

#include <sys/buf.h>
#include <sys/device.h>
#include <sys/kernel.h>
#include <sys/kauth.h>
#include <sys/kmem.h>
#include <sys/pool.h>
#include <sys/queue.h>
#include <sys/socket.h>
#include <sys/systm.h>
#include <sys/workqueue.h>
#include <sys/cpu.h>

#include <net/bpf.h>
#include <net/if.h>
#include <net/if_dl.h>
#include <net/if_ether.h>
#include <net/if_media.h>
#include <net/route.h>

#include <netinet/in.h>

#include <net80211/ieee80211_var.h>
#include <net80211/ieee80211_beacon_ies.h>

#include <dev/firmload.h>

#include <dev/ic/bwfmreg.h>
#include <dev/ic/bwfmvar.h>
#include <dev/ic/bwfm_sae.h>
#include <net80211/ieee80211_rsn.h>
#include <net80211/ieee80211_sta.h>
#include <dev/ic/bwfm_scan.h>

/* #define BWFM_DEBUG */
#ifdef BWFM_DEBUG
#define DPRINTF(x)	do { if (bwfm_debug > 0) printf x; } while (0)
#define DPRINTFN(n, x)	do { if (bwfm_debug >= (n)) printf x; } while (0)
static int bwfm_debug = 1;
#else
#define DPRINTF(x)	do { ; } while (0)
#define DPRINTFN(n, x)	do { ; } while (0)
#endif

#define DEVNAME(sc)	device_xname((sc)->sc_dev)

void	 bwfm_start(struct ifnet *);
int	 bwfm_init(struct ifnet *);
void	 bwfm_stop(struct ifnet *, int);
void	 bwfm_watchdog(struct ifnet *);
int	 bwfm_ioctl(struct ifnet *, u_long, void *);
int	 bwfm_media_change(struct ifnet *);

int	 bwfm_send_mgmt(struct ieee80211com *, struct ieee80211_node *,
	     int, int);
void	 bwfm_recv_mgmt(struct ieee80211com *, struct mbuf *,
	     struct ieee80211_node *, int, int, uint32_t);
int	 bwfm_key_set(struct ieee80211com *, const struct ieee80211_key *,
	     const uint8_t[IEEE80211_ADDR_LEN]);
int	 bwfm_key_delete(struct ieee80211com *, const struct ieee80211_key *);
int	 bwfm_newstate(struct ieee80211com *, enum ieee80211_state, int);
void	 bwfm_newstate_cb(struct bwfm_softc *, struct bwfm_cmd_newstate *);
void	 bwfm_newassoc(struct ieee80211_node *, int);
void	 bwfm_task(struct work *, void *);
static void bwfm_report_cb(struct bwfm_softc *);
static void bwfm_link_check_cb(struct bwfm_softc *, uint32_t);
static void bwfm_sae_probe(struct bwfm_softc *);
static int bwfm_sae_ioctl(struct bwfm_softc *, u_long, struct ieee80211req *);
static int bwfm_sae_connect(struct bwfm_softc *);
static int bwfm_set_mfp(struct bwfm_softc *, uint32_t);
static void bwfm_sae_event(struct bwfm_softc *, const struct bwfm_event *, size_t);

int	 bwfm_chip_attach(struct bwfm_softc *);
int	 bwfm_chip_detach(struct bwfm_softc *, int);
struct bwfm_core *bwfm_chip_get_core(struct bwfm_softc *, int);
struct bwfm_core *bwfm_chip_get_pmu(struct bwfm_softc *);
int	 bwfm_chip_ai_isup(struct bwfm_softc *, struct bwfm_core *);
void	 bwfm_chip_ai_disable(struct bwfm_softc *, struct bwfm_core *,
	     uint32_t, uint32_t);
void	 bwfm_chip_ai_reset(struct bwfm_softc *, struct bwfm_core *,
	     uint32_t, uint32_t, uint32_t);
void	 bwfm_chip_dmp_erom_scan(struct bwfm_softc *);
int	 bwfm_chip_dmp_get_regaddr(struct bwfm_softc *, uint32_t *,
	     uint32_t *, uint32_t *);
int	 bwfm_chip_cr4_set_active(struct bwfm_softc *, const uint32_t);
void	 bwfm_chip_cr4_set_passive(struct bwfm_softc *);
int	 bwfm_chip_ca7_set_active(struct bwfm_softc *, const uint32_t);
void	 bwfm_chip_ca7_set_passive(struct bwfm_softc *);
int	 bwfm_chip_cm3_set_active(struct bwfm_softc *);
void	 bwfm_chip_cm3_set_passive(struct bwfm_softc *);
void	 bwfm_chip_socram_ramsize(struct bwfm_softc *, struct bwfm_core *);
void	 bwfm_chip_sysmem_ramsize(struct bwfm_softc *, struct bwfm_core *);
void	 bwfm_chip_tcm_ramsize(struct bwfm_softc *, struct bwfm_core *);
void	 bwfm_chip_tcm_rambase(struct bwfm_softc *);

void     bwfm_process_blob(struct bwfm_softc *, const char *, uint8_t **,
	     size_t *);
int	 bwfm_proto_bcdc_query_dcmd(struct bwfm_softc *, int,
	     int, char *, size_t *);
int	 bwfm_proto_bcdc_set_dcmd(struct bwfm_softc *, int,
	     int, char *, size_t);

int	 bwfm_fwvar_cmd_get_data(struct bwfm_softc *, int, void *, size_t);
int	 bwfm_fwvar_cmd_set_data(struct bwfm_softc *, int, void *, size_t);
int	 bwfm_fwvar_cmd_get_int(struct bwfm_softc *, int, uint32_t *);
int	 bwfm_fwvar_cmd_set_int(struct bwfm_softc *, int, uint32_t);
int	 bwfm_fwvar_var_get_data(struct bwfm_softc *, const char *, void *, size_t);
int	 bwfm_fwvar_var_set_data(struct bwfm_softc *, const char *, void *, size_t);
int	 bwfm_fwvar_var_get_int(struct bwfm_softc *, const char *, uint32_t *);
int	 bwfm_fwvar_var_set_int(struct bwfm_softc *, const char *, uint32_t);

struct ieee80211_channel *bwfm_bss2chan(struct bwfm_softc *, struct bwfm_bss_info *);
int	 bwfm_scan(struct bwfm_softc *, const uint16_t *, size_t);
static int bwfm_sta_mgmt(struct ieee80211com *, struct ieee80211req_sta_mgmt *);
static void bwfm_sta_mgmt_cb(struct bwfm_softc *, struct ieee80211req_sta_mgmt *);
static void bwfm_sta_tx_done(struct bwfm_softc *, int, bool, bool);
static bool bwfm_sta_ready(struct bwfm_softc *);
static void bwfm_sta_scan_cancel(struct bwfm_softc *);
static void bwfm_sta_scan_done(struct bwfm_softc *, bool);
static bool bwfm_sta_scan_defer_legacy(struct bwfm_softc *);
static void bwfm_sta_scan_reset(struct bwfm_softc *);
int	 bwfm_connect(struct bwfm_softc *);
static int bwfm_sta_wnm(struct bwfm_softc *, bool);
static void bwfm_sta_assoc_ies(struct bwfm_softc *);
void	 bwfm_get_sta_info(struct bwfm_softc *, struct ifmediareq *);

void	 bwfm_rx(struct bwfm_softc *, struct mbuf *);
void	 bwfm_rx_event(struct bwfm_softc *, struct mbuf *);
void	 bwfm_rx_event_cb(struct bwfm_softc *, struct mbuf *, uint32_t);
void	 bwfm_scan_node(struct bwfm_softc *, struct bwfm_bss_info *, size_t);

static const uint8_t bwfm_2ghz_channels[] = {
	1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13,
};
static const uint8_t bwfm_5ghz_channels[] = {
	34, 36, 38, 40, 42, 44, 46, 48, 52, 56, 60, 64, 100, 104, 108, 112,
	116, 120, 124, 128, 132, 136, 140, 144, 149, 153, 157, 161, 165,
};

const struct bwfm_proto_ops bwfm_proto_bcdc_ops = {
	.proto_query_dcmd = bwfm_proto_bcdc_query_dcmd,
	.proto_set_dcmd = bwfm_proto_bcdc_set_dcmd,
};

static const struct {
	const char *suffix;
	const char *description;
} bwfm_firmware_filetypes[] = {
	[BWFM_FILETYPE_UCODE] = {
		.suffix = "bin",
		.description = "Firmware",
	},
	[BWFM_FILETYPE_NVRAM] = {
		.suffix = "txt",
		.description = "NVRAM",
	},
	[BWFM_FILETYPE_CLM] = {
		.suffix = "clm_blob",
		.description = "CLM",
	},
	[BWFM_FILETYPE_TXCAP] = {
		.suffix = "txcap_blob",
		.description = "TXCAP",
	},
	[BWFM_FILETYPE_CAL] = {
		.suffix = "cal_blob",
		.description = "CAL",
	},
};

static void
bwfm_firmware_read_file(struct bwfm_softc * const sc,
    const struct bwfm_firmware_selector * const fwp,
    struct bwfm_firmware_context * const ctx,
    unsigned int const which)
{
	firmware_handle_t fwh;
	char *names[2];
	void *data;
	size_t size;
	int i, error;

	names[1] = kmem_asprintf("%s.%s", fwp->fwsel_basename,
	    bwfm_firmware_filetypes[which].suffix);
	names[0] = ctx->ctx_model ? kmem_asprintf("%s.%s.%s",
	    fwp->fwsel_basename, ctx->ctx_model,
	    bwfm_firmware_filetypes[which].suffix) : NULL;

	aprint_verbose_dev(sc->sc_dev, "%s file default:    %s\n",
	    bwfm_firmware_filetypes[which].description, names[1]);
	if (names[0]) {
		aprint_verbose_dev(sc->sc_dev, "%s file model-spec: %s\n",
		    bwfm_firmware_filetypes[which].description, names[0]);
	}

	for (i = 0; i < 2; i++) {
		if (names[i] == NULL)
			continue;
		error = firmware_open("if_bwfm", names[i], &fwh);
		if (error == 0)
			break;
	}
	if (i == 2)
		goto out;

	aprint_verbose_dev(sc->sc_dev, "Found %s file: %s\n",
	    bwfm_firmware_filetypes[which].description, names[i]);

	error = firmware_read_alloc(fwh, SIZE_MAX, &data, &size);
	firmware_close(fwh);
	if (error) {
		aprint_error_dev(sc->sc_dev,
		    "failed to read %s file, error %d\n",
		    bwfm_firmware_filetypes[which].description,
		    error);
		goto out;
	}

	ctx->ctx_file[which].ctx_f_data = data;
	ctx->ctx_file[which].ctx_f_size = size;
 out:
	for (i = 0; i < 2; i++) {
		if (names[i])
			kmem_free(names[i], strlen(names[i])+1);
	}
}

void
bwfm_firmware_context_init(struct bwfm_firmware_context * const ctx,
    uint32_t const chip, uint32_t const chiprev, const char * const model,
    uint32_t req)
{
	memset(ctx, 0, sizeof(*ctx));
	ctx->ctx_chip = chip;
	ctx->ctx_chiprev = chiprev;
	ctx->ctx_model = model;

	/* all devices require ucode */
	ctx->ctx_req = req | BWFM_FWREQ(BWFM_FILETYPE_UCODE);
}

bool
bwfm_firmware_open(struct bwfm_softc * const sc,
    const struct bwfm_firmware_selector * const fwtab,
    struct bwfm_firmware_context * const ctx)
{
	const struct bwfm_firmware_selector *fwp;
	unsigned int i;

	KASSERT(fwtab != NULL);
	KASSERT(ctx != NULL);

	/* First locate the appropriate entry for this chip / rev. */
	for (fwp = fwtab; fwp->fwsel_basename != NULL; fwp++) {
		if (fwp->fwsel_chip == ctx->ctx_chip &&
		    fwp->fwsel_revmask & __BIT(ctx->ctx_chiprev))
		    	break;
	}
	if (fwp->fwsel_basename == NULL) {
		aprint_error_dev(sc->sc_dev,
		    "No firmware entry for chip 0x%x/%u rev %u model %s\n",
		    ctx->ctx_chip, ctx->ctx_chip, ctx->ctx_chiprev,
		    ctx->ctx_model);
		return false;
	}

	bool rv = true;

	/*
	 * Read in each file that the front-end has requested as
	 * either required or optional.
	 */
	for (i = 0; i < BWFM_NFILETYPES; i++) {
		if (ctx->ctx_req & (BWFM_FWREQ(i) | BWFM_FWOPT(i)))
			bwfm_firmware_read_file(sc, fwp, ctx, i);
		if ((ctx->ctx_req & BWFM_FWREQ(i)) &&
		    ctx->ctx_file[i].ctx_f_data == NULL) {
			aprint_error_dev(sc->sc_dev,
			    "%s file not available\n",
			    bwfm_firmware_filetypes[i].description);
			rv = false;
		}
	}

	if (rv == false)
		bwfm_firmware_close(ctx);

	return rv;
}

void
bwfm_firmware_close(struct bwfm_firmware_context * const ctx)
{
	for (int i = 0; i < BWFM_NFILETYPES; i++) {
		if (ctx->ctx_file[i].ctx_f_data == NULL)
			continue;
		firmware_free(ctx->ctx_file[i].ctx_f_data,
			      ctx->ctx_file[i].ctx_f_size);
		ctx->ctx_file[i].ctx_f_data = NULL;
	}
}

void *
bwfm_firmware_data(struct bwfm_firmware_context * const ctx,
    unsigned int const which, size_t *sizep)
{
	KASSERT(which < BWFM_NFILETYPES);
	KASSERT(sizep != NULL);

	*sizep = ctx->ctx_file[which].ctx_f_size;
	return ctx->ctx_file[which].ctx_f_data;
}

const char *
bwfm_firmware_description(unsigned int const which)
{
	KASSERT(which < BWFM_NFILETYPES);

	return bwfm_firmware_filetypes[which].description;
}

static int
bwfm_sysctl_txrate(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct bwfm_softc *sc = (struct bwfm_softc *)node.sysctl_data;
	struct ieee80211com *ic = &sc->sc_ic;
	struct bwfm_sta_info sta;
	uint8_t peer[IEEE80211_ADDR_LEN];
	uint32_t txrate = 0;

	/* Firmware queries can sleep while the peer changes. */
	if (sc->sc_detaching || ic->ic_state != IEEE80211_S_RUN ||
	    ic->ic_bss == NULL)
		goto out;
	IEEE80211_ADDR_COPY(peer, ic->ic_bss->ni_macaddr);

	memset(&sta, 0, sizeof(sta));
	memcpy(&sta, peer, sizeof(peer));

	if (bwfm_fwvar_var_get_data(sc, "sta_info", &sta, sizeof(sta)) ||
	    sc->sc_detaching || ic->ic_state != IEEE80211_S_RUN ||
	    ic->ic_bss == NULL || !IEEE80211_ADDR_EQ(peer, ic->ic_bss->ni_macaddr) ||
	    !IEEE80211_ADDR_EQ(peer, sta.ea) || le16toh(sta.ver) < 3 ||
	    le16toh(sta.len) < offsetof(struct bwfm_sta_info, tx_rate) +
	    sizeof(sta.tx_rate) ||
	    (le32toh(sta.flags) & BWFM_STA_SCBSTATS) == 0 ||
	    le32toh(sta.tx_rate) == 0xffffffff)
		goto out;
	txrate = le32toh(sta.tx_rate) / 500;
out:
	node.sysctl_data = &txrate;
	return sysctl_lookup(SYSCTLFN_CALL(&node));
}

static void
bwfm_sysctl_attach(struct bwfm_softc *sc)
{
	const struct sysctlnode *rnode;
	int error;

	/* hw.bwfm# */
	error = sysctl_createv(&sc->sc_sysctllog, 0, NULL, &rnode,
	    0, CTLTYPE_NODE, DEVNAME(sc),
	    SYSCTL_DESCR("bwfm device info"),
	    NULL, 0, NULL, 0, CTL_HW, CTL_CREATE, CTL_EOL);
	if (error) {
		goto fail;
	}

	/* hw.bwfm#.cap */
	error = sysctl_createv(&sc->sc_sysctllog, 0, &rnode, NULL,
	    CTLFLAG_READONLY, CTLTYPE_STRING, "cap",
	    SYSCTL_DESCR("firmware capabilities"),
	    NULL, 0, sc->sc_fwcaps, BWFM_DCMD_MEDLEN,
	    CTL_CREATE, CTL_EOL);
	if (error) {
		goto fail;
	}

	/* hw.bwfm#.txrate */
	error = sysctl_createv(&sc->sc_sysctllog, 0, &rnode, NULL,
	    CTLFLAG_READONLY, CTLTYPE_INT, "txrate",
	    SYSCTL_DESCR("current TX rate"),
	    bwfm_sysctl_txrate, 0, (void *)sc, 0,
	    CTL_CREATE, CTL_EOL);
	if (error) {
		goto fail;
	}

	return;

fail:
	printf("%s: sysctl setup failed (%d)\n", DEVNAME(sc), error);
}

void
bwfm_attach(struct bwfm_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ifnet *ifp = &sc->sc_if;
	char fw_version[BWFM_DCMD_SMLEN];
	uint32_t bandlist[3];
	int nmode, vhtmode;
	uint32_t tmp;
	prop_data_t eaprop;
	int i, j, error;

	error = workqueue_create(&sc->sc_taskq, DEVNAME(sc),
	    bwfm_task, sc, PRI_NONE, IPL_NET, 0);
	if (error != 0) {
		printf("%s: could not create workqueue\n", DEVNAME(sc));
		return;
	}
	mutex_init(&sc->sc_control_lock, MUTEX_DEFAULT, IPL_NONE);
	sc->sc_freetask = pool_cache_init(sizeof(struct bwfm_task), 0, 0, 0,
	    "bwfmtask", NULL, IPL_NET /* XXX IPL_SOFTNET? */,
	    NULL, NULL, NULL);
	pool_cache_prime(sc->sc_freetask, BWFM_TASK_COUNT);

	/* Stop the device in case it was previously initialized */
	bwfm_fwvar_cmd_set_int(sc, BWFM_C_DOWN, 1);

	if (bwfm_fwvar_cmd_get_int(sc, BWFM_C_GET_VERSION, &tmp)) {
		printf("%s: could not read io type\n", DEVNAME(sc));
		return;
	} else
		sc->sc_io_type = tmp;
	if (bwfm_fwvar_var_get_data(sc, "cur_etheraddr", ic->ic_myaddr,
	    sizeof(ic->ic_myaddr))) {
		printf("%s: could not read mac address\n", DEVNAME(sc));
		return;
	}

	/*
	 * An address of this very board from the platform, the way other
	 * network drivers take it: the chip's NVRAM file may carry one
	 * address for every board of a kind.  Linux sets cur_etheraddr
	 * the same way right after loading the firmware.
	 */
	eaprop = prop_dictionary_get(device_properties(sc->sc_dev),
	    "mac-address");
	if (eaprop != NULL && prop_data_size(eaprop) == ETHER_ADDR_LEN) {
		memcpy(ic->ic_myaddr, prop_data_value(eaprop), ETHER_ADDR_LEN);
		if (bwfm_fwvar_var_set_data(sc, "cur_etheraddr", ic->ic_myaddr,
		    sizeof(ic->ic_myaddr)))
			printf("%s: could not set mac address\n", DEVNAME(sc));
	}

	printf("%s: address %s\n", DEVNAME(sc), ether_sprintf(ic->ic_myaddr));

	bwfm_process_blob(sc, "clmload", &sc->sc_clm, &sc->sc_clmsize);
	bwfm_process_blob(sc, "txcapload", &sc->sc_txcap, &sc->sc_txcapsize);
	bwfm_process_blob(sc, "calload", &sc->sc_cal, &sc->sc_calsize);

	memset(fw_version, 0, sizeof(fw_version));
	if (bwfm_fwvar_var_get_data(sc, "ver", fw_version, sizeof(fw_version)) == 0)
		printf("%s: %s", DEVNAME(sc), fw_version);

	sc->sc_fwcaps = kmem_zalloc(BWFM_DCMD_MEDLEN, KM_SLEEP);
	if (bwfm_fwvar_var_get_data(sc, "cap", sc->sc_fwcaps, BWFM_DCMD_MEDLEN)) {
		sc->sc_fwcaps[0] = 0;
		printf("%s: couldn't get firmware capabilities\n", DEVNAME(sc));
	}
	sc->sc_fwcaps[BWFM_DCMD_MEDLEN - 1] = 0;
	bwfm_sae_probe(sc);

	ic->ic_ifp = ifp;
	ic->ic_phytype = IEEE80211_T_OFDM;
	ic->ic_opmode = IEEE80211_M_STA;
	ic->ic_state = IEEE80211_S_INIT;

	ic->ic_caps =
	    IEEE80211_C_WEP |
	    IEEE80211_C_TKIP |
	    IEEE80211_C_AES |
	    IEEE80211_C_AES_CCM |
	    IEEE80211_C_PMGT |
#if notyet
	    IEEE80211_C_MONITOR |		/* monitor mode supported */
	    IEEE80211_C_IBSS |
	    IEEE80211_C_TXPMGT |
	    IEEE80211_C_WME |
#endif
	    IEEE80211_C_SHSLOT |		/* short slot time supported */
	    IEEE80211_C_SHPREAMBLE |		/* short preamble supported */
	    IEEE80211_C_WPA |			/* 802.11i */
	    /* IEEE80211_C_WPA_4WAY */0;		/* WPA 4-way handshake in hw */

	/* IBSS channel undefined for now. */
	ic->ic_ibss_chan = &ic->ic_channels[0];

	if (bwfm_fwvar_var_get_int(sc, "nmode", &nmode))
		nmode = 0;
	if (bwfm_fwvar_var_get_int(sc, "vhtmode", &vhtmode))
		vhtmode = 0;
	if (bwfm_fwvar_cmd_get_data(sc, BWFM_C_GET_BANDLIST, bandlist,
	    sizeof(bandlist))) {
		printf("%s: couldn't get supported band list\n", DEVNAME(sc));
		return;
	}
	const u_int nbands = le32toh(bandlist[0]);
	for (i = 1; i <= MIN(nbands, __arraycount(bandlist) - 1); i++) {
		switch (le32toh(bandlist[i])) {
		case BWFM_BAND_2G:
			ic->ic_sup_rates[IEEE80211_MODE_11B] = ieee80211_std_rateset_11b;
			ic->ic_sup_rates[IEEE80211_MODE_11G] = ieee80211_std_rateset_11g;

			for (j = 0; j < __arraycount(bwfm_2ghz_channels); j++) {
				uint8_t chan = bwfm_2ghz_channels[j];
				ic->ic_channels[chan].ic_freq =
				    ieee80211_ieee2mhz(chan, IEEE80211_CHAN_2GHZ);
				ic->ic_channels[chan].ic_flags =
				    IEEE80211_CHAN_CCK | IEEE80211_CHAN_OFDM |
				    IEEE80211_CHAN_DYN | IEEE80211_CHAN_2GHZ;
				if (nmode)
					ic->ic_channels[chan].ic_flags |=
					    IEEE80211_CHAN_HT;
			}
			break;
		case BWFM_BAND_5G:
			ic->ic_sup_rates[IEEE80211_MODE_11A] = ieee80211_std_rateset_11a;

			for (j = 0; j < __arraycount(bwfm_5ghz_channels); j++) {
				uint8_t chan = bwfm_5ghz_channels[j];
				ic->ic_channels[chan].ic_freq =
				    ieee80211_ieee2mhz(chan, IEEE80211_CHAN_5GHZ);
				ic->ic_channels[chan].ic_flags =
				    IEEE80211_CHAN_A;
				if (nmode)
					ic->ic_channels[chan].ic_flags |=
					    IEEE80211_CHAN_HT;
				if (vhtmode)
					ic->ic_channels[chan].ic_flags |=
					    IEEE80211_CHAN_VHT;
			}
			break;
		default:
			printf("%s: unsupported band 0x%x\n", DEVNAME(sc),
			    le32toh(bandlist[i]));
			break;
		}
	}

	ifp->if_softc = sc;
	ifp->if_flags = IFF_BROADCAST | IFF_SIMPLEX | IFF_MULTICAST;
	ifp->if_init = bwfm_init;
	ifp->if_ioctl = bwfm_ioctl;
	ifp->if_start = bwfm_start;
	ifp->if_stop = bwfm_stop;
	ifp->if_watchdog = bwfm_watchdog;
	IFQ_SET_READY(&ifp->if_snd);
	memcpy(ifp->if_xname, DEVNAME(sc), IFNAMSIZ);

	if_initialize(ifp);
	ieee80211_ifattach(ic);
	sc->sc_newstate = ic->ic_newstate;
	ic->ic_newstate = bwfm_newstate;
	ic->ic_sta_mgmt = bwfm_sta_mgmt;
	ic->ic_newassoc = bwfm_newassoc;
	ic->ic_send_mgmt = bwfm_send_mgmt;
	ic->ic_recv_mgmt = bwfm_recv_mgmt;
	ic->ic_crypto.cs_key_set = bwfm_key_set;
	ic->ic_crypto.cs_key_delete = bwfm_key_delete;

	ifp->if_percpuq = if_percpuq_create(ifp);
	if_deferred_start_init(ifp, NULL);
	if_register(ifp);
	ieee80211_media_init(ic, bwfm_media_change, ieee80211_media_status);

	ieee80211_announce(ic);

	sc->sc_if_attached = true;
	bwfm_sysctl_attach(sc);
}

int
bwfm_detach(struct bwfm_softc *sc, int flags)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ifnet *ifp = ic->ic_ifp;
	struct bwfm_task barrier;

	/* Stop producers before draining work that can still reference ic. */
	sc->sc_detaching = true;
	if (sc->sc_sysctllog != NULL)
		sysctl_teardown(&sc->sc_sysctllog);
	sc->sc_link_generation++;
	if (sc->sc_if_attached)
		ifp->if_timer = 0;
	if (sc->sc_taskq != NULL) {
		memset(&barrier, 0, sizeof(barrier));
		barrier.t_sc = sc;
		barrier.t_cmd = BWFM_TASK_BARRIER;
		workqueue_enqueue(sc->sc_taskq, (struct work *)&barrier, NULL);
		workqueue_wait(sc->sc_taskq, (struct work *)&barrier);
	}

	if (sc->sc_if_attached) {
		bpf_detach(ifp);
		ieee80211_ifdetach(ic);
		if_detach(ifp);
	}

	if (sc->sc_taskq) {
		workqueue_destroy(sc->sc_taskq);
		mutex_destroy(&sc->sc_control_lock);
	}
	if (sc->sc_freetask)
		pool_cache_destroy(sc->sc_freetask);

	if (sc->sc_fwcaps != NULL) {
		kmem_free(sc->sc_fwcaps, BWFM_DCMD_MEDLEN);
	}

	return 0;
}

void
bwfm_start(struct ifnet *ifp)
{
	struct bwfm_softc *sc = ifp->if_softc;
	struct ieee80211com *ic = &sc->sc_ic;
	struct mbuf *m;
	int error;

	if (sc->sc_detaching)
		return;
	if ((ifp->if_flags & (IFF_RUNNING | IFF_OACTIVE)) != IFF_RUNNING)
		return;

	/* TODO: return if no link? */

	if (sc->sc_setpm && !cpu_softintr_p()) {
		sc->sc_setpm = false;
		if (bwfm_fwvar_cmd_set_int(sc, BWFM_C_SET_PM, sc->sc_pm))
			printf("%s: could not set power\n", DEVNAME(sc));
	}

	for (;;) {
		/* Discard management packets (fw handles this for us) */
		IF_DEQUEUE(&ic->ic_mgtq, m);
		if (m != NULL) {
			m_freem(m);
			continue;
		}

		if (sc->sc_bus_ops->bs_txcheck(sc)) {
			ifp->if_flags |= IFF_OACTIVE;
			break;
		}

		IFQ_DEQUEUE(&ifp->if_snd, m);
		if (m == NULL)
			break;

		error = sc->sc_bus_ops->bs_txdata(sc, &m);
		if (error == ENOBUFS) {
			IF_PREPEND(&ifp->if_snd, m);
			ifp->if_flags |= IFF_OACTIVE;
			break;
		}
		if (error != 0) {
			if_statinc(ifp, if_oerrors);
			m_freem(m);
			continue;
		}

		bpf_mtap(ifp, m, BPF_D_OUT);
	}
}

int
bwfm_init(struct ifnet *ifp)
{
	struct bwfm_softc *sc = ifp->if_softc;
	struct ieee80211com *ic = &sc->sc_ic;
	uint8_t evmask[BWFM_EVENT_MASK_LEN];
	struct bwfm_join_pref_params join_pref[2];

	if (sc->sc_detaching)
		return ENXIO;
	if (bwfm_fwvar_var_set_int(sc, "mpc", 1)) {
		printf("%s: could not set mpc\n", DEVNAME(sc));
		return EIO;
	}

	/* Select target by RSSI (boost on 5GHz) */
	join_pref[0].type = BWFM_JOIN_PREF_RSSI_DELTA;
	join_pref[0].len = 2;
	join_pref[0].rssi_gain = BWFM_JOIN_PREF_RSSI_BOOST;
	join_pref[0].band = BWFM_JOIN_PREF_BAND_5G;
	join_pref[1].type = BWFM_JOIN_PREF_RSSI;
	join_pref[1].len = 2;
	join_pref[1].rssi_gain = 0;
	join_pref[1].band = 0;
	if (bwfm_fwvar_var_set_data(sc, "join_pref", join_pref,
	    sizeof(join_pref))) {
		printf("%s: could not set join pref\n", DEVNAME(sc));
		return EIO;
	}

	/*
	 * The firmware would move to another access point of the same
	 * network by itself.  net80211 is not told of such a move and
	 * wpa_supplicant keeps the keys of the BSS it joined, so the
	 * handshake the new access point starts is never finished.  Keep
	 * the firmware on the BSS it was told to join, as Linux does when
	 * the supplicant is the one that roams; a lost link is reported
	 * and net80211 scans and joins again.
	 */
	if (bwfm_fwvar_var_set_int(sc, "roam_off", 1))
		printf("%s: could not disable firmware roaming\n",
		    DEVNAME(sc));

	/*
	 * roam_off does not stop WNM BSS transitions on CYW43455
	 * firmware 7.45.265.  A request from a mixed WPA2/WPA3 AP can
	 * change wpa_auth to SAE without a host join or new keys,
	 * leaving net80211 in RUN with no data traffic.  We do not
	 * offload transitions.  An opted-in station supplicant may briefly
	 * enable WNM to build the association IE, then handle BTM itself.
	 */
	if (ic->ic_opmode == IEEE80211_M_STA) {
		sc->sc_sta_wnm_maybe_enabled = true;
		if (bwfm_sta_wnm(sc, false)) {
			printf("%s: could not disable firmware WNM\n", DEVNAME(sc));
			if (sc->sc_chip.ch_chip == BRCM_CC_4345_CHIP_ID)
				return EIO;
			sc->sc_sta_wnm_maybe_enabled = false;
		}
	}

	memset(evmask, 0, sizeof(evmask));

#define	ENABLE_EVENT(e)		evmask[(e) / 8] |= 1 << ((e) % 8)
	/* Events used to drive the state machine */
	switch (ic->ic_opmode) {
	case IEEE80211_M_STA:
		ENABLE_EVENT(BWFM_E_IF);
		ENABLE_EVENT(BWFM_E_LINK);
		ENABLE_EVENT(BWFM_E_AUTH);
		ENABLE_EVENT(BWFM_E_ASSOC);
		ENABLE_EVENT(BWFM_E_DEAUTH);
		ENABLE_EVENT(BWFM_E_DEAUTH_IND);
		ENABLE_EVENT(BWFM_E_DISASSOC);
		ENABLE_EVENT(BWFM_E_DISASSOC_IND);
		ENABLE_EVENT(BWFM_E_SET_SSID);
		ENABLE_EVENT(BWFM_E_ESCAN_RESULT);
		ENABLE_EVENT(BWFM_E_ACTION_FRAME_RX);
		ENABLE_EVENT(BWFM_E_ACTION_FRAME_COMPLETE);
		break;
#ifndef IEEE80211_STA_ONLY
	case IEEE80211_M_HOSTAP:
		ENABLE_EVENT(BWFM_E_AUTH_IND);
		ENABLE_EVENT(BWFM_E_ASSOC_IND);
		ENABLE_EVENT(BWFM_E_REASSOC_IND);
		ENABLE_EVENT(BWFM_E_DEAUTH_IND);
		ENABLE_EVENT(BWFM_E_DISASSOC_IND);
		ENABLE_EVENT(BWFM_E_ESCAN_RESULT);
		ENABLE_EVENT(BWFM_E_ESCAN_RESULT);
		break;
#endif
	default:
		break;
	}
#undef	ENABLE_EVENT

#ifdef BWFM_DEBUG
	memset(evmask, 0xff, sizeof(evmask));
#endif

	if (sc->sc_sae_caps != 0) {
		uint8_t extmask[4 + BWFM_EVENT_MASK_LEN];

		evmask[BWFM_E_EXT_AUTH_REQ / 8] |= 1 << (BWFM_E_EXT_AUTH_REQ % 8);
		evmask[BWFM_E_EXT_AUTH_FRAME_RX / 8] |= 1 << (BWFM_E_EXT_AUTH_FRAME_RX % 8);
		memset(extmask, 0, sizeof(extmask));
		extmask[0] = 1;
		extmask[1] = 3;
		extmask[2] = sizeof(evmask);
		memcpy(extmask + 4, evmask, sizeof(evmask));
		if (bwfm_fwvar_var_set_data(sc, "event_msgs_ext", extmask, sizeof(extmask)))
			return EIO;
	} else if (bwfm_fwvar_var_set_data(sc, "event_msgs", evmask, 18)) {
		printf("%s: could not set event mask\n", DEVNAME(sc));
		return EIO;
	}

	if (bwfm_fwvar_cmd_set_int(sc, BWFM_C_SET_SCAN_CHANNEL_TIME,
	    BWFM_DEFAULT_SCAN_CHANNEL_TIME)) {
		printf("%s: could not set scan channel time\n", DEVNAME(sc));
		return EIO;
	}
	if (bwfm_fwvar_cmd_set_int(sc, BWFM_C_SET_SCAN_UNASSOC_TIME,
	    BWFM_DEFAULT_SCAN_UNASSOC_TIME)) {
		printf("%s: could not set scan unassoc time\n", DEVNAME(sc));
		return EIO;
	}
	if (bwfm_fwvar_cmd_set_int(sc, BWFM_C_SET_SCAN_PASSIVE_TIME,
	    BWFM_DEFAULT_SCAN_PASSIVE_TIME)) {
		printf("%s: could not set scan passive time\n", DEVNAME(sc));
		return EIO;
	}

	/*
	 * Use CAM (constantly awake) when we are running as AP
	 * otherwise use fast power saving.
	 */
	if (ic->ic_flags & IEEE80211_F_PMGTON) {
		sc->sc_pm = BWFM_PM_FAST_PS;
#ifndef IEEE80211_STA_ONLY
		if (ic->ic_opmode == IEEE80211_M_HOSTAP)
			sc->sc_pm = BWFM_PM_CAM;
#endif
	} else {
		sc->sc_pm = BWFM_PM_CAM;
	}
	sc->sc_setpm = true;

	bwfm_fwvar_var_set_int(sc, "txbf", 1);
	bwfm_fwvar_cmd_set_int(sc, BWFM_C_UP, 0);
	bwfm_fwvar_cmd_set_int(sc, BWFM_C_SET_INFRA, 1);
	bwfm_fwvar_cmd_set_int(sc, BWFM_C_SET_AP, 0);

	/* Disable all offloading (ARP, NDP, TCP/UDP cksum). */
	bwfm_fwvar_var_set_int(sc, "arp_ol", 0);
	bwfm_fwvar_var_set_int(sc, "arpoe", 0);
	bwfm_fwvar_var_set_int(sc, "ndoe", 0);
	bwfm_fwvar_var_set_int(sc, "toe", 0);

	/* Accept all multicast frames. */
	bwfm_fwvar_var_set_int(sc, "allmulti", 1);

	/* Setup promiscuous mode */
	bwfm_fwvar_cmd_set_int(sc, BWFM_C_SET_PROMISC,
	    (ifp->if_flags & IFF_PROMISC) ? 1 : 0);

	/*
	 * Tell the firmware supplicant that we are going to handle the
	 * WPA handshake ourselves.
	 */
	bwfm_fwvar_var_set_int(sc, "sup_wpa", 0);

	ifp->if_flags |= IFF_RUNNING;
	ifp->if_flags &= ~IFF_OACTIVE;

	if (ic->ic_opmode != IEEE80211_M_MONITOR) {
		if (ic->ic_roaming != IEEE80211_ROAMING_MANUAL)
			ieee80211_new_state(ic, IEEE80211_S_SCAN, -1);
	} else {
		ieee80211_new_state(ic, IEEE80211_S_RUN, -1);
	}

	return 0;
}

void
bwfm_stop(struct ifnet *ifp, int disable)
{
	struct bwfm_softc *sc = ifp->if_softc;
	struct ieee80211com *ic = &sc->sc_ic;
	struct bwfm_join_params join;
	int error, s;

	sc->sc_sae_enabled = false;
	sc->sc_sae_generation++;
	sc->sc_tx_timer = 0;
	ifp->if_timer = 0;
	ifp->if_flags &= ~(IFF_RUNNING | IFF_OACTIVE);
	if (sc->sc_detaching)
		return;

	ieee80211_new_state(ic, IEEE80211_S_INIT, -1);

	memset(&join, 0, sizeof(join));
	bwfm_fwvar_cmd_set_data(sc, BWFM_C_SET_SSID, &join, sizeof(join));
	bwfm_fwvar_cmd_set_int(sc, BWFM_C_SET_PM, 0);
	error = bwfm_fwvar_cmd_set_int(sc, BWFM_C_DOWN, 1);
	if (error == 0) {
		s = splnet();
		bwfm_sta_scan_reset(sc);
		splx(s);
	}
	bwfm_fwvar_cmd_set_int(sc, BWFM_C_SET_AP, 0);
	bwfm_fwvar_cmd_set_int(sc, BWFM_C_SET_INFRA, 0);
	bwfm_fwvar_cmd_set_int(sc, BWFM_C_UP, 1);
	bwfm_fwvar_cmd_set_int(sc, BWFM_C_SET_PM, BWFM_PM_FAST_PS);
	bwfm_fwvar_var_set_int(sc, "mpc", 1);

	if (sc->sc_bus_ops->bs_stop)
		sc->sc_bus_ops->bs_stop(sc);

	sc->sc_setpm = true;
}

void
bwfm_watchdog(struct ifnet *ifp)
{
	struct bwfm_softc *sc = ifp->if_softc;
	struct ieee80211com *ic = &sc->sc_ic;
	struct bwfm_task *t;

	ifp->if_timer = 0;
	if (sc->sc_detaching)
		return;

	if (sc->sc_tx_timer > 0) {
		if (--sc->sc_tx_timer == 0) {
			printf("%s: device timeout\n", DEVNAME(sc));
			if_statinc(ifp, if_oerrors);
			return;
		}
		ifp->if_timer = 1;
	}
	ieee80211_watchdog(ic);

	/* No sleeping firmware commands from the watchdog callback. */
	if ((ifp->if_flags & (IFF_UP | IFF_RUNNING)) !=
	    (IFF_UP | IFF_RUNNING) || ic->ic_opmode != IEEE80211_M_STA ||
	    ic->ic_state != IEEE80211_S_RUN || ic->ic_bss == NULL ||
	    sc->sc_taskq == NULL)
		return;
	ifp->if_timer = 1;
	if (sc->sc_link_timer != 0 && --sc->sc_link_timer != 0)
		return;
	sc->sc_link_timer = 5;
	if (sc->sc_link_pending)
		return;
	t = pool_cache_get(sc->sc_freetask, PR_NOWAIT);
	if (t == NULL)
		return;
	sc->sc_link_pending = true;
	t->t_sc = sc;
	t->t_cmd = BWFM_TASK_LINK_CHECK;
	t->t_link_generation = sc->sc_link_generation;
	workqueue_enqueue(sc->sc_taskq, (struct work *)t, NULL);
}

/*
 * CYW43455 can clear STA_ASSOC without a subscribed disconnect event.
 * Two valid observations recover that state without depending on an IP peer.
 * The non-MPSAFE task queue serializes this with events and state changes.
 */
static void
bwfm_link_check_cb(struct bwfm_softc *sc, uint32_t generation)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct bwfm_sta_info sta;
	uint8_t peer[ETHER_ADDR_LEN];
	int error;

	if (sc->sc_detaching || generation != sc->sc_link_generation ||
	    (sc->sc_if.if_flags & (IFF_UP | IFF_RUNNING)) !=
	    (IFF_UP | IFF_RUNNING) || ic->ic_opmode != IEEE80211_M_STA ||
	    ic->ic_state != IEEE80211_S_RUN || ic->ic_bss == NULL)
		goto stale;
	IEEE80211_ADDR_COPY(peer, ic->ic_bss->ni_bssid);
	memset(&sta, 0, sizeof(sta));
	memcpy(&sta, peer, sizeof(peer));
	error = bwfm_fwvar_var_get_data(sc, "sta_info", &sta, sizeof(sta));
	sc->sc_link_checks++;
	/* A command can sleep while an ioctl requests a different connection. */
	if (sc->sc_detaching || generation != sc->sc_link_generation ||
	    (sc->sc_if.if_flags & (IFF_UP | IFF_RUNNING)) !=
	    (IFF_UP | IFF_RUNNING) || ic->ic_opmode != IEEE80211_M_STA ||
	    ic->ic_state != IEEE80211_S_RUN || ic->ic_bss == NULL ||
	    !IEEE80211_ADDR_EQ(peer, ic->ic_bss->ni_bssid))
		goto stale;
	if (error != 0 || le16toh(sta.ver) < 3 || le16toh(sta.ver) > 7 ||
	    le16toh(sta.len) < offsetof(struct bwfm_sta_info, ea) + sizeof(sta.ea) ||
	    le16toh(sta.len) > sizeof(sta) || !IEEE80211_ADDR_EQ(sta.ea, peer)) {
		sc->sc_link_errors++;
		goto stale;
	}
	if (le32toh(sta.flags) & BWFM_STA_ASSOC)
		goto stale;
	if (++sc->sc_link_misses < 2)
		goto out;
	if (ieee80211_new_state(ic, IEEE80211_S_SCAN, -1) == 0) {
		sc->sc_link_recoveries++;
		printf("%s: firmware lost association; scanning\n", DEVNAME(sc));
	}
stale:
	sc->sc_link_misses = 0;
out:
	sc->sc_link_pending = false;
}

int
bwfm_ioctl(struct ifnet *ifp, u_long cmd, void *data)
{
	struct bwfm_softc *sc = ifp->if_softc;
	struct ieee80211com *ic = &sc->sc_ic;
	int s, error = 0, oflags;

	if (sc->sc_detaching)
		return ENXIO;
	if ((cmd == SIOCG80211 || cmd == SIOCS80211) &&
	    ((struct ieee80211req *)data)->i_type == IEEE80211_IOC_SAE)
		return bwfm_sae_ioctl(sc, cmd, data);
	s = splnet();

	switch (cmd) {
	case SIOCG80211:
	case SIOCS80211:
		error = ieee80211_ioctl(ic, cmd, data);
		break;

	case SIOCSIFFLAGS:
		oflags = ifp->if_flags;
		if ((error = ifioctl_common(ifp, cmd, data)) != 0)
			break;
		switch (ifp->if_flags & (IFF_UP | IFF_RUNNING)) {
		case IFF_UP | IFF_RUNNING:
			break;
		case IFF_UP:
			if ((oflags & IFF_UP) == 0)
				bwfm_init(ifp);
			break;
		case IFF_RUNNING:
			if ((oflags & IFF_UP) != 0)
				bwfm_stop(ifp, 1);
			break;
		case 0:
			break;
		}
		break;

	case SIOCADDMULTI:
	case SIOCDELMULTI:
		if ((error = ether_ioctl(ifp, cmd, data)) == ENETRESET) {
			/* setup multicast filter, etc */
			error = 0;
		}
		break;

	case SIOCGIFMEDIA:
		error = ieee80211_ioctl(ic, cmd, data);
		if (error == 0 && ic->ic_state == IEEE80211_S_RUN)
			bwfm_get_sta_info(sc, (struct ifmediareq *)data);
		break;

	default:
		error = ieee80211_ioctl(ic, cmd, data);
	}

	if (error == ENETRESET) {
		if ((ifp->if_flags & IFF_UP) != 0 &&
		    (ifp->if_flags & IFF_RUNNING) != 0) {
			bwfm_init(ifp);
		}
		error = 0;
	}

	splx(s);

	return error;
}

int
bwfm_send_mgmt(struct ieee80211com *ic, struct ieee80211_node *ni,
    int type, int arg)
{
	return 0;
}

void
bwfm_recv_mgmt(struct ieee80211com *ic, struct mbuf *m0,
    struct ieee80211_node *ni, int subtype, int rssi, uint32_t rstamp)
{
}

static bool
bwfm_key_snapshot(struct bwfm_softc *sc, struct bwfm_cmd_key *ck,
    const struct ieee80211_key *wk)
{
	const struct ieee80211com *ic = &sc->sc_ic;

	memset(ck, 0, sizeof(*ck));
	ck->key = *wk;
	ck->generation = sc->sc_sta_generation;
	ck->sae = sc->sc_sae_enabled;
	ck->station = ic->ic_opmode == IEEE80211_M_STA &&
	    wk->wk_cipher->ic_cipher != IEEE80211_CIPHER_WEP;
	if (ck->station) {
		if (ic->ic_bss == NULL)
			return false;
		IEEE80211_ADDR_COPY(ck->peer, ic->ic_bss->ni_bssid);
	}
	return true;
}

static bool
bwfm_key_current(struct bwfm_softc *sc, const struct bwfm_cmd_key *ck)
{
	const struct ieee80211com *ic = &sc->sc_ic;

	if (sc->sc_detaching)
		return false;
	if (!ck->station)
		return true;
	return ic->ic_opmode == IEEE80211_M_STA && ic->ic_bss != NULL &&
	    ck->generation == sc->sc_sta_generation &&
	    ck->sae == sc->sc_sae_enabled &&
	    IEEE80211_ADDR_EQ(ck->peer, ic->ic_bss->ni_bssid);
}

/* Check the epoch after waiting for exclusive firmware command ownership. */
static int
bwfm_key_write(struct bwfm_softc *sc, const struct bwfm_cmd_key *ck,
    const char *name, const void *data, size_t len)
{
	uint8_t buf[sizeof(struct bwfm_wsec_key) + sizeof("wpa_auth")];
	size_t offset = strlen(name) + 1;
	int error = ESTALE;

	if (offset > sizeof(buf) || len > sizeof(buf) - offset)
		return EINVAL;
	memcpy(buf, name, offset);
	memcpy(buf + offset, data, len);
	mutex_enter(&sc->sc_control_lock);
	if (bwfm_key_current(sc, ck))
		error = sc->sc_proto_ops->proto_set_dcmd(sc, 0, BWFM_C_SET_VAR,
		    (char *)buf, offset + len);
	mutex_exit(&sc->sc_control_lock);
	explicit_memset(buf, 0, sizeof(buf));
	return error;
}

static int
bwfm_key_write_int(struct bwfm_softc *sc, const struct bwfm_cmd_key *ck,
    const char *name, uint32_t value)
{
	value = htole32(value);
	return bwfm_key_write(sc, ck, name, &value, sizeof(value));
}

int
bwfm_key_set(struct ieee80211com *ic, const struct ieee80211_key *wk,
    const uint8_t mac[IEEE80211_ADDR_LEN])
{
	struct bwfm_softc *sc = ic->ic_ifp->if_softc;
	struct bwfm_task *t;

	if (sc->sc_detaching)
		return 0;
	t = pool_cache_get(sc->sc_freetask, PR_NOWAIT);
	if (t == NULL) {
		printf("%s: no free tasks\n", DEVNAME(sc));
		return 0;
	}

	t->t_sc = sc;
	t->t_cmd = BWFM_TASK_KEY_SET;
	if (!bwfm_key_snapshot(sc, &t->t_key, wk)) {
		explicit_memset(&t->t_key, 0, sizeof(t->t_key));
		pool_cache_put(sc->sc_freetask, t);
		return 0;
	}
	memcpy(t->t_key.mac, mac, sizeof(t->t_key.mac));
	workqueue_enqueue(sc->sc_taskq, (struct work *)t, NULL);
	return 1;
}

static void
bwfm_key_set_cb(struct bwfm_softc *sc, struct bwfm_cmd_key *ck)
{
	const struct ieee80211_key *wk = &ck->key;
	const uint8_t *mac = ck->mac;
	struct bwfm_wsec_key wsec_key;
	uint32_t wsec_enable, wsec;
	bool ext_key;

	memset(&wsec_key, 0, sizeof(wsec_key));
	if (!bwfm_key_current(sc, ck))
		goto out;
	if ((wk->wk_flags & IEEE80211_KEY_GROUP) == 0 &&
	    wk->wk_cipher->ic_cipher != IEEE80211_CIPHER_WEP) {
		ext_key = true;
	} else {
		ext_key = false;
	}
	if (ck->station && ext_key && !IEEE80211_ADDR_EQ(mac, ck->peer))
		goto out;

#ifdef BWFM_DEBUG
	printf("%s: set key, pairwise = %d", DEVNAME(sc), ext_key);
	printf(", mac = %02x:%02x:%02x:%02x:%02x:%02x",
	    mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
	printf("\n");
#endif

	if (ext_key && !IEEE80211_IS_MULTICAST(mac))
		memcpy(wsec_key.ea, mac, sizeof(wsec_key.ea));
	wsec_key.index = htole32(wk->wk_keyix);
	wsec_key.len = htole32(wk->wk_keylen);
	memcpy(wsec_key.data, wk->wk_key, sizeof(wsec_key.data));
	if (!ext_key)
		wsec_key.flags = htole32(BWFM_WSEC_PRIMARY_KEY);

	switch (wk->wk_cipher->ic_cipher) {
	case IEEE80211_CIPHER_WEP:
		if (wk->wk_keylen == 5)
			wsec_key.algo = htole32(BWFM_CRYPTO_ALGO_WEP1);
		else if (wk->wk_keylen == 13)
			wsec_key.algo = htole32(BWFM_CRYPTO_ALGO_WEP128);
		else
			goto out;
		wsec_enable = BWFM_WSEC_WEP;
		break;
	case IEEE80211_CIPHER_TKIP:
		wsec_key.algo = htole32(BWFM_CRYPTO_ALGO_TKIP);
		wsec_enable = BWFM_WSEC_TKIP;
		break;
	case IEEE80211_CIPHER_AES_CCM:
		wsec_key.algo = htole32(BWFM_CRYPTO_ALGO_AES_CCM);
		wsec_enable = BWFM_WSEC_AES;
		break;
	default:
		printf("%s: %s: cipher %s not supported\n", DEVNAME(sc),
		    __func__, wk->wk_cipher->ic_name);
		goto out;
	}

	if (bwfm_key_write(sc, ck, "wsec_key", &wsec_key, sizeof(wsec_key)) ||
	    !bwfm_key_current(sc, ck))
		goto out;

	/* SAE already configured CCMP/PMF; rewriting wsec clears the MFP mode. */
	if (ck->sae)
		goto out;
	if (bwfm_key_write_int(sc, ck, "wpa_auth", BWFM_WPA_AUTH_WPA2_PSK) ||
	    !bwfm_key_current(sc, ck))
		goto out;

	if (bwfm_fwvar_var_get_int(sc, "wsec", &wsec) ||
	    !bwfm_key_current(sc, ck))
		goto out;
	wsec |= wsec_enable;
	(void)bwfm_key_write_int(sc, ck, "wsec", wsec);
out:
	explicit_memset(&wsec_key, 0, sizeof(wsec_key));
}

int
bwfm_key_delete(struct ieee80211com *ic, const struct ieee80211_key *wk)
{
	struct bwfm_softc *sc = ic->ic_ifp->if_softc;
	struct bwfm_task *t;

	if (sc->sc_detaching)
		return 0;
	t = pool_cache_get(sc->sc_freetask, PR_NOWAIT);
	if (t == NULL) {
		printf("%s: no free tasks\n", DEVNAME(sc));
		return 0;
	}

	t->t_sc = sc;
	t->t_cmd = BWFM_TASK_KEY_DELETE;
	if (!bwfm_key_snapshot(sc, &t->t_key, wk)) {
		explicit_memset(&t->t_key, 0, sizeof(t->t_key));
		pool_cache_put(sc->sc_freetask, t);
		return 0;
	}
	memset(t->t_key.mac, 0, sizeof(t->t_key.mac));
	workqueue_enqueue(sc->sc_taskq, (struct work *)t, NULL);

	return 1;
}

static void
bwfm_key_delete_cb(struct bwfm_softc *sc, struct bwfm_cmd_key *ck)
{
	const struct ieee80211_key *wk = &ck->key;
	struct bwfm_wsec_key wsec_key;

	memset(&wsec_key, 0, sizeof(wsec_key));
	wsec_key.index = htole32(wk->wk_keyix);
	wsec_key.flags = htole32(BWFM_WSEC_PRIMARY_KEY);

	(void)bwfm_key_write(sc, ck, "wsec_key", &wsec_key, sizeof(wsec_key));
	explicit_memset(&wsec_key, 0, sizeof(wsec_key));
}

int
bwfm_newstate(struct ieee80211com *ic, enum ieee80211_state nstate, int arg)
{
	struct bwfm_softc *sc = ic->ic_ifp->if_softc;
	struct bwfm_task *t;

	if (sc->sc_detaching)
		return ENXIO;
	t = pool_cache_get(sc->sc_freetask, PR_NOWAIT);
	if (t == NULL) {
		printf("%s: no free tasks\n", DEVNAME(sc));
		return EIO;
	}
	/* Invalidate management work before a state-change command can sleep. */
	if (nstate != IEEE80211_S_RUN && nstate != IEEE80211_S_ASSOC) {
		if (++sc->sc_sta_generation == 0)
			sc->sc_sta_generation++;
		ieee80211_sta_action_invalidate(&ic->ic_sta_action);
		bwfm_sta_tx_done(sc, 0, false, false);
		sc->sc_sta_assoc_len = 0;
	}
	/* Invalidate an in-flight poll before the queued transition executes. */
	sc->sc_link_generation++;
	sc->sc_link_misses = 0;
	sc->sc_link_timer = 5;

	t->t_sc = sc;
	t->t_cmd = BWFM_TASK_NEWSTATE;
	t->t_newstate.state = nstate;
	t->t_newstate.arg = arg;
	workqueue_enqueue(sc->sc_taskq, (struct work *)t, NULL);

	return 0;
}

void
bwfm_newstate_cb(struct bwfm_softc *sc, struct bwfm_cmd_newstate *cmd)
{
	struct ieee80211com *ic = &sc->sc_ic;
	enum ieee80211_state ostate = ic->ic_state;
	enum ieee80211_state nstate = cmd->state;
	int s;

	DPRINTF(("%s: newstate %d -> %d\n", DEVNAME(sc), ostate, nstate));

	s = splnet();

	if (nstate != IEEE80211_S_RUN && nstate != IEEE80211_S_ASSOC) {
		sc->sc_link_up = false;
		bwfm_sta_scan_cancel(sc);
		if (bwfm_sta_wnm(sc, false))
			goto abort;
	}
	switch (nstate) {
	case IEEE80211_S_INIT:
		if (ostate >= IEEE80211_S_AUTH)
			bwfm_fwvar_cmd_set_data(sc, BWFM_C_DISASSOC, NULL, 0);
		break;

	case IEEE80211_S_SCAN:
		if (ostate >= IEEE80211_S_AUTH)
			bwfm_fwvar_cmd_set_data(sc, BWFM_C_DISASSOC, NULL, 0);
		if (ostate != IEEE80211_S_SCAN) {
			/* Start of scanning */
			(void)bwfm_scan(sc, NULL, 0);
		}
		break;

	case IEEE80211_S_AUTH:
		if (bwfm_connect(sc))
			goto abort;
		break;

	case IEEE80211_S_ASSOC:
		break;

	case IEEE80211_S_RUN:
		if (bwfm_sta_wnm(sc, false))
			goto abort;
		if (sc->sc_sta_enabled)
			bwfm_sta_assoc_ies(sc);
		break;
	}

	sc->sc_newstate(ic, nstate, cmd->arg);
	sc->sc_link_up = ic->ic_state == IEEE80211_S_RUN;
	if (ic->ic_state == IEEE80211_S_RUN && ic->ic_opmode == IEEE80211_M_STA)
		ic->ic_ifp->if_timer = 1;

	splx(s);
	return;
abort:
	printf("%s: cannot establish host control of BSS transitions\n", DEVNAME(sc));
	if (sc->sc_if.if_flags & IFF_RUNNING)
		bwfm_stop(&sc->sc_if, 1);
	sc->sc_newstate(ic, IEEE80211_S_INIT, -1);
	splx(s);
}

void
bwfm_newassoc(struct ieee80211_node *ni, int isnew)
{
	/* Firmware handles rate adaptation for us */
	ni->ni_txrate = 0;
}

void
bwfm_task(struct work *wk, void *arg)
{
	struct bwfm_task *t = (struct bwfm_task *)wk;
	struct bwfm_softc *sc = t->t_sc;

	/* The detach barrier is stack-owned and must not enter the task pool. */
	if (t->t_cmd == BWFM_TASK_BARRIER)
		return;
	if (sc->sc_detaching) {
		if (t->t_cmd == BWFM_TASK_RX_EVENT)
			m_freem(t->t_mbuf);
		if (t->t_cmd == BWFM_TASK_LINK_CHECK)
			sc->sc_link_pending = false;
		goto out;
	}
	switch (t->t_cmd) {
	case BWFM_TASK_NEWSTATE:
		bwfm_newstate_cb(sc, &t->t_newstate);
		break;
	case BWFM_TASK_KEY_SET:
		bwfm_key_set_cb(sc, &t->t_key);
		break;
	case BWFM_TASK_KEY_DELETE:
		bwfm_key_delete_cb(sc, &t->t_key);
		break;
	case BWFM_TASK_RX_EVENT:
		bwfm_rx_event_cb(sc, t->t_mbuf, t->t_generation);
		break;
	case BWFM_TASK_STA_MGMT:
		bwfm_sta_mgmt_cb(sc, &t->t_sta);
		break;
	case BWFM_TASK_REPORT:
		bwfm_report_cb(sc);
		break;
	case BWFM_TASK_LINK_CHECK:
		bwfm_link_check_cb(sc, t->t_link_generation);
		break;
	default:
		panic("bwfm: unknown task command %d", t->t_cmd);
	}

out:
	if (t->t_cmd == BWFM_TASK_KEY_SET || t->t_cmd == BWFM_TASK_KEY_DELETE)
		explicit_memset(&t->t_key, 0, sizeof(t->t_key));
	pool_cache_put(sc->sc_freetask, t);
}

/* Run firmware queries with the other asynchronous driver commands. */
void
bwfm_report(struct bwfm_softc *sc)
{
	struct bwfm_task *t;

	if (sc->sc_detaching || sc->sc_taskq == NULL)
		return;
	t = pool_cache_get(sc->sc_freetask, PR_NOWAIT);
	if (t == NULL)
		return;
	t->t_sc = sc;
	t->t_cmd = BWFM_TASK_REPORT;
	workqueue_enqueue(sc->sc_taskq, (struct work *)t, NULL);
}

static void
bwfm_report_cb(struct bwfm_softc *sc)
{
	static const char * const vars[] = {
		"chanspec", "mpc", "roam_off", "wnm", "wsec", "wpa_auth", "auth", "mfp",
		"ampdu", "ampdu_hostreorder", "rrm", "wnm_bsstrans_resp"
	};
	struct ieee80211com *ic = &sc->sc_ic;
	struct bwfm_sta_info sta;
	uint8_t bssid[ETHER_ADDR_LEN] = { 0 };
	uint8_t mask[4 + BWFM_EVENT_MASK_LEN] = { 1, 0,
	    BWFM_EVENT_MASK_LEN, 0 };
	uint32_t value = 0;
	unsigned int i;
	int error;

	printf("%s: radio state %u ifflags 0x%x pm wanted %d pending %d\n",
	    DEVNAME(sc), ic->ic_state, sc->sc_if.if_flags, sc->sc_pm,
	    sc->sc_setpm);
	printf("%s: station management enabled %u epoch %u received %u\n",
	    DEVNAME(sc), sc->sc_sta_enabled, sc->sc_sta_generation, sc->sc_sta_rx);
	printf("%s: SAE enabled %u generation %u requests %u rx %u tx %u dropped %u flags 0x%x\n",
	    DEVNAME(sc), sc->sc_sae_enabled, sc->sc_sae_generation,
	    sc->sc_sae_requests, sc->sc_sae_received, sc->sc_sae_sent,
	    sc->sc_sae_dropped, sc->sc_sae_last_flags);
	printf("%s: disconnect events %u last %u reason %u flags 0x%x\n",
	    DEVNAME(sc), sc->sc_link_events, sc->sc_link_event,
	    sc->sc_link_reason, sc->sc_link_flags);
	printf("%s: association checks %u errors %u misses %u recoveries %u\n",
	    DEVNAME(sc), sc->sc_link_checks, sc->sc_link_errors,
	    sc->sc_link_misses, sc->sc_link_recoveries);
	if ((sc->sc_if.if_flags & IFF_RUNNING) == 0 || ic->ic_bss == NULL)
		return;
	if (sc->sc_sae_caps != 0) {
		error = bwfm_fwvar_var_get_data(sc, "event_msgs_ext", mask,
		    sizeof(mask));
		/* This firmware writes len/max/mask, not the version/command. */
		printf("%s: event mask error %d length %u max %u"
		    " disconnect bits %02x/%02x/%02x\n",
		    DEVNAME(sc), error, mask[2], mask[3],
		    mask[4], mask[5], mask[6]);
	}
	error = bwfm_fwvar_cmd_get_data(sc, BWFM_C_GET_BSSID,
	    bssid, sizeof(bssid));
	printf("%s: radio bssid error %d matches %d\n", DEVNAME(sc), error,
	    error == 0 && IEEE80211_ADDR_EQ(bssid, ic->ic_bss->ni_bssid));
	error = bwfm_fwvar_cmd_get_int(sc, BWFM_C_GET_PM, &value);
	printf("%s: radio pm error %d value %u\n", DEVNAME(sc), error, value);
	for (i = 0; i < __arraycount(vars); i++) {
		value = 0;
		error = bwfm_fwvar_var_get_int(sc, vars[i], &value);
		printf("%s: radio %s error %d value 0x%x\n",
		    DEVNAME(sc), vars[i], error, value);
	}
	memset(&sta, 0, sizeof(sta));
	memcpy(&sta, ic->ic_bss->ni_macaddr, ETHER_ADDR_LEN);
	error = bwfm_fwvar_var_get_data(sc, "sta_info", &sta, sizeof(sta));
	printf("%s: radio station error %d version %u length %u\n",
	    DEVNAME(sc), error, le16toh(sta.ver), le16toh(sta.len));
	if (error != 0 || le16toh(sta.ver) < 3 ||
	    le16toh(sta.len) < offsetof(struct bwfm_sta_info, tx_tot_pkts) ||
	    !IEEE80211_ADDR_EQ(sta.ea, ic->ic_bss->ni_macaddr))
		return;
	printf("%s: radio station flags 0x%x idle %u in %u tx %u fail %u"
	    " rx %u mcast %u decrypt %u bad %u rates %u/%u\n", DEVNAME(sc),
	    le32toh(sta.flags), le32toh(sta.idle), le32toh(sta.in),
	    le32toh(sta.tx_pkts), le32toh(sta.tx_failures),
	    le32toh(sta.rx_ucast_pkts), le32toh(sta.rx_mcast_pkts),
	    le32toh(sta.rx_decrypt_succeeds), le32toh(sta.rx_decrypt_failures),
	    le32toh(sta.tx_rate), le32toh(sta.rx_rate));
	if (le16toh(sta.ver) >= 4 &&
	    le16toh(sta.len) >= offsetof(struct bwfm_sta_info, v5))
		printf("%s: radio rssi %d last %d noise %d tx retries %u"
		    " exhausted %u fw retries %u exhausted %u rx retried %u\n",
		    DEVNAME(sc), sta.rssi[0], sta.rx_lastpkt_rssi[0], sta.nf[0],
		    le32toh(sta.tx_pkts_retries),
		    le32toh(sta.tx_pkts_retry_exhausted),
		    le32toh(sta.tx_pkts_fw_retries),
		    le32toh(sta.tx_pkts_fw_retry_exhausted),
		    le32toh(sta.rx_pkts_retried));
}

int
bwfm_media_change(struct ifnet *ifp)
{
	return 0;
}

/* Chip initialization (SDIO, PCIe) */
int
bwfm_chip_attach(struct bwfm_softc *sc)
{
	struct bwfm_core *core;
	int need_socram = 0;
	int has_socram = 0;
	int cpu_found = 0;
	uint32_t val;

	LIST_INIT(&sc->sc_chip.ch_list);

	if (sc->sc_buscore_ops->bc_prepare(sc) != 0) {
		printf("%s: failed buscore prepare\n", DEVNAME(sc));
		return 1;
	}

	val = sc->sc_buscore_ops->bc_read(sc,
	    BWFM_CHIP_BASE + BWFM_CHIP_REG_CHIPID);
	sc->sc_chip.ch_chip = BWFM_CHIP_CHIPID_ID(val);
	sc->sc_chip.ch_chiprev = BWFM_CHIP_CHIPID_REV(val);

	if ((sc->sc_chip.ch_chip > 0xa000) || (sc->sc_chip.ch_chip < 0x4000))
		snprintf(sc->sc_chip.ch_name, sizeof(sc->sc_chip.ch_name),
		    "%d", sc->sc_chip.ch_chip);
	else
		snprintf(sc->sc_chip.ch_name, sizeof(sc->sc_chip.ch_name),
		    "%x", sc->sc_chip.ch_chip);

	switch (BWFM_CHIP_CHIPID_TYPE(val))
	{
	case BWFM_CHIP_CHIPID_TYPE_SOCI_SB:
		printf("%s: SoC interconnect SB not implemented\n",
		    DEVNAME(sc));
		return 1;
	case BWFM_CHIP_CHIPID_TYPE_SOCI_AI:
		sc->sc_chip.ch_core_isup = bwfm_chip_ai_isup;
		sc->sc_chip.ch_core_disable = bwfm_chip_ai_disable;
		sc->sc_chip.ch_core_reset = bwfm_chip_ai_reset;
		bwfm_chip_dmp_erom_scan(sc);
		break;
	default:
		printf("%s: SoC interconnect %d unknown\n",
		    DEVNAME(sc), BWFM_CHIP_CHIPID_TYPE(val));
		return 1;
	}

	LIST_FOREACH(core, &sc->sc_chip.ch_list, co_link) {
		DPRINTF(("%s: 0x%x:%-2d base 0x%08x wrap 0x%08x\n",
		    DEVNAME(sc), core->co_id, core->co_rev,
		    core->co_base, core->co_wrapbase));

		switch (core->co_id) {
		case BWFM_AGENT_CORE_ARM_CM3:
			need_socram = true;
			/* FALLTHROUGH */
		case BWFM_AGENT_CORE_ARM_CR4:
		case BWFM_AGENT_CORE_ARM_CA7:
			cpu_found = true;
			break;
		case BWFM_AGENT_INTERNAL_MEM:
			has_socram = true;
			break;
		default:
			break;
		}
	}

	if (!cpu_found) {
		printf("%s: CPU core not detected\n", DEVNAME(sc));
		return 1;
	}
	if (need_socram && !has_socram) {
		printf("%s: RAM core not provided\n", DEVNAME(sc));
		return 1;
	}

	bwfm_chip_set_passive(sc);

	if (sc->sc_buscore_ops->bc_reset) {
		sc->sc_buscore_ops->bc_reset(sc);
		bwfm_chip_set_passive(sc);
	}

	if ((core = bwfm_chip_get_core(sc, BWFM_AGENT_CORE_ARM_CR4)) != NULL) {
		bwfm_chip_tcm_ramsize(sc, core);
		bwfm_chip_tcm_rambase(sc);
	} else if ((core = bwfm_chip_get_core(sc, BWFM_AGENT_SYS_MEM)) != NULL) {
		bwfm_chip_sysmem_ramsize(sc, core);
		bwfm_chip_tcm_rambase(sc);
	} else if ((core = bwfm_chip_get_core(sc, BWFM_AGENT_INTERNAL_MEM)) != NULL) {
		bwfm_chip_socram_ramsize(sc, core);
	}

	core = bwfm_chip_get_core(sc, BWFM_AGENT_CORE_CHIPCOMMON);
	sc->sc_chip.ch_cc_caps = sc->sc_buscore_ops->bc_read(sc,
	    core->co_base + BWFM_CHIP_REG_CAPABILITIES);
	sc->sc_chip.ch_cc_caps_ext = sc->sc_buscore_ops->bc_read(sc,
	    core->co_base + BWFM_CHIP_REG_CAPABILITIES_EXT);

	core = bwfm_chip_get_pmu(sc);
	if (sc->sc_chip.ch_cc_caps & BWFM_CHIP_REG_CAPABILITIES_PMU) {
		sc->sc_chip.ch_pmucaps = sc->sc_buscore_ops->bc_read(sc,
		    core->co_base + BWFM_CHIP_REG_PMUCAPABILITIES);
		sc->sc_chip.ch_pmurev = sc->sc_chip.ch_pmucaps &
		    BWFM_CHIP_REG_PMUCAPABILITIES_REV_MASK;
	}

	if (sc->sc_buscore_ops->bc_setup)
		sc->sc_buscore_ops->bc_setup(sc);

	return 0;
}

struct bwfm_core *
bwfm_chip_get_core(struct bwfm_softc *sc, int id)
{
	struct bwfm_core *core;

	LIST_FOREACH(core, &sc->sc_chip.ch_list, co_link) {
		if (core->co_id == id)
			return core;
	}

	return NULL;
}

struct bwfm_core *
bwfm_chip_get_pmu(struct bwfm_softc *sc)
{
	struct bwfm_core *cc, *pmu;

	cc = bwfm_chip_get_core(sc, BWFM_AGENT_CORE_CHIPCOMMON);
	if (cc->co_rev >= 35 && sc->sc_chip.ch_cc_caps_ext &
	    BWFM_CHIP_REG_CAPABILITIES_EXT_AOB_PRESENT) {
		pmu = bwfm_chip_get_core(sc, BWFM_AGENT_CORE_PMU);
		if (pmu)
			return pmu;
	}

	return cc;
}

/* Functions for the AI interconnect */
int
bwfm_chip_ai_isup(struct bwfm_softc *sc, struct bwfm_core *core)
{
	uint32_t ioctl, reset;

	ioctl = sc->sc_buscore_ops->bc_read(sc,
	    core->co_wrapbase + BWFM_AGENT_IOCTL);
	reset = sc->sc_buscore_ops->bc_read(sc,
	    core->co_wrapbase + BWFM_AGENT_RESET_CTL);

	if (((ioctl & (BWFM_AGENT_IOCTL_FGC | BWFM_AGENT_IOCTL_CLK)) ==
	    BWFM_AGENT_IOCTL_CLK) &&
	    ((reset & BWFM_AGENT_RESET_CTL_RESET) == 0))
		return 1;

	return 0;
}

void
bwfm_chip_ai_disable(struct bwfm_softc *sc, struct bwfm_core *core,
    uint32_t prereset, uint32_t reset)
{
	uint32_t val;
	int i;

	val = sc->sc_buscore_ops->bc_read(sc,
	    core->co_wrapbase + BWFM_AGENT_RESET_CTL);
	if ((val & BWFM_AGENT_RESET_CTL_RESET) == 0) {

		sc->sc_buscore_ops->bc_write(sc,
		    core->co_wrapbase + BWFM_AGENT_IOCTL,
		    prereset | BWFM_AGENT_IOCTL_FGC | BWFM_AGENT_IOCTL_CLK);
		sc->sc_buscore_ops->bc_read(sc,
		    core->co_wrapbase + BWFM_AGENT_IOCTL);

		sc->sc_buscore_ops->bc_write(sc,
		    core->co_wrapbase + BWFM_AGENT_RESET_CTL,
		    BWFM_AGENT_RESET_CTL_RESET);
		delay(20);

		for (i = 300; i > 0; i--) {
			if (sc->sc_buscore_ops->bc_read(sc,
			    core->co_wrapbase + BWFM_AGENT_RESET_CTL) ==
			    BWFM_AGENT_RESET_CTL_RESET)
				break;
		}
		if (i == 0)
			printf("%s: timeout on core reset\n", DEVNAME(sc));
	}

	sc->sc_buscore_ops->bc_write(sc,
	    core->co_wrapbase + BWFM_AGENT_IOCTL,
	    reset | BWFM_AGENT_IOCTL_FGC | BWFM_AGENT_IOCTL_CLK);
	sc->sc_buscore_ops->bc_read(sc,
	    core->co_wrapbase + BWFM_AGENT_IOCTL);
}

void
bwfm_chip_ai_reset(struct bwfm_softc *sc, struct bwfm_core *core,
    uint32_t prereset, uint32_t reset, uint32_t postreset)
{
	int i;

	bwfm_chip_ai_disable(sc, core, prereset, reset);

	for (i = 50; i > 0; i--) {
		if ((sc->sc_buscore_ops->bc_read(sc,
		    core->co_wrapbase + BWFM_AGENT_RESET_CTL) &
		    BWFM_AGENT_RESET_CTL_RESET) == 0)
			break;
		sc->sc_buscore_ops->bc_write(sc,
		    core->co_wrapbase + BWFM_AGENT_RESET_CTL, 0);
		delay(60);
	}
	if (i == 0)
		printf("%s: timeout on core reset\n", DEVNAME(sc));

	sc->sc_buscore_ops->bc_write(sc,
	    core->co_wrapbase + BWFM_AGENT_IOCTL,
	    postreset | BWFM_AGENT_IOCTL_CLK);
	sc->sc_buscore_ops->bc_read(sc,
	    core->co_wrapbase + BWFM_AGENT_IOCTL);
}

void
bwfm_chip_dmp_erom_scan(struct bwfm_softc *sc)
{
	uint32_t erom, val, base, wrap;
	uint8_t type = 0;
	uint16_t id;
	uint8_t nmw, nsw, rev;
	struct bwfm_core *core;

	erom = sc->sc_buscore_ops->bc_read(sc,
	    BWFM_CHIP_BASE + BWFM_CHIP_REG_EROMPTR);
	while (type != BWFM_DMP_DESC_EOT) {
		val = sc->sc_buscore_ops->bc_read(sc, erom);
		type = val & BWFM_DMP_DESC_MASK;
		erom += 4;

		if (type != BWFM_DMP_DESC_COMPONENT)
			continue;

		id = (val & BWFM_DMP_COMP_PARTNUM)
		    >> BWFM_DMP_COMP_PARTNUM_S;

		val = sc->sc_buscore_ops->bc_read(sc, erom);
		type = val & BWFM_DMP_DESC_MASK;
		erom += 4;

		if (type != BWFM_DMP_DESC_COMPONENT) {
			printf("%s: not component descriptor\n", DEVNAME(sc));
			return;
		}

		nmw = (val & BWFM_DMP_COMP_NUM_MWRAP)
		    >> BWFM_DMP_COMP_NUM_MWRAP_S;
		nsw = (val & BWFM_DMP_COMP_NUM_SWRAP)
		    >> BWFM_DMP_COMP_NUM_SWRAP_S;
		rev = (val & BWFM_DMP_COMP_REVISION)
		    >> BWFM_DMP_COMP_REVISION_S;

		if (nmw + nsw == 0 && id != BWFM_AGENT_CORE_PMU)
			continue;

		if (bwfm_chip_dmp_get_regaddr(sc, &erom, &base, &wrap))
			continue;

		core = kmem_alloc(sizeof(*core), KM_SLEEP);
		core->co_id = id;
		core->co_base = base;
		core->co_wrapbase = wrap;
		core->co_rev = rev;
		LIST_INSERT_HEAD(&sc->sc_chip.ch_list, core, co_link);
	}
}

int
bwfm_chip_dmp_get_regaddr(struct bwfm_softc *sc, uint32_t *erom,
    uint32_t *base, uint32_t *wrap)
{
	uint8_t type = 0, mpnum __unused = 0;
	uint8_t stype, sztype, wraptype;
	uint32_t val;

	*base = 0;
	*wrap = 0;

	val = sc->sc_buscore_ops->bc_read(sc, *erom);
	type = val & BWFM_DMP_DESC_MASK;
	if (type == BWFM_DMP_DESC_MASTER_PORT) {
		mpnum = (val & BWFM_DMP_MASTER_PORT_NUM)
		    >> BWFM_DMP_MASTER_PORT_NUM_S;
		wraptype = BWFM_DMP_SLAVE_TYPE_MWRAP;
		*erom += 4;
	} else if ((type & ~BWFM_DMP_DESC_ADDRSIZE_GT32) ==
	    BWFM_DMP_DESC_ADDRESS)
		wraptype = BWFM_DMP_SLAVE_TYPE_SWRAP;
	else
		return 1;

	do {
		do {
			val = sc->sc_buscore_ops->bc_read(sc, *erom);
			type = val & BWFM_DMP_DESC_MASK;
			if (type == BWFM_DMP_DESC_COMPONENT)
				return 0;
			if (type == BWFM_DMP_DESC_EOT)
				return 1;
			*erom += 4;
		} while ((type & ~BWFM_DMP_DESC_ADDRSIZE_GT32) !=
		     BWFM_DMP_DESC_ADDRESS);

		if (type & BWFM_DMP_DESC_ADDRSIZE_GT32)
			*erom += 4;

		sztype = (val & BWFM_DMP_SLAVE_SIZE_TYPE)
		    >> BWFM_DMP_SLAVE_SIZE_TYPE_S;
		if (sztype == BWFM_DMP_SLAVE_SIZE_DESC) {
			val = sc->sc_buscore_ops->bc_read(sc, *erom);
			type = val & BWFM_DMP_DESC_MASK;
			if (type & BWFM_DMP_DESC_ADDRSIZE_GT32)
				*erom += 8;
			else
				*erom += 4;
		}
		if (sztype != BWFM_DMP_SLAVE_SIZE_4K)
			continue;

		stype = (val & BWFM_DMP_SLAVE_TYPE) >> BWFM_DMP_SLAVE_TYPE_S;
		if (*base == 0 && stype == BWFM_DMP_SLAVE_TYPE_SLAVE)
			*base = val & BWFM_DMP_SLAVE_ADDR_BASE;
		if (*wrap == 0 && stype == wraptype)
			*wrap = val & BWFM_DMP_SLAVE_ADDR_BASE;
	} while (*base == 0 || *wrap == 0);

	return 0;
}

/* Core configuration */
int
bwfm_chip_set_active(struct bwfm_softc *sc, const uint32_t rstvec)
{
	if (bwfm_chip_get_core(sc, BWFM_AGENT_CORE_ARM_CR4) != NULL)
		return bwfm_chip_cr4_set_active(sc, rstvec);
	if (bwfm_chip_get_core(sc, BWFM_AGENT_CORE_ARM_CA7) != NULL)
		return bwfm_chip_ca7_set_active(sc, rstvec);
	if (bwfm_chip_get_core(sc, BWFM_AGENT_CORE_ARM_CM3) != NULL)
		return bwfm_chip_cm3_set_active(sc);
	return 1;
}

void
bwfm_chip_set_passive(struct bwfm_softc *sc)
{
	if (bwfm_chip_get_core(sc, BWFM_AGENT_CORE_ARM_CR4) != NULL) {
		bwfm_chip_cr4_set_passive(sc);
		return;
	}
	if (bwfm_chip_get_core(sc, BWFM_AGENT_CORE_ARM_CA7) != NULL) {
		bwfm_chip_ca7_set_passive(sc);
		return;
	}
	if (bwfm_chip_get_core(sc, BWFM_AGENT_CORE_ARM_CM3) != NULL) {
		bwfm_chip_cm3_set_passive(sc);
		return;
	}
}

int
bwfm_chip_cr4_set_active(struct bwfm_softc *sc, const uint32_t rstvec)
{
	struct bwfm_core *core;

	sc->sc_buscore_ops->bc_activate(sc, rstvec);
	core = bwfm_chip_get_core(sc, BWFM_AGENT_CORE_ARM_CR4);
	sc->sc_chip.ch_core_reset(sc, core,
	    BWFM_AGENT_IOCTL_ARMCR4_CPUHALT, 0, 0);

	return 0;
}

void
bwfm_chip_cr4_set_passive(struct bwfm_softc *sc)
{
	struct bwfm_core *core;
	uint32_t val;

	core = bwfm_chip_get_core(sc, BWFM_AGENT_CORE_ARM_CR4);
	val = sc->sc_buscore_ops->bc_read(sc,
	    core->co_wrapbase + BWFM_AGENT_IOCTL);
	sc->sc_chip.ch_core_reset(sc, core,
	    val & BWFM_AGENT_IOCTL_ARMCR4_CPUHALT,
	    BWFM_AGENT_IOCTL_ARMCR4_CPUHALT,
	    BWFM_AGENT_IOCTL_ARMCR4_CPUHALT);

	core = bwfm_chip_get_core(sc, BWFM_AGENT_CORE_80211);
	sc->sc_chip.ch_core_reset(sc, core, BWFM_AGENT_D11_IOCTL_PHYRESET |
	    BWFM_AGENT_D11_IOCTL_PHYCLOCKEN, BWFM_AGENT_D11_IOCTL_PHYCLOCKEN,
	    BWFM_AGENT_D11_IOCTL_PHYCLOCKEN);
}

int
bwfm_chip_ca7_set_active(struct bwfm_softc *sc, const uint32_t rstvec)
{
	struct bwfm_core *core;

	sc->sc_buscore_ops->bc_activate(sc, rstvec);
	core = bwfm_chip_get_core(sc, BWFM_AGENT_CORE_ARM_CA7);
	sc->sc_chip.ch_core_reset(sc, core,
	    BWFM_AGENT_IOCTL_ARMCR4_CPUHALT, 0, 0);

	return 0;
}

void
bwfm_chip_ca7_set_passive(struct bwfm_softc *sc)
{
	struct bwfm_core *core;
	uint32_t val;

	core = bwfm_chip_get_core(sc, BWFM_AGENT_CORE_ARM_CA7);
	val = sc->sc_buscore_ops->bc_read(sc,
	    core->co_wrapbase + BWFM_AGENT_IOCTL);
	sc->sc_chip.ch_core_reset(sc, core,
	    val & BWFM_AGENT_IOCTL_ARMCR4_CPUHALT,
	    BWFM_AGENT_IOCTL_ARMCR4_CPUHALT,
	    BWFM_AGENT_IOCTL_ARMCR4_CPUHALT);

	core = bwfm_chip_get_core(sc, BWFM_AGENT_CORE_80211);
	sc->sc_chip.ch_core_reset(sc, core, BWFM_AGENT_D11_IOCTL_PHYRESET |
	    BWFM_AGENT_D11_IOCTL_PHYCLOCKEN, BWFM_AGENT_D11_IOCTL_PHYCLOCKEN,
	    BWFM_AGENT_D11_IOCTL_PHYCLOCKEN);
}

int
bwfm_chip_cm3_set_active(struct bwfm_softc *sc)
{
	struct bwfm_core *core;

	core = bwfm_chip_get_core(sc, BWFM_AGENT_INTERNAL_MEM);
	if (!sc->sc_chip.ch_core_isup(sc, core))
		return 1;

	sc->sc_buscore_ops->bc_activate(sc, 0);

	core = bwfm_chip_get_core(sc, BWFM_AGENT_CORE_ARM_CM3);
	sc->sc_chip.ch_core_reset(sc, core, 0, 0, 0);

	return 0;
}

void
bwfm_chip_cm3_set_passive(struct bwfm_softc *sc)
{
	struct bwfm_core *core;

	core = bwfm_chip_get_core(sc, BWFM_AGENT_CORE_ARM_CM3);
	sc->sc_chip.ch_core_disable(sc, core, 0, 0);
	core = bwfm_chip_get_core(sc, BWFM_AGENT_CORE_80211);
	sc->sc_chip.ch_core_reset(sc, core, BWFM_AGENT_D11_IOCTL_PHYRESET |
	    BWFM_AGENT_D11_IOCTL_PHYCLOCKEN, BWFM_AGENT_D11_IOCTL_PHYCLOCKEN,
	    BWFM_AGENT_D11_IOCTL_PHYCLOCKEN);
	core = bwfm_chip_get_core(sc, BWFM_AGENT_INTERNAL_MEM);
	sc->sc_chip.ch_core_reset(sc, core, 0, 0, 0);

	if (sc->sc_chip.ch_chip == BRCM_CC_43430_CHIP_ID) {
		sc->sc_buscore_ops->bc_write(sc,
		    core->co_base + BWFM_SOCRAM_BANKIDX, 3);
		sc->sc_buscore_ops->bc_write(sc,
		    core->co_base + BWFM_SOCRAM_BANKPDA, 0);
	}
}

int
bwfm_chip_sr_capable(struct bwfm_softc *sc)
{
	struct bwfm_core *core;
	uint32_t reg;

	if (sc->sc_chip.ch_pmurev < 17)
		return 0;

	switch (sc->sc_chip.ch_chip) {
	case BRCM_CC_4345_CHIP_ID:
	case BRCM_CC_4354_CHIP_ID:
	case BRCM_CC_4356_CHIP_ID:
		core = bwfm_chip_get_pmu(sc);
		sc->sc_buscore_ops->bc_write(sc, core->co_base +
		    BWFM_CHIP_REG_CHIPCONTROL_ADDR, 3);
		reg = sc->sc_buscore_ops->bc_read(sc, core->co_base +
		    BWFM_CHIP_REG_CHIPCONTROL_DATA);
		return (reg & (1 << 2)) != 0;
	case BRCM_CC_43241_CHIP_ID:
	case BRCM_CC_4335_CHIP_ID:
	case BRCM_CC_4339_CHIP_ID:
		core = bwfm_chip_get_pmu(sc);
		sc->sc_buscore_ops->bc_write(sc, core->co_base +
		    BWFM_CHIP_REG_CHIPCONTROL_ADDR, 3);
		reg = sc->sc_buscore_ops->bc_read(sc, core->co_base +
		    BWFM_CHIP_REG_CHIPCONTROL_DATA);
		return reg != 0;
	case BRCM_CC_43430_CHIP_ID:
		core = bwfm_chip_get_core(sc, BWFM_AGENT_CORE_CHIPCOMMON);
		reg = sc->sc_buscore_ops->bc_read(sc, core->co_base +
		    BWFM_CHIP_REG_SR_CONTROL1);
		return reg != 0;
	default:
		core = bwfm_chip_get_pmu(sc);
		reg = sc->sc_buscore_ops->bc_read(sc, core->co_base +
		    BWFM_CHIP_REG_PMUCAPABILITIES_EXT);
		if ((reg & BWFM_CHIP_REG_PMUCAPABILITIES_SR_SUPP) == 0)
			return 0;
		reg = sc->sc_buscore_ops->bc_read(sc, core->co_base +
		    BWFM_CHIP_REG_RETENTION_CTL);
		return (reg & (BWFM_CHIP_REG_RETENTION_CTL_MACPHY_DIS |
		               BWFM_CHIP_REG_RETENTION_CTL_LOGIC_DIS)) == 0;
	}
}

/* RAM size helpers */
void
bwfm_chip_socram_ramsize(struct bwfm_softc *sc, struct bwfm_core *core)
{
	uint32_t coreinfo, nb, lss, banksize, bankinfo;
	uint32_t ramsize = 0, srsize = 0;
	int i;

	if (!sc->sc_chip.ch_core_isup(sc, core))
		sc->sc_chip.ch_core_reset(sc, core, 0, 0, 0);

	coreinfo = sc->sc_buscore_ops->bc_read(sc,
	    core->co_base + BWFM_SOCRAM_COREINFO);
	nb = (coreinfo & BWFM_SOCRAM_COREINFO_SRNB_MASK)
	    >> BWFM_SOCRAM_COREINFO_SRNB_SHIFT;

	if (core->co_rev <= 7 || core->co_rev == 12) {
		banksize = coreinfo & BWFM_SOCRAM_COREINFO_SRBSZ_MASK;
		lss = (coreinfo & BWFM_SOCRAM_COREINFO_LSS_MASK)
		    >> BWFM_SOCRAM_COREINFO_LSS_SHIFT;
		if (lss != 0)
			nb--;
		ramsize = nb * (1 << (banksize + BWFM_SOCRAM_COREINFO_SRBSZ_BASE));
		if (lss != 0)
			ramsize += (1 << ((lss - 1) + BWFM_SOCRAM_COREINFO_SRBSZ_BASE));
	} else {
		for (i = 0; i < nb; i++) {
			sc->sc_buscore_ops->bc_write(sc,
			    core->co_base + BWFM_SOCRAM_BANKIDX,
			    (BWFM_SOCRAM_BANKIDX_MEMTYPE_RAM <<
			    BWFM_SOCRAM_BANKIDX_MEMTYPE_SHIFT) | i);
			bankinfo = sc->sc_buscore_ops->bc_read(sc,
			    core->co_base + BWFM_SOCRAM_BANKINFO);
			banksize = ((bankinfo & BWFM_SOCRAM_BANKINFO_SZMASK) + 1)
			    * BWFM_SOCRAM_BANKINFO_SZBASE;
			ramsize += banksize;
			if (bankinfo & BWFM_SOCRAM_BANKINFO_RETNTRAM_MASK)
				srsize += banksize;
		}
	}

	switch (sc->sc_chip.ch_chip) {
	case BRCM_CC_4334_CHIP_ID:
		if (sc->sc_chip.ch_chiprev < 2)
			srsize = 32 * 1024;
		break;
	case BRCM_CC_43430_CHIP_ID:
		srsize = 64 * 1024;
		break;
	default:
		break;
	}

	sc->sc_chip.ch_ramsize = ramsize;
	sc->sc_chip.ch_srsize = srsize;
}

void
bwfm_chip_sysmem_ramsize(struct bwfm_softc *sc, struct bwfm_core *core)
{
	uint32_t coreinfo, nb, banksize, bankinfo;
	uint32_t ramsize = 0;
	int i;

	if (!sc->sc_chip.ch_core_isup(sc, core))
		sc->sc_chip.ch_core_reset(sc, core, 0, 0, 0);

	coreinfo = sc->sc_buscore_ops->bc_read(sc,
	    core->co_base + BWFM_SOCRAM_COREINFO);
	nb = (coreinfo & BWFM_SOCRAM_COREINFO_SRNB_MASK)
	    >> BWFM_SOCRAM_COREINFO_SRNB_SHIFT;

	for (i = 0; i < nb; i++) {
		sc->sc_buscore_ops->bc_write(sc,
		    core->co_base + BWFM_SOCRAM_BANKIDX,
		    (BWFM_SOCRAM_BANKIDX_MEMTYPE_RAM <<
		    BWFM_SOCRAM_BANKIDX_MEMTYPE_SHIFT) | i);
		bankinfo = sc->sc_buscore_ops->bc_read(sc,
		    core->co_base + BWFM_SOCRAM_BANKINFO);
		banksize = ((bankinfo & BWFM_SOCRAM_BANKINFO_SZMASK) + 1)
		    * BWFM_SOCRAM_BANKINFO_SZBASE;
		ramsize += banksize;
	}

	sc->sc_chip.ch_ramsize = ramsize;
}

void
bwfm_chip_tcm_ramsize(struct bwfm_softc *sc, struct bwfm_core *core)
{
	uint32_t cap, nab, nbb, totb, bxinfo, ramsize = 0;
	int i;

	cap = sc->sc_buscore_ops->bc_read(sc, core->co_base + BWFM_ARMCR4_CAP);
	nab = (cap & BWFM_ARMCR4_CAP_TCBANB_MASK) >> BWFM_ARMCR4_CAP_TCBANB_SHIFT;
	nbb = (cap & BWFM_ARMCR4_CAP_TCBBNB_MASK) >> BWFM_ARMCR4_CAP_TCBBNB_SHIFT;
	totb = nab + nbb;

	for (i = 0; i < totb; i++) {
		sc->sc_buscore_ops->bc_write(sc,
		    core->co_base + BWFM_ARMCR4_BANKIDX, i);
		bxinfo = sc->sc_buscore_ops->bc_read(sc,
		    core->co_base + BWFM_ARMCR4_BANKINFO);
		ramsize += ((bxinfo & BWFM_ARMCR4_BANKINFO_BSZ_MASK) + 1) *
		    BWFM_ARMCR4_BANKINFO_BSZ_MULT;
	}

	sc->sc_chip.ch_ramsize = ramsize;
}

void
bwfm_chip_tcm_rambase(struct bwfm_softc *sc)
{
	switch (sc->sc_chip.ch_chip) {
	case BRCM_CC_4345_CHIP_ID:
		sc->sc_chip.ch_rambase = 0x198000;
		break;
	case BRCM_CC_4335_CHIP_ID:
	case BRCM_CC_4339_CHIP_ID:
	case BRCM_CC_4350_CHIP_ID:
	case BRCM_CC_4354_CHIP_ID:
	case BRCM_CC_4356_CHIP_ID:
	case BRCM_CC_43567_CHIP_ID:
	case BRCM_CC_43569_CHIP_ID:
	case BRCM_CC_43570_CHIP_ID:
	case BRCM_CC_4358_CHIP_ID:
	case BRCM_CC_4359_CHIP_ID:
	case BRCM_CC_43602_CHIP_ID:
	case BRCM_CC_4371_CHIP_ID:
		sc->sc_chip.ch_rambase = 0x180000;
		break;
	case BRCM_CC_43465_CHIP_ID:
	case BRCM_CC_43525_CHIP_ID:
	case BRCM_CC_4365_CHIP_ID:
	case BRCM_CC_4366_CHIP_ID:
		sc->sc_chip.ch_rambase = 0x200000;
		break;
	case CY_CC_4373_CHIP_ID:
		sc->sc_chip.ch_rambase = 0x160000;
		break;
	default:
		printf("%s: unknown chip: %d\n", DEVNAME(sc),
		    sc->sc_chip.ch_chip);
		break;
	}
}

/* BCDC protocol implementation */
int
bwfm_proto_bcdc_query_dcmd(struct bwfm_softc *sc, int ifidx,
    int cmd, char *buf, size_t *len)
{
	struct bwfm_proto_bcdc_dcmd *dcmd;
	size_t size;
	int reqid;
	int ret = 1;

	/* One request owns the shared reply queue until its response arrives. */
	reqid = sc->sc_bcdc_reqid;
	sc->sc_bcdc_reqid = (reqid + 1) & 0xffff;

	dcmd = kmem_zalloc(sizeof(*dcmd), KM_SLEEP);
	if (*len > sizeof(dcmd->buf))
		goto err;

	dcmd->hdr.cmd = htole32(cmd);
	dcmd->hdr.len = htole32(*len);
	dcmd->hdr.flags |= BWFM_BCDC_DCMD_GET;
	dcmd->hdr.flags |= BWFM_BCDC_DCMD_ID_SET(reqid);
	dcmd->hdr.flags |= BWFM_BCDC_DCMD_IF_SET(ifidx);
	dcmd->hdr.flags = htole32(dcmd->hdr.flags);
	memcpy(&dcmd->buf, buf, *len);

	if (sc->sc_bus_ops->bs_txctl(sc, (void *)dcmd,
	     sizeof(dcmd->hdr) + *len)) {
		DPRINTF(("%s: tx failed\n", DEVNAME(sc)));
		goto err;
	}

	do {
		/* A stale, shorter response must not shrink the next read. */
		size = sizeof(*dcmd);
		if (sc->sc_bus_ops->bs_rxctl(sc, (void *)dcmd, &size)) {
			DPRINTF(("%s: rx failed\n", DEVNAME(sc)));
			goto err;
		}
		if (size < sizeof(dcmd->hdr))
			goto err;
		dcmd->hdr.cmd = le32toh(dcmd->hdr.cmd);
		dcmd->hdr.len = le32toh(dcmd->hdr.len);
		dcmd->hdr.flags = le32toh(dcmd->hdr.flags);
		dcmd->hdr.status = le32toh(dcmd->hdr.status);
	} while (BWFM_BCDC_DCMD_ID_GET(dcmd->hdr.flags) != reqid);


	if ((dcmd->hdr.flags & BWFM_BCDC_DCMD_ERROR) == 0 && buf) {
		size -= sizeof(dcmd->hdr);
		*len = MIN(*len, size);
		memcpy(buf, dcmd->buf, *len);
	}

	if (dcmd->hdr.flags & BWFM_BCDC_DCMD_ERROR)
		ret = dcmd->hdr.status;
	else
		ret = 0;
err:
	explicit_memset(dcmd, 0, sizeof(*dcmd));
	kmem_free(dcmd, sizeof(*dcmd));
	return ret;
}

int
bwfm_proto_bcdc_set_dcmd(struct bwfm_softc *sc, int ifidx,
    int cmd, char *buf, size_t len)
{
	struct bwfm_proto_bcdc_dcmd *dcmd;
	size_t size;
	int ret = 1, reqid;

	/* One request owns the shared reply queue until its response arrives. */
	reqid = sc->sc_bcdc_reqid;
	sc->sc_bcdc_reqid = (reqid + 1) & 0xffff;

	dcmd = kmem_zalloc(sizeof(*dcmd), KM_SLEEP);
	if (len > sizeof(dcmd->buf))
		goto err;

	dcmd->hdr.cmd = htole32(cmd);
	dcmd->hdr.len = htole32(len);
	dcmd->hdr.flags |= BWFM_BCDC_DCMD_SET;
	dcmd->hdr.flags |= BWFM_BCDC_DCMD_ID_SET(reqid);
	dcmd->hdr.flags |= BWFM_BCDC_DCMD_IF_SET(ifidx);
	dcmd->hdr.flags = htole32(dcmd->hdr.flags);
	memcpy(&dcmd->buf, buf, len);

	if (sc->sc_bus_ops->bs_txctl(sc, (void *)dcmd,
	    sizeof(dcmd->hdr) + len)) {
		DPRINTF(("%s: tx failed\n", DEVNAME(sc)));
		goto err;
	}

	do {
		/* A stale, shorter response must not shrink the next read. */
		size = sizeof(*dcmd);
		if (sc->sc_bus_ops->bs_rxctl(sc, (void *)dcmd, &size)) {
			DPRINTF(("%s: rx failed\n", DEVNAME(sc)));
			goto err;
		}
		if (size < sizeof(dcmd->hdr))
			goto err;
		dcmd->hdr.cmd = le32toh(dcmd->hdr.cmd);
		dcmd->hdr.len = le32toh(dcmd->hdr.len);
		dcmd->hdr.flags = le32toh(dcmd->hdr.flags);
		dcmd->hdr.status = le32toh(dcmd->hdr.status);
	} while (BWFM_BCDC_DCMD_ID_GET(dcmd->hdr.flags) != reqid);


	if (dcmd->hdr.flags & BWFM_BCDC_DCMD_ERROR)
		ret = dcmd->hdr.status;
	else
		ret = 0;
err:
	explicit_memset(dcmd, 0, sizeof(*dcmd));
	kmem_free(dcmd, sizeof(*dcmd));
	return ret;
}

void
bwfm_process_blob(struct bwfm_softc *sc, const char *var, uint8_t **blob,
    size_t *blobsize)
{
	struct bwfm_dload_data *data;
	size_t off, remain, len;

	if (*blob == NULL || *blobsize == 0)
		return;

	off = 0;
	remain = *blobsize;
	data = kmem_alloc(sizeof(*data) + BWFM_DLOAD_MAX_LEN, KM_SLEEP);

	while (remain) {
		len = uimin(remain, BWFM_DLOAD_MAX_LEN);

		data->flag = htole16(BWFM_DLOAD_FLAG_HANDLER_VER_1);
		if (off == 0)
			data->flag |= htole16(BWFM_DLOAD_FLAG_BEGIN);
		if (remain <= BWFM_DLOAD_MAX_LEN)
			data->flag |= htole16(BWFM_DLOAD_FLAG_END);
		data->type = htole16(BWFM_DLOAD_TYPE_CLM);
		data->len = htole32(len);
		data->crc = 0;
		memcpy(data->data, *blob + off, len);

		if (bwfm_fwvar_var_set_data(sc, var, data,
		    sizeof(*data) + len)) {
			printf("%s: could not load blob (%s)\n", DEVNAME(sc),
			    var);
			break;
		}

		off += len;
		remain -= len;
	}

	kmem_free(data, sizeof(*data) + BWFM_DLOAD_MAX_LEN);
	// kmem_free(*blob, *blobsize);
	*blob = NULL;
	*blobsize = 0;
}

/* FW Variable code */
int
bwfm_fwvar_cmd_get_data(struct bwfm_softc *sc, int cmd, void *data, size_t len)
{
	int error;

	mutex_enter(&sc->sc_control_lock);
	error = sc->sc_proto_ops->proto_query_dcmd(sc, 0, cmd, data, &len);
	mutex_exit(&sc->sc_control_lock);
	return error;
}

int
bwfm_fwvar_cmd_set_data(struct bwfm_softc *sc, int cmd, void *data, size_t len)
{
	int error;

	mutex_enter(&sc->sc_control_lock);
	error = sc->sc_proto_ops->proto_set_dcmd(sc, 0, cmd, data, len);
	mutex_exit(&sc->sc_control_lock);
	return error;
}

int
bwfm_fwvar_cmd_get_int(struct bwfm_softc *sc, int cmd, uint32_t *data)
{
	int ret;
	ret = bwfm_fwvar_cmd_get_data(sc, cmd, data, sizeof(*data));
	*data = le32toh(*data);
	return ret;
}

int
bwfm_fwvar_cmd_set_int(struct bwfm_softc *sc, int cmd, uint32_t data)
{
	data = htole32(data);
	return bwfm_fwvar_cmd_set_data(sc, cmd, &data, sizeof(data));
}

int
bwfm_fwvar_var_get_data(struct bwfm_softc *sc, const char *name, void *data, size_t len)
{
	char *buf;
	int ret;

	buf = kmem_alloc(strlen(name) + 1 + len, KM_SLEEP);
	memcpy(buf, name, strlen(name) + 1);
	memcpy(buf + strlen(name) + 1, data, len);
	ret = bwfm_fwvar_cmd_get_data(sc, BWFM_C_GET_VAR,
	    buf, strlen(name) + 1 + len);
	memcpy(data, buf, len);
	kmem_free(buf, strlen(name) + 1 + len);
	return ret;
}

int
bwfm_fwvar_var_set_data(struct bwfm_softc *sc, const char *name, void *data, size_t len)
{
	char *buf;
	int ret;

	buf = kmem_alloc(strlen(name) + 1 + len, KM_SLEEP);
	memcpy(buf, name, strlen(name) + 1);
	memcpy(buf + strlen(name) + 1, data, len);
	ret = bwfm_fwvar_cmd_set_data(sc, BWFM_C_SET_VAR,
	    buf, strlen(name) + 1 + len);
	kmem_free(buf, strlen(name) + 1 + len);
	return ret;
}

int
bwfm_fwvar_var_get_int(struct bwfm_softc *sc, const char *name, uint32_t *data)
{
	int ret;
	ret = bwfm_fwvar_var_get_data(sc, name, data, sizeof(*data));
	*data = le32toh(*data);
	return ret;
}

int
bwfm_fwvar_var_set_int(struct bwfm_softc *sc, const char *name, uint32_t data)
{
	data = htole32(data);
	return bwfm_fwvar_var_set_data(sc, name, &data, sizeof(data));
}

/* Reject a reply that does not contain every byte consumed by the caller. */
static int
bwfm_fwvar_var_get_checked(struct bwfm_softc *sc, const char *name,
    void *data, size_t len)
{
	char *buf;
	size_t buflen = strlen(name) + 1 + len;
	size_t received = buflen;
	int error;

	buf = kmem_zalloc(buflen, KM_SLEEP);
	memcpy(buf, name, strlen(name) + 1);
	mutex_enter(&sc->sc_control_lock);
	error = sc->sc_proto_ops->proto_query_dcmd(sc, 0, BWFM_C_GET_VAR,
	    buf, &received);
	mutex_exit(&sc->sc_control_lock);
	if (error == 0 && received < len)
		error = EIO;
	if (error == 0)
		memcpy(data, buf, len);
	explicit_memset(buf, 0, buflen);
	kmem_free(buf, buflen);
	return error;
}

/* The supported firmware contract excludes RRM measurement requests. */
static bool
bwfm_sta_action_valid(const uint8_t *body, size_t len, bool rx)
{
	return ieee80211_sta_action_valid(body, len, !rx,
	    IEEE80211_STA_ACTION_BTM | IEEE80211_STA_ACTION_NR |
	    IEEE80211_STA_ACTION_RM_REPORT, IEEE80211_STA_MAX_BODY);
}

/* FullMAC uses the selected RSN IE, not software cipher defaults. */
static bool
bwfm_sta_security(struct bwfm_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;

	return (sc->sc_sae_enabled ||
	    (ic->ic_flags & IEEE80211_F_WPA) == IEEE80211_F_WPA2) &&
	    ieee80211_sta_rsn_valid(ic->ic_opt_ie, ic->ic_opt_ie_len,
	    sc->sc_sae_enabled, true);
}

/* A missing SET reply does not prove that firmware ignored the command. */
static int
bwfm_sta_wnm(struct bwfm_softc *sc, bool enable)
{
	uint32_t value = 0;
	if (!enable && !sc->sc_sta_wnm_maybe_enabled)
		return 0;
	if (enable)
		sc->sc_sta_wnm_maybe_enabled = true;
	if (bwfm_fwvar_var_set_int(sc, "wnm", enable ? 1 : 0) ||
	    bwfm_fwvar_var_get_checked(sc, "wnm", &value, sizeof(value)) ||
	    le32toh(value) != (enable ? 1U : 0U))
		return EIO;
	sc->sc_sta_wnm_maybe_enabled = enable;
	return 0;
}

/* The firmware lengths include the fixed association headers. */
static void
bwfm_sta_assoc_ies(struct bwfm_softc *sc)
{
	uint8_t info[28] = { 0 };
	uint8_t *buf;
	size_t request, response, fixed;
	uint32_t generation = sc->sc_sta_generation;

	sc->sc_sta_assoc_len = 0;
	if (bwfm_fwvar_var_get_checked(sc, "assoc_info", info, sizeof(info)))
		return;
	request = le32dec(info);
	response = le32dec(info + 4);
	fixed = (le32dec(info + 8) & 1) ? 10 : 4;
	if (request < fixed || response < 6)
		return;
	request -= fixed;
	response -= 6;
	if (request == 0 || response == 0 ||
	    request > sizeof(sc->sc_sta_assoc) - 4 ||
	    response > sizeof(sc->sc_sta_assoc) - 4 - request)
		return;
	buf = kmem_zalloc(IEEE80211_STA_MAX_BODY, KM_SLEEP);
	if (bwfm_fwvar_var_get_checked(sc, "assoc_req_ies", buf, request) ||
	    !ieee80211_sta_ies_valid(buf, request))
		goto out;
	memcpy(sc->sc_sta_assoc + 4, buf, request);
	memset(buf, 0, IEEE80211_STA_MAX_BODY);
	if (bwfm_fwvar_var_get_checked(sc, "assoc_resp_ies", buf, response) ||
	    !ieee80211_sta_ies_valid(buf, response) ||
	    generation != sc->sc_sta_generation)
		goto out;
	memcpy(sc->sc_sta_assoc + 4 + request, buf, response);
	le16enc(sc->sc_sta_assoc, request);
	le16enc(sc->sc_sta_assoc + 2, response);
	sc->sc_sta_assoc_len = 4 + request + response;
out:
	kmem_free(buf, IEEE80211_STA_MAX_BODY);
}

/* Host-managed BSS transitions: policy remains in wpa_supplicant. */
static bool
bwfm_sta_ready(struct bwfm_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;

	return sc->sc_sta_enabled && ic->ic_opmode == IEEE80211_M_STA &&
	    !sc->sc_detaching && ic->ic_bss != NULL &&
	    ic->ic_state == IEEE80211_S_RUN &&
	    bwfm_sta_security(sc) &&
	    ic->ic_bss->ni_chan != IEEE80211_CHAN_ANYC &&
	    (sc->sc_if.if_flags & IFF_RUNNING) != 0;
}

static void
bwfm_sta_tx_done(struct bwfm_softc *sc, int tx_error, bool ack_known,
    bool ack)
{
	struct ieee80211req_sta_mgmt notice;
	struct ieee80211com *ic = &sc->sc_ic;
	bool notify;

	if (!sc->sc_sta_tx_pending)
		return;
	sc->sc_sta_tx_pending = false;
	notify = ieee80211_sta_action_report(&ic->ic_sta_action,
	    &sc->sc_sta_tx, tx_error, ack_known, ack, &notice);
	(void)ieee80211_sta_action_release(&ic->ic_sta_action, &sc->sc_sta_tx);
	if (notify)
		rt_ieee80211msg(&sc->sc_if, RTM_IEEE80211_STA_TX, &notice,
		    offsetof(struct ieee80211req_sta_mgmt, data));
}

/* The firmware completion carries this transport ID, not the WPA cookie. */
static bool
bwfm_sta_tx_event_match(struct bwfm_softc *sc, uint32_t packetid)
{
	return sc->sc_sta_tx_pending && packetid != 0 &&
	    packetid == sc->sc_sta_packetid;
}

/* Decode only status classes whose action-frame meaning is explicit. */
static void
bwfm_sta_tx_status(uint32_t status, int *tx_error, bool *ack_known,
    bool *ack)
{
	*tx_error = 0;
	*ack_known = false;
	*ack = false;
	switch (status) {
	case BWFM_E_STATUS_SUCCESS:
		*ack_known = true;
		*ack = true;
		break;
	case BWFM_E_STATUS_NO_ACK:
		*ack_known = true;
		break;
	case BWFM_E_STATUS_TIMEOUT:
		*tx_error = ETIMEDOUT;
		break;
	case BWFM_E_STATUS_ABORT:
		*tx_error = ECANCELED;
		break;
	default:
		*tx_error = EIO;
		break;
	}
}

static void
bwfm_sta_scan_done(struct bwfm_softc *sc, bool aborted)
{
	bool legacy;
	struct ieee80211com *ic = &sc->sc_ic;

	if (!sc->sc_sta_bgscan && !sc->sc_sta_scan_draining)
		return;
	sc->sc_sta_bgscan = false;
	sc->sc_sta_scan_started = false;
	(void)ieee80211_sta_scan_report(&sc->sc_ic, &sc->sc_sta_scan, aborted);
	(void)ieee80211_sta_scan_release(&sc->sc_ic, &sc->sc_sta_scan);
	sc->sc_sta_scan_draining = false;
	legacy = sc->sc_sta_legacy_scan_pending;
	sc->sc_sta_legacy_scan_pending = false;
	if (legacy && !sc->sc_detaching &&
	    (sc->sc_if.if_flags & IFF_RUNNING) != 0 &&
	    ic->ic_state == IEEE80211_S_SCAN)
		(void)bwfm_scan(sc, NULL, 0);
}

static bool
bwfm_sta_scan_defer_legacy(struct bwfm_softc *sc)
{
	if (!sc->sc_sta_scan_draining)
		return false;
	sc->sc_sta_legacy_scan_pending = true;
	return true;
}

/* A successful firmware DOWN is the physical reset/drain acknowledgement. */
static void
bwfm_sta_scan_reset(struct bwfm_softc *sc)
{
	if (!sc->sc_sta_bgscan && !sc->sc_sta_scan_draining) {
		sc->sc_sta_legacy_scan_pending = false;
		return;
	}
	sc->sc_sta_legacy_scan_pending = false;
	if (++sc->sc_scan_id == 0)
		sc->sc_scan_id++;
	bwfm_sta_scan_done(sc, true);
}

static void
bwfm_sta_scan_cancel(struct bwfm_softc *sc)
{
	struct bwfm_escan_params params;
	bool started;

	if (!sc->sc_sta_bgscan)
		return;
	started = sc->sc_sta_scan_started;
	sc->sc_sta_bgscan = false;
	sc->sc_sta_scan_generation++;
	(void)ieee80211_sta_scan_report(&sc->sc_ic, &sc->sc_sta_scan, true);
	if (!started) {
		(void)ieee80211_sta_scan_release(&sc->sc_ic, &sc->sc_sta_scan);
		return;
	}
	sc->sc_sta_scan_draining = true;
	memset(&params, 0, sizeof(params));
	params.version = htole32(BWFM_ESCAN_REQ_VERSION);
	params.action = htole16(WL_ESCAN_ACTION_ABORT);
	params.sync_id = htole16(sc->sc_scan_id);
	/* Keep the old sync ID until its completion releases radio ownership. */
	bwfm_fwvar_var_set_data(sc, "escan", &params, sizeof(params));
}

static int
bwfm_sta_mgmt(struct ieee80211com *ic, struct ieee80211req_sta_mgmt *req)
{
	struct bwfm_softc *sc = ic->ic_ifp->if_softc;
	struct bwfm_task *t;
	int s, error = 0;

	if (sc->sc_detaching)
		return ENXIO;
	if (req->op >= IEEE80211_STA_TX && req->op != IEEE80211_STA_CANCEL_SCAN &&
	    (req->generation != sc->sc_sta_generation ||
	    ic->ic_bss == NULL ||
	    !IEEE80211_ADDR_EQ(req->bssid, ic->ic_bss->ni_bssid)))
		return ESTALE;
	/* This firmware protocol has been exercised on CYW43455 only. */
	if (sc->sc_chip.ch_chip != BRCM_CC_4345_CHIP_ID ||
	    ic->ic_opmode != IEEE80211_M_STA)
		return EOPNOTSUPP;
	s = splnet();
	switch (req->op) {
	case IEEE80211_STA_GET:
		req->flags = IEEE80211_STA_CAP_BTM | IEEE80211_STA_CAP_NR |
		    IEEE80211_STA_CAP_RM_REPORT_TX | IEEE80211_STA_CAP_SCAN;
		req->generation = sc->sc_sta_generation;
		req->len = IEEE80211_ADDR_LEN;
		IEEE80211_ADDR_COPY(req->data, ic->ic_myaddr);
		if (bwfm_sta_ready(sc)) {
			req->flags |= IEEE80211_STA_ASSOCIATED;
			req->freq = ic->ic_bss->ni_chan->ic_freq;
			IEEE80211_ADDR_COPY(req->bssid, ic->ic_bss->ni_bssid);
			if (sc->sc_sta_assoc_len != 0) {
				req->flags |= IEEE80211_STA_ASSOC_IES;
				memcpy(req->data + 6, sc->sc_sta_assoc, sc->sc_sta_assoc_len);
				req->len += sc->sc_sta_assoc_len;
			}
		}
		goto out;
	case IEEE80211_STA_ENABLE:
	case IEEE80211_STA_DISABLE:
		if (req->len != 0) {
			error = EINVAL;
			goto out;
		}
		sc->sc_sta_enabled = req->op == IEEE80211_STA_ENABLE;
		if (!sc->sc_sta_enabled) {
			ieee80211_sta_action_invalidate(&ic->ic_sta_action);
			bwfm_sta_tx_done(sc, 0, false, false);
			bwfm_sta_scan_cancel(sc);
			error = bwfm_sta_wnm(sc, false);
			if (error && (sc->sc_if.if_flags & IFF_RUNNING))
				bwfm_stop(&sc->sc_if, 1);
		}
		goto out;
	case IEEE80211_STA_CANCEL_SCAN:
		if (req->cookie == 0 || req->cookie != sc->sc_sta_scan.cookie) {
			error = ESTALE;
			goto out;
		}
		if (!ieee80211_sta_scan_match(ic, req)) {
			error = ESTALE;
			goto out;
		}
		if (req->len != 0) {
			error = EINVAL;
			goto out;
		}
		bwfm_sta_scan_cancel(sc);
		goto out;
	case IEEE80211_STA_CANCEL_TX:
		if (req->len != 0) {
			error = EINVAL;
			goto out;
		}
		if (!sc->sc_sta_tx_pending ||
		    !ieee80211_sta_action_cancel(&ic->ic_sta_action, req)) {
			error = ESTALE;
			goto out;
		}
		bwfm_sta_tx_done(sc, 0, false, false);
		goto out;
	case IEEE80211_STA_TX:
		if (req->cookie == 0 || !bwfm_sta_action_valid(req->data, req->len, false)) {
			error = EINVAL;
			goto out;
		}
		if (sc->sc_sta_tx_pending) {
			error = EBUSY;
			goto out;
		}
		break;
	case IEEE80211_STA_SCAN:
		if (req->cookie == 0 || (req->len & 1) != 0 || req->len > IEEE80211_STA_MAX_CHANNELS * 2) {
			error = EINVAL;
			goto out;
		}
		if ((ic->ic_flags & IEEE80211_F_SCAN) || sc->sc_sta_bgscan ||
		    sc->sc_sta_scan_draining) {
			error = EBUSY;
			goto out;
		}
		break;
	default:
		error = EOPNOTSUPP;
		goto out;
	}
	if (!bwfm_sta_ready(sc) || req->freq != ic->ic_bss->ni_chan->ic_freq ||
	    !IEEE80211_ADDR_EQ(req->bssid, ic->ic_bss->ni_bssid)) {
		error = ENOTCONN;
		goto out;
	}
	t = pool_cache_get(sc->sc_freetask, PR_NOWAIT);
	if (t == NULL) {
		error = ENOBUFS;
		goto out;
	}
	if (req->op == IEEE80211_STA_SCAN) {
		error = ieee80211_sta_scan_begin(ic, req, sc->sc_sta_generation);
		if (error != 0) {
			pool_cache_put(sc->sc_freetask, t);
			goto out;
		}
	} else {
		error = ieee80211_sta_action_begin(&ic->ic_sta_action, req);
		if (error != 0) {
			pool_cache_put(sc->sc_freetask, t);
			goto out;
		}
	}
	t->t_sc = sc;
	t->t_cmd = BWFM_TASK_STA_MGMT;
	t->t_sta = *req;
	if (req->op == IEEE80211_STA_TX) {
		sc->sc_sta_tx_pending = true;
		sc->sc_sta_tx = *req;
		if (++sc->sc_sta_packetid == 0)
			sc->sc_sta_packetid++;
		t->t_sta.flags = sc->sc_sta_packetid;
	} else {
		sc->sc_sta_bgscan = true;
		sc->sc_sta_scan_started = false;
		sc->sc_sta_scan_draining = false;
		t->t_sta.flags = ++sc->sc_sta_scan_generation;
		sc->sc_sta_scan = *req;
	}
	workqueue_enqueue(sc->sc_taskq, (struct work *)t, NULL);
out:
	splx(s);
	return error;
}

static void
bwfm_sta_mgmt_cb(struct bwfm_softc *sc, struct ieee80211req_sta_mgmt *req)
{
	struct ieee80211com *ic = &sc->sc_ic;
	uint8_t *af;
	size_t len;
	int error, s;

	s = splnet();
	if (req->op == IEEE80211_STA_TX) {
		if (!sc->sc_sta_tx_pending || req->flags != sc->sc_sta_packetid)
			goto out;
		if (!bwfm_sta_ready(sc) || req->generation != sc->sc_sta_generation ||
		    !IEEE80211_ADDR_EQ(req->bssid, ic->ic_bss->ni_bssid)) {
			bwfm_sta_tx_done(sc, ENOTCONN, false, false);
			goto out;
		}
		/* actframe v1: channel, dwell, BSSID, padding, DA, length, ID, body. */
		len = 28 + req->len;
		af = kmem_zalloc(len, KM_SLEEP);
		if (!sc->sc_sta_tx_pending || req->flags != sc->sc_sta_packetid ||
		    !bwfm_sta_ready(sc) || req->generation != sc->sc_sta_generation ||
		    !IEEE80211_ADDR_EQ(req->bssid, ic->ic_bss->ni_bssid)) {
			kmem_free(af, len);
			goto out;
		}
		le32enc(af, ieee80211_chan2ieee(ic, ic->ic_bss->ni_chan));
		le32enc(af + 4, 100);
		memcpy(af + 8, req->bssid, IEEE80211_ADDR_LEN);
		memcpy(af + 16, req->bssid, IEEE80211_ADDR_LEN);
		le16enc(af + 22, req->len);
		le32enc(af + 24, req->flags);
		memcpy(af + 28, req->data, req->len);
		error = bwfm_fwvar_var_set_data(sc, "actframe", af, len);
		kmem_free(af, len);
		if (error && req->flags == sc->sc_sta_packetid)
			bwfm_sta_tx_done(sc, error, false, false);
	} else if (sc->sc_sta_bgscan && req->flags == sc->sc_sta_scan_generation) {
		if (!bwfm_sta_ready(sc) || req->generation != sc->sc_sta_generation ||
		    !IEEE80211_ADDR_EQ(req->bssid, ic->ic_bss->ni_bssid)) {
			bwfm_sta_scan_done(sc, true);
			goto out;
		}
		/* Preserve ic_state, ic_bss and traffic while updating the scan cache. */
		error = bwfm_scan(sc, (const uint16_t *)req->data, req->len / 2);
		if (error && req->flags == sc->sc_sta_scan_generation) {
			bwfm_sta_scan_done(sc, true);
		}
	}
out:
	splx(s);
}

/* 802.11 code */
int
bwfm_scan(struct bwfm_softc *sc, const uint16_t *freqs, size_t nchannel)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct bwfm_escan_params *params;
	size_t params_size, i;
	int error, chan;
	uint32_t epoch = sc->sc_sta_generation, scan = sc->sc_sta_scan_generation;
	bool background = sc->sc_sta_bgscan;

	if (!background && bwfm_sta_scan_defer_legacy(sc))
		return 0;

	params_size = sizeof(*params) + sizeof(uint16_t) * ((nchannel + 1) & ~1);
	params = kmem_zalloc(params_size, KM_SLEEP);
	if (background && (!sc->sc_sta_bgscan || epoch != sc->sc_sta_generation ||
	    scan != sc->sc_sta_scan_generation || !bwfm_sta_ready(sc))) {
		kmem_free(params, params_size);
		return ECANCELED;
	}
	memset(params->scan_params.bssid, 0xff, sizeof(params->scan_params.bssid));
	params->scan_params.bss_type = 2;
	params->scan_params.nprobes = htole32(-1);
	params->scan_params.active_time = htole32(-1);
	params->scan_params.passive_time = htole32(-1);
	params->scan_params.home_time = htole32(-1);
	params->scan_params.channel_num = htole32(nchannel);
	for (i = 0; i < nchannel; i++) {
		chan = ieee80211_mhz2ieee(freqs[i], 0);
		if (chan <= 0 || chan > IEEE80211_CHAN_MAX ||
		    ic->ic_channels[chan].ic_freq != freqs[i] ||
		    !isset(ic->ic_chan_active, chan)) {
			kmem_free(params, params_size);
			return EINVAL;
		}
		params->scan_params.channel_list[i] = htole16(chan |
		    BWFM_CHANSPEC_D11AC_BW_20 | (freqs[i] > 4000 ?
		    BWFM_CHANSPEC_D11AC_BND_5G : BWFM_CHANSPEC_D11AC_BND_2G));
	}
	params->version = htole32(BWFM_ESCAN_REQ_VERSION);
	params->action = htole16(WL_ESCAN_ACTION_START);
	params->sync_id = htole16(++sc->sc_scan_id);
	error = bwfm_fwvar_cmd_set_int(sc, BWFM_C_SET_PASSIVE_SCAN, 1);
	if (!error && background && (!sc->sc_sta_bgscan ||
	    epoch != sc->sc_sta_generation || scan != sc->sc_sta_scan_generation ||
	    !bwfm_sta_ready(sc)))
		error = ECANCELED;
	if (!error) {
		if (background)
			sc->sc_sta_scan_started = true;
		error = bwfm_fwvar_var_set_data(sc, "escan", params, params_size);
	}
	kmem_free(params, params_size);
	return error ? EIO : 0;
}

static __inline int
bwfm_iswpaoui(const uint8_t *frm)
{
	return frm[1] > 3 && le32dec(frm+2) == ((WPA_OUI_TYPE<<24)|WPA_OUI);
}

/*
 * Derive wireless security settings from WPA/RSN IE.
 */
static uint32_t
bwfm_get_wsec(struct bwfm_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	uint8_t *wpa = ic->ic_opt_ie;

	KASSERT(ic->ic_opt_ie_len > 0);

	if (wpa[0] != IEEE80211_ELEMID_RSN) {
		if (ic->ic_opt_ie_len < 12)
			return BWFM_WSEC_NONE;

		/* non-RSN IE, expect that we are doing WPA1 */
		if ((ic->ic_flags & IEEE80211_F_WPA1) == 0)
			return BWFM_WSEC_NONE;

		/* Must contain WPA OUI */
		if (!bwfm_iswpaoui(wpa))
			return BWFM_WSEC_NONE;

		switch (le32dec(wpa + 8)) {
		case ((WPA_CSE_TKIP<<24)|WPA_OUI):
			return BWFM_WSEC_TKIP;
		case ((WPA_CSE_CCMP<<24)|WPA_OUI):
			return BWFM_WSEC_AES;
		default:
			return BWFM_WSEC_NONE;
		}
	} else {
		if (ic->ic_opt_ie_len < 14)
			return BWFM_WSEC_NONE;

		/* RSN IE, expect that we are doing WPA2 */
		if ((ic->ic_flags & IEEE80211_F_WPA2) == 0)
			return BWFM_WSEC_NONE;

		switch (le32dec(wpa + 10)) {
		case ((RSN_CSE_TKIP<<24)|RSN_OUI):
			return BWFM_WSEC_TKIP;
		case ((RSN_CSE_CCMP<<24)|RSN_OUI):
			return BWFM_WSEC_AES;
		default:
			return BWFM_WSEC_NONE;
		}
	}
}

/*
 * External SAE firmware ABI follows Raspberry Pi brcmfmac (ISC),
 * revision 43c132e8863c3bff3647033b6a7d2bf87b15501c, cfg80211.c and
 * fwil_types.h. See ember/boot/bwfm-sae.md for provenance and limits.
 */
static void
bwfm_sae_probe(struct bwfm_softc *sc)
{
	const char *caps = sc->sc_fwcaps;
	uint8_t mask[4 + BWFM_EVENT_MASK_LEN] = { 1, 0, 0,
	    BWFM_EVENT_MASK_LEN };
	uint32_t mfp = 0;

	if ((!bwfm_sae_cap_token(caps, "sae_ext") &&
	    !bwfm_sae_cap_token(caps, "extsae")) ||
	    bwfm_fwvar_var_get_int(sc, "mfp", &mfp) ||
	    bwfm_fwvar_var_get_data(sc, "event_msgs_ext", mask, sizeof(mask)))
		return;
	sc->sc_sae_caps = IEEE80211_SAE_CAP_EXTERNAL | IEEE80211_SAE_CAP_PMF;
	printf("%s: external SAE and firmware PMF available\n", DEVNAME(sc));
}

static int
bwfm_sae(struct ieee80211com *ic, const struct ieee80211req_sae *req)
{
	struct bwfm_softc *sc = ic->ic_ifp->if_softc;
	struct bwfm_wsec_key key;
	uint8_t status[60], *frame;
	size_t len;
	uint16_t index;
	int s, error = EINVAL;

	/* Preserve the driver state serialization after the sleeping copyin. */
	s = splnet();
	if (sc->sc_detaching) {
		error = ENXIO;
		goto out;
	}
	if (req->op == IEEE80211_SAE_CONFIGURE) {
		error = ieee80211_sae_configure_check(ic, sc->sc_sae_caps,
		    req->data[0] != 0);
		if (error != 0)
			goto out;
		sc->sc_sae_enabled = req->data[0] != 0;
		sc->sc_sae_generation = req->generation;
		memcpy(sc->sc_sae_bssid, req->bssid, 6);
		error = 0;
		goto out;
	}
	if (!sc->sc_sae_enabled || ic->ic_bss == NULL ||
	    req->generation != sc->sc_sae_generation ||
	    !IEEE80211_ADDR_EQ(req->bssid, sc->sc_sae_bssid) ||
	    !IEEE80211_ADDR_EQ(req->bssid, ic->ic_bss->ni_bssid)) {
		error = ESTALE;
		goto out;
	}
	switch (req->op) {
	case IEEE80211_SAE_AUTH_STATUS:
		if (req->len != 2 || ic->ic_state != IEEE80211_S_AUTH)
			break;
		memset(status, 0, sizeof(status));
		le16enc(status, le16dec(req->data) == 0 ? 4 : 3);
		memcpy(status + 2, req->bssid, 6);
		le32enc(status + 8, ic->ic_bss->ni_esslen);
		memcpy(status + 12, ic->ic_bss->ni_essid, ic->ic_bss->ni_esslen);
		error = bwfm_fwvar_var_set_data(sc, "auth_status", status,
		    sizeof(status)) ? EIO : 0;
		break;
	case IEEE80211_SAE_TX_FRAME:
		if (req->len < 30 || ic->ic_state != IEEE80211_S_AUTH ||
		    le16dec(req->data) != 0xb0 || le16dec(req->data + 24) != 3 ||
		    !IEEE80211_ADDR_EQ(req->data + 4, req->bssid) ||
		    !IEEE80211_ADDR_EQ(req->data + 10, ic->ic_myaddr) ||
		    !IEEE80211_ADDR_EQ(req->data + 16, req->bssid))
			break;
		/* brcmf_mf_params_le: two padding bytes precede the packet ID. */
		len = 32 + req->len - 24;
		frame = kmem_zalloc(len, KM_SLEEP);
		le32enc(frame + 4, 4000);
		le16enc(frame + 8, req->len - 24);
		le16enc(frame + 10, 0xb0);
		le16enc(frame + 12, ieee80211_chan2ieee(ic, ic->ic_bss->ni_chan));
		memcpy(frame + 14, req->bssid, 6);
		memcpy(frame + 20, req->bssid, 6);
		le32enc(frame + 28, ++sc->sc_sae_packet_id);
		memcpy(frame + 32, req->data + 24, req->len - 24);
		error = bwfm_fwvar_var_set_data(sc, "mgmt_frame", frame, len) ? EIO : 0;
		if (error == 0)
			sc->sc_sae_sent++;
		kmem_free(frame, len);
		break;
	case IEEE80211_SAE_SET_IGTK:
	case IEEE80211_SAE_DELETE_IGTK:
		if (req->len != (req->op == IEEE80211_SAE_SET_IGTK ? 24 : 2))
			break;
		index = le16dec(req->data);
		if (index != 4 && index != 5)
			break;
		memset(&key, 0, sizeof(key));
		key.index = htole32(index);
		key.flags = htole32(BWFM_WSEC_PRIMARY_KEY);
		if (req->op == IEEE80211_SAE_SET_IGTK) {
			key.len = htole32(16);
			key.algo = htole32(BWFM_CRYPTO_ALGO_AES_CCM);
			memcpy(key.data, req->data + 8, 16);
			key.rxiv.hi = htole32(le32dec(req->data + 4));
			key.rxiv.lo = htole16(le16dec(req->data + 2));
			key.iv_initialized = htole32(1);
		}
		error = bwfm_fwvar_var_set_data(sc, "wsec_key", &key,
		    sizeof(key)) ? EIO : 0;
		explicit_memset(&key, 0, sizeof(key));
		break;
	default:
		break;
	}
out:
	splx(s);
	return error;
}

static int
bwfm_sae_ioctl(struct bwfm_softc *sc, u_long cmd,
    struct ieee80211req *ireq)
{
	return ieee80211_ioctl_sae(&sc->sc_ic, cmd, ireq, sc->sc_sae_caps,
	    bwfm_sae);
}

static int
bwfm_set_mfp(struct bwfm_softc *sc, uint32_t mode)
{
	uint32_t current = 0;
	int error, up_error;

	error = bwfm_fwvar_var_get_int(sc, "mfp", &current);
	if (error == 0 && current == mode)
		return 0;
	error = bwfm_fwvar_var_set_int(sc, "mfp", mode);
	if (error == -5) { /* BCME_NOTDOWN: mode changes require the radio down. */
		if (bwfm_fwvar_cmd_set_int(sc, BWFM_C_DOWN, 1))
			return EIO;
		error = bwfm_fwvar_var_set_int(sc, "mfp", mode);
		up_error = bwfm_fwvar_cmd_set_int(sc, BWFM_C_UP, 1);
		if (up_error)
			return EIO;
	}
	if (error || bwfm_fwvar_var_get_int(sc, "mfp", &current) || current != mode)
		return EIO;
	return 0;
}

static int
bwfm_sae_connect(struct bwfm_softc *sc)
{
	static const struct {
		const char *name;
		uint32_t value;
	} settings[] = {
		{ "sup_wpa", 0 },
		{ "auth", BWFM_AUTH_SAE },
		{ "wsec", BWFM_WSEC_AES },
		{ "wpa_auth", BWFM_WPA_AUTH_SAE }
	};
	struct ieee80211com *ic = &sc->sc_ic;
	size_t i;
	int error;

	if (!ieee80211_sae_rsn_valid(ic->ic_opt_ie, ic->ic_opt_ie_len) ||
	    !IEEE80211_ADDR_EQ(sc->sc_sae_bssid, ic->ic_bss->ni_bssid)) {
		printf("%s: SAE requires CCMP, required PMF and the selected peer\n",
		    DEVNAME(sc));
		return EINVAL;
	}
	error = bwfm_fwvar_var_set_data(sc, "wpaie", ic->ic_opt_ie, ic->ic_opt_ie_len);
	if (error) {
		printf("%s: SAE wpaie failed: %d\n", DEVNAME(sc), error);
		return EIO;
	}
	for (i = 0; i < __arraycount(settings); i++) {
		error = bwfm_fwvar_var_set_int(sc, settings[i].name, settings[i].value);
		/* Firmware without a supplicant cannot offload the host handshake. */
		if (i == 0 && error == -23) /* BCME_UNSUPPORTED */
			continue;
		if (error) {
			printf("%s: SAE %s failed: %d\n", DEVNAME(sc), settings[i].name, error);
			return EIO;
		}
	}
	/* Changing wsec clears MFP, so establish and verify PMF last. */
	if (bwfm_set_mfp(sc, BWFM_MFP_REQUIRED)) {
		printf("%s: SAE required PMF setup failed\n", DEVNAME(sc));
		return EIO;
	}
	return 0;
}

static void
bwfm_sae_event(struct bwfm_softc *sc, const struct bwfm_event *event, size_t len)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211req_sae *req;
	const uint8_t *data = (const void *)(event + 1);
	uint32_t type = ntohl(event->msg.event_type);
	size_t size;

	if (type == BWFM_E_EXT_AUTH_REQ)
		sc->sc_sae_requests++;
	else
		sc->sc_sae_received++;
	sc->sc_sae_dropped++;
	if (!sc->sc_sae_enabled || ic->ic_state != IEEE80211_S_AUTH ||
	    len < sizeof(*event) || ntohl(event->msg.datalen) > len - sizeof(*event))
		return;
	size = ntohl(event->msg.datalen);
	req = kmem_zalloc(sizeof(*req), KM_SLEEP);
	req->version = IEEE80211_SAE_VERSION;
	req->generation = sc->sc_sae_generation;
	memcpy(req->bssid, sc->sc_sae_bssid, 6);
	if (type == BWFM_E_EXT_AUTH_REQ) {
		if (size >= 2)
			sc->sc_sae_last_flags = le16dec(data);
		if (!bwfm_sae_request_valid(data, size, req->bssid,
		    ic->ic_bss->ni_essid, ic->ic_bss->ni_esslen))
			goto out;
		req->op = IEEE80211_SAE_START;
		req->len = le32dec(data + 8);
		memcpy(req->data, data + 12, req->len);
	} else {
		/* Firmware supplies a 16-byte RX prefix followed by a MAC frame. */
		if (size < 16 + 30 || size - 16 > sizeof(req->data) ||
		    !IEEE80211_ADDR_EQ(&event->msg.addr, req->bssid))
			goto out;
		req->op = IEEE80211_SAE_RX_FRAME;
		req->len = size - 16;
		memcpy(req->data, data + 16, req->len);
		le16enc(req->data, 0xb0);
		memcpy(req->data + 4, ic->ic_myaddr, 6);
		memcpy(req->data + 10, req->bssid, 6);
		memcpy(req->data + 16, req->bssid, 6);
		if (le16dec(req->data + 24) != 3)
			goto out;
	}
	sc->sc_sae_dropped--;
	rt_ieee80211msg(ic->ic_ifp, RTM_IEEE80211_SAE, req,
	    offsetof(struct ieee80211req_sae, data) + req->len);
out:
	kmem_free(req, sizeof(*req));
}

int
bwfm_connect(struct bwfm_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_node *ni = ic->ic_bss;
	struct bwfm_ext_join_params *params;
	size_t params_size = sizeof(*params);
	uint16_t chanspec = 0;

	if (!sc->sc_sae_enabled && sc->sc_sae_caps != 0 &&
	    bwfm_set_mfp(sc, BWFM_MFP_NONE)) {
		printf("%s: could not reset PMF for legacy association\n", DEVNAME(sc));
		ieee80211_new_state(ic, IEEE80211_S_SCAN, -1);
		return EIO;
	}
	if (sc->sc_sae_enabled) {
		if (bwfm_sae_connect(sc) != 0) {
			printf("%s: external SAE security setup failed\n", DEVNAME(sc));
			sc->sc_sae_enabled = false;
			ieee80211_new_state(ic, IEEE80211_S_SCAN, -1);
			return EIO;
		}
	} else if (ic->ic_flags & IEEE80211_F_WPA) {
		uint32_t wsec = 0;
		uint32_t wpa = 0;

		if (ic->ic_opt_ie_len)
			bwfm_fwvar_var_set_data(sc, "wpaie", ic->ic_opt_ie, ic->ic_opt_ie_len);

		if (ic->ic_flags & IEEE80211_F_WPA1)
			wpa |= BWFM_WPA_AUTH_WPA_PSK;
		if (ic->ic_flags & IEEE80211_F_WPA2)
			wpa |= BWFM_WPA_AUTH_WPA2_PSK;

		wsec |= bwfm_get_wsec(sc);

		DPRINTF(("%s: WPA enabled, ic_flags = 0x%x, wpa 0x%x, wsec 0x%x\n",
		    DEVNAME(sc), ic->ic_flags, wpa, wsec));

		bwfm_fwvar_var_set_int(sc, "wpa_auth", wpa);
		bwfm_fwvar_var_set_int(sc, "wsec", wsec);
	} else {
		bwfm_fwvar_var_set_int(sc, "wpa_auth", BWFM_WPA_AUTH_DISABLED);
		bwfm_fwvar_var_set_int(sc, "wsec", BWFM_WSEC_NONE);
	}

	if (!sc->sc_sae_enabled) {
		bwfm_fwvar_var_set_int(sc, "auth", BWFM_AUTH_OPEN);
		if (sc->sc_sae_caps == 0)
			bwfm_fwvar_var_set_int(sc, "mfp", BWFM_MFP_NONE);
	}

	if (sc->sc_sta_enabled && bwfm_sta_security(sc) &&
	    ieee80211_sta_btm_requested(ic->ic_opt_ie, ic->ic_opt_ie_len)) {
		if (bwfm_fwvar_var_set_int(sc, "wnm_bsstrans_resp", 3) ||
		    bwfm_sta_wnm(sc, true))
			return EIO;
	}
	if (sc->sc_sta_enabled && ni->ni_chan != IEEE80211_CHAN_ANYC &&
	    ni->ni_chan->ic_freq != 0) {
		chanspec = ieee80211_chan2ieee(ic, ni->ni_chan) |
		    BWFM_CHANSPEC_D11AC_BW_20 | (ni->ni_chan->ic_freq > 4000 ?
		    BWFM_CHANSPEC_D11AC_BND_5G : BWFM_CHANSPEC_D11AC_BND_2G);
		params_size += sizeof(uint16_t);
	}
	if (ni->ni_esslen && ni->ni_esslen <= BWFM_MAX_SSID_LEN) {
		params = kmem_zalloc(params_size, KM_SLEEP);
		memcpy(params->ssid.ssid, ni->ni_essid, ni->ni_esslen);
		params->ssid.len = htole32(ni->ni_esslen);
		memcpy(params->assoc.bssid, ni->ni_bssid, sizeof(params->assoc.bssid));
		params->scan.scan_type = -1;
		params->scan.nprobes = htole32(-1);
		params->scan.active_time = htole32(-1);
		params->scan.passive_time = htole32(-1);
		params->scan.home_time = htole32(-1);
		if (chanspec != 0) {
			params->assoc.chanspec_num = htole32(1);
			params->assoc.chanspec_list[0] = htole16(chanspec);
		}
		if (bwfm_fwvar_var_set_data(sc, "join", params, params_size)) {
			struct bwfm_join_params join;
			memset(&join, 0, sizeof(join));
			memcpy(join.ssid.ssid, ni->ni_essid, ni->ni_esslen);
			join.ssid.len = htole32(ni->ni_esslen);
			memcpy(join.assoc.bssid, ni->ni_bssid, sizeof(join.assoc.bssid));
			bwfm_fwvar_cmd_set_data(sc, BWFM_C_SET_SSID, &join,
			    sizeof(join));
		}
		kmem_free(params, params_size);
	}
	return 0;
}

void
bwfm_get_sta_info(struct bwfm_softc *sc, struct ifmediareq *ifmr)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_node *ni = ic->ic_bss;
	struct bwfm_sta_info sta;
	uint32_t flags, txrate;
	int8_t rssi;

	memset(&sta, 0, sizeof(sta));
	memcpy(&sta, ni->ni_macaddr, sizeof(ni->ni_macaddr));

	if (bwfm_fwvar_var_get_data(sc, "sta_info", &sta, sizeof(sta)))
		return;

	if (!IEEE80211_ADDR_EQ(ni->ni_macaddr, sta.ea))
		return;

	if (le16toh(sta.ver) < 3)
		return;

	flags = le32toh(sta.flags);
	if ((flags & BWFM_STA_SCBSTATS) == 0)
		return;

	if (le16toh(sta.ver) >= 4) {
		rssi = 0;
		for (int i = 0; i < BWFM_ANT_MAX; i++) {
			if (sta.rssi[i] >= 0) {
				continue;
			}
			if (rssi == 0 || sta.rssi[i] > rssi) {
				rssi = sta.rssi[i];
			}
		}
		if (rssi) {
			ni->ni_rssi = rssi;
		}
	}

	txrate = le32toh(sta.tx_rate);
	if (txrate == 0xffffffff)
		return;

	if ((flags & BWFM_STA_VHT_CAP) != 0) {
		ifmr->ifm_active &= ~IFM_TMASK;
		ifmr->ifm_active |= IFM_IEEE80211_VHT;
		ifmr->ifm_active &= ~IFM_MMASK;
		ifmr->ifm_active |= IFM_IEEE80211_11AC;
	} else if ((flags & BWFM_STA_N_CAP) != 0) {
		ifmr->ifm_active &= ~IFM_TMASK;
		ifmr->ifm_active |= IFM_IEEE80211_MCS;
		ifmr->ifm_active &= ~IFM_MMASK;
		if (IEEE80211_IS_CHAN_2GHZ(ic->ic_curchan))
			ifmr->ifm_active |= IFM_IEEE80211_11NG;
		else
			ifmr->ifm_active |= IFM_IEEE80211_11NA;
	}
}

void
bwfm_rx(struct bwfm_softc *sc, struct mbuf *m)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ifnet *ifp = ic->ic_ifp;
	struct bwfm_event *e = mtod(m, struct bwfm_event *);

	if (sc->sc_detaching) {
		m_freem(m);
		return;
	}
	if (m->m_len >= sizeof(e->ehdr) + sizeof(e->hdr) &&
	    ntohs(e->ehdr.ether_type) == BWFM_ETHERTYPE_LINK_CTL &&
	    memcmp(BWFM_BRCM_OUI, e->hdr.oui, sizeof(e->hdr.oui)) == 0 &&
	    ntohs(e->hdr.usr_subtype) == BWFM_BRCM_SUBTYPE_EVENT) {
		bwfm_rx_event(sc, m);
		// m_freem(m);
		return;
	}

	m_set_rcvif(m, ifp);
	if_percpuq_enqueue(ifp->if_percpuq, m);
}

void
bwfm_rx_event(struct bwfm_softc *sc, struct mbuf *m)
{
	struct bwfm_task *t;

	if (sc->sc_detaching) {
		m_freem(m);
		return;
	}
	t = pool_cache_get(sc->sc_freetask, PR_NOWAIT);
	if (t == NULL) {
		m_freem(m);
		printf("%s: no free tasks\n", DEVNAME(sc));
		return;
	}

	t->t_sc = sc;
	t->t_cmd = BWFM_TASK_RX_EVENT;
	t->t_generation = sc->sc_sta_generation;
	t->t_mbuf = m;
	workqueue_enqueue(sc->sc_taskq, (struct work*)t, NULL);
}

void
bwfm_rx_event_cb(struct bwfm_softc *sc, struct mbuf *m, uint32_t generation)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct bwfm_event *e = mtod(m, void *);
	size_t len = m->m_len;
	int s;

	if (len < sizeof(*e) || ntohl(e->msg.datalen) > len - sizeof(*e)) {
		m_freem(m);
		return;
	}

	len = sizeof(*e) + ntohl(e->msg.datalen);

	DPRINTF(("%s: event %p len %lu datalen %u code %u status %u"
	    " reason %u\n", __func__, e, len, ntohl(e->msg.datalen),
	    ntohl(e->msg.event_type), ntohl(e->msg.status),
	    ntohl(e->msg.reason)));

	if (ntohl(e->msg.event_type) >= BWFM_E_LAST) {
		m_freem(m);
		return;
	}

	switch (ntohl(e->msg.event_type)) {
	case BWFM_E_EXT_AUTH_REQ:
	case BWFM_E_EXT_AUTH_FRAME_RX:
		bwfm_sae_event(sc, e, len);
		break;
	case BWFM_E_ACTION_FRAME_RX: {
		const uint8_t *body = (const void *)&e[1];
		size_t n = len - sizeof(*e);
		struct ieee80211req_sta_mgmt *ev;

		/* RX metadata is 16 bytes in network order, followed by the body. */
		if (!bwfm_sta_ready(sc) || generation != sc->sc_sta_generation || n < 19 || n > 16 + IEEE80211_STA_MAX_BODY ||
		    be16dec(body) != 1 || !bwfm_sta_action_valid(body + 16, n - 16, true) ||
		    bwfm_scan_channel(0, be16dec(body + 2), sc->sc_io_type) !=
		    ieee80211_chan2ieee(ic, ic->ic_bss->ni_chan) ||
		    !IEEE80211_ADDR_EQ(&e->msg.addr, ic->ic_bss->ni_bssid))
			break;
		sc->sc_sta_rx++;
		ev = kmem_zalloc(sizeof(*ev), KM_SLEEP);
		if (!bwfm_sta_ready(sc) || generation != sc->sc_sta_generation ||
		    !IEEE80211_ADDR_EQ(&e->msg.addr, ic->ic_bss->ni_bssid)) {
			kmem_free(ev, sizeof(*ev));
			break;
		}
		ev->version = IEEE80211_STA_VERSION;
		ev->generation = sc->sc_sta_generation;
		ev->freq = ic->ic_bss->ni_chan->ic_freq;
		ev->len = n - 16;
		IEEE80211_ADDR_COPY(ev->bssid, ic->ic_bss->ni_bssid);
		memcpy(ev->data, body + 16, ev->len);
		rt_ieee80211msg(&sc->sc_if, RTM_IEEE80211_STA_RX, ev,
		    offsetof(struct ieee80211req_sta_mgmt, data) + ev->len);
		kmem_free(ev, sizeof(*ev));
		break;
	}
	case BWFM_E_ACTION_FRAME_COMPLETE:
		/* Firmware echoes the little-endian packet ID, not the user cookie. */
		if (len - sizeof(*e) >= 4 &&
		    bwfm_sta_tx_event_match(sc, le32dec(&e[1]))) {
			int tx_error;
			bool ack_known, ack;

			bwfm_sta_tx_status(ntohl(e->msg.status), &tx_error,
			    &ack_known, &ack);
			bwfm_sta_tx_done(sc, tx_error, ack_known, ack);
		}
		break;
	case BWFM_E_ESCAN_RESULT: {
		struct bwfm_escan_results *res = (void *)&e[1];
		const uint8_t *pos;
		size_t remaining, blen;
		int i;

		if (len - sizeof(*e) < sizeof(*res) ||
		    le16toh(res->sync_id) != sc->sc_scan_id)
			break;
		if (ntohl(e->msg.status) != BWFM_E_STATUS_PARTIAL) {
			s = splnet();
			if (sc->sc_sta_bgscan || sc->sc_sta_scan_draining) {
				bwfm_sta_scan_done(sc, ntohl(e->msg.status) != BWFM_E_STATUS_SUCCESS);
			} else if (ic->ic_opmode != IEEE80211_M_MONITOR &&
			    ic->ic_state == IEEE80211_S_SCAN) {
				ieee80211_end_scan(ic);
				if (sc->sc_link_up) {
					ic->ic_state = IEEE80211_S_RUN;
				}
			}
			splx(s);
			break;
		}
		if (sc->sc_sta_scan_draining)
			break;
		remaining = le32toh(res->buflen);
		if (remaining < sizeof(*res) || remaining > len - sizeof(*e))
			break;
		remaining -= sizeof(*res);
		pos = (const void *)res->bss_info;
		for (i = 0; i < le16toh(res->bss_count); i++) {
			if (remaining < sizeof(struct bwfm_bss_info))
				break;
			blen = le32dec(pos + offsetof(struct bwfm_bss_info, length));
			if (blen < sizeof(struct bwfm_bss_info) || blen > remaining)
				break;
			if (blen <= sizeof(sc->sc_bss_buf)) {
				memcpy(&sc->sc_bss_buf, pos, blen);
				bwfm_scan_node(sc, &sc->sc_bss_buf.bss_info, blen);
			}
			pos += blen;
			remaining -= blen;
		}
		break;
	}

	case BWFM_E_SET_SSID:
		/*
		 * Only a join net80211 asked for may complete.  A late event
		 * after a reset (wpa_supplicant switching networks) would
		 * take a BSS node without rates into RUN, and net80211
		 * asserts a valid transmit rate there.  OpenBSD checks the
		 * state the same way.
		 */
		if (ntohl(e->msg.status) == BWFM_E_STATUS_SUCCESS) {
			if (ic->ic_state == IEEE80211_S_AUTH ||
			    ic->ic_state == IEEE80211_S_ASSOC)
				ieee80211_new_state(ic, IEEE80211_S_RUN, -1);
		} else {
			ieee80211_new_state(ic, IEEE80211_S_SCAN, -1);
		}
		break;

	case BWFM_E_ASSOC:
		if (ntohl(e->msg.status) == BWFM_E_STATUS_SUCCESS) {
			if (ic->ic_state == IEEE80211_S_AUTH)
				ieee80211_new_state(ic, IEEE80211_S_ASSOC, -1);
		} else if (ntohl(e->msg.status) != BWFM_E_STATUS_UNSOLICITED) {
			ieee80211_new_state(ic, IEEE80211_S_SCAN, -1);
		}
		break;

	case BWFM_E_LINK:
		/* The flags, not the reason code, describe link direction. */
		if (ntohs(e->msg.flags) & BWFM_EVENT_MSG_LINK)
			break;
		/* FALLTHROUGH */
	case BWFM_E_DEAUTH:
	case BWFM_E_DEAUTH_IND:
	case BWFM_E_DISASSOC:
	case BWFM_E_DISASSOC_IND:
		sc->sc_link_events++;
		sc->sc_link_event = ntohl(e->msg.event_type);
		sc->sc_link_reason = ntohl(e->msg.reason);
		sc->sc_link_flags = ntohs(e->msg.flags);
		if (ic->ic_opmode != IEEE80211_M_STA ||
		    ic->ic_state <= IEEE80211_S_SCAN || ic->ic_bss == NULL)
			break;
		/* Ignore a previous peer even after the new join reaches RUN. */
		if (!IEEE80211_ADDR_EQ(&e->msg.addr, ic->ic_bss->ni_bssid))
			break;

		/* Firmware already disconnected; let the host scan and rejoin. */
		ieee80211_new_state(ic, IEEE80211_S_SCAN, -1);
		break;

	case BWFM_E_AUTH:
		if (ntohl(e->msg.status) != BWFM_E_STATUS_SUCCESS &&
		    ic->ic_state >= IEEE80211_S_AUTH) {
			ieee80211_new_state(ic, IEEE80211_S_SCAN, -1);
		}
		break;

	default:
		break;
	}

	m_freem(m);
}

void
bwfm_scan_node(struct bwfm_softc *sc, struct bwfm_bss_info *bss, size_t len)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_frame wh;
	struct ieee80211_scanparams scan;
	struct ieee80211_beacon_ies ies;
	uint8_t rates[sizeof(bss->rates) + 2];
	uint8_t ssid[sizeof(bss->ssid) + 2];
	const uint8_t *sfrm, *efrm;
	uint64_t tsf;

	if (len < sizeof(*bss) || bss->ssid_len > sizeof(bss->ssid) ||
	    le32toh(bss->nrates) > sizeof(bss->rates) ||
	    le16toh(bss->ie_offset) < sizeof(*bss) ||
	    le16toh(bss->ie_offset) > len ||
	    le32toh(bss->ie_length) > len - le16toh(bss->ie_offset))
		return;
	tsf = 0;
	sfrm = ((uint8_t *)bss) + le16toh(bss->ie_offset);
	efrm = sfrm + le32toh(bss->ie_length);

	/* Fake a wireless header with the scan result's BSSID */
	memset(&wh, 0, sizeof(wh));
	IEEE80211_ADDR_COPY(wh.i_addr2, bss->bssid);
	IEEE80211_ADDR_COPY(wh.i_addr3, bss->bssid);

	if (efrm - sfrm < 12) {
		ic->ic_stats.is_rx_elem_toosmall++;
		return;
	}

	rates[0] = 0;
	rates[1] = le32toh(bss->nrates);
	memcpy(&rates[2], bss->rates, sizeof(bss->rates));

	ssid[0] = 0;
	ssid[1] = bss->ssid_len;
	memcpy(&ssid[2], bss->ssid, sizeof(bss->ssid));

	/* Build scan result */
	memset(&scan, 0, sizeof(scan));
	scan.sp_tstamp  = (uint8_t *)&tsf;
	scan.sp_bintval = le16toh(bss->beacon_period);
	scan.sp_capinfo = le16toh(bss->capability);
	scan.sp_bchan   = bwfm_scan_channel(bss->ctl_ch,
	    le16toh(bss->chanspec), sc->sc_io_type);
	scan.sp_chan    = scan.sp_bchan;
	scan.sp_rates   = rates;
	scan.sp_ssid    = ssid;
/* Keep the historical quality byte; export dBm with a separate marker. */
if ((int16_t)le16toh(bss->rssi) >= -128 &&
    (int16_t)le16toh(bss->rssi) < 0) {
	scan.sp_rssi_dbm = (int16_t)le16toh(bss->rssi);
	scan.sp_rssi_dbm_valid = true;
}


	if (ieee80211_beacon_ies_parse(&ies, sfrm, efrm - sfrm) != 0) {
		ic->ic_stats.is_rx_elem_toosmall++;
		return;
	}
	scan.sp_country = __UNCONST(ies.country);
	scan.sp_tim = __UNCONST(ies.tim);
	scan.sp_xrates = __UNCONST(ies.xrates);
	scan.sp_wpa = __UNCONST(ies.security);
	scan.sp_rrm = __UNCONST(ies.rrm);
	scan.sp_extcap = __UNCONST(ies.extcap_bounded);
	scan.sp_mdie = ies.mdie;
	scan.sp_rsnx = __UNCONST(ies.rsnx);
	scan.sp_erp = ies.erp != NULL ? ies.erp[2] : 0;
	scan.sp_phy_ies = ies.phy;
	/* This firmware adapter stores offsets from its IE window. */
	scan.sp_timoff = ies.timoff;
	ic->ic_stats.is_rx_elem_toobig += ies.bad_erp;
	if (ic->ic_phytype == IEEE80211_T_FH && ies.fh != NULL) {
		scan.sp_fhdwell = le16dec(ies.fh + 2);
		scan.sp_chan = IEEE80211_FH_CHAN(ies.fh[4], ies.fh[5]);
		scan.sp_fhindex = ies.fh[6];
	} else if (ic->ic_phytype != IEEE80211_T_FH && ies.ds != NULL)
		scan.sp_chan = ies.ds[2];

	if (scan.sp_chan == 0 ||
#if IEEE80211_CHAN_MAX < 255
	    scan.sp_chan >= __arraycount(ic->ic_channels) ||
#endif
	    ic->ic_channels[scan.sp_chan].ic_freq == 0) {
		ic->ic_stats.is_rx_badchan++;
		return;
	}

	if (ic->ic_flags & IEEE80211_F_SCAN)
		ieee80211_add_scan(ic, &scan, &wh, IEEE80211_FC0_SUBTYPE_BEACON,
		    bwfm_scan_rssi((int16_t)le16toh(bss->rssi)), 0);
}
