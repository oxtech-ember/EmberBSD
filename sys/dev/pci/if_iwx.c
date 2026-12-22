/*	$OpenBSD: if_iwx.c,v 1.230 2026/09/19 19:36:42 stsp Exp $	*/

/*
 * Copyright (c) 2014, 2016 genua gmbh <info@genua.de>
 *   Author: Stefan Sperling <stsp@openbsd.org>
 * Copyright (c) 2014 Fixup Software Ltd.
 * Copyright (c) 2017, 2019, 2020 Stefan Sperling <stsp@openbsd.org>
 *
 * Permission to use, copy, modify, and distribute this software for any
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

/*-
 * Based on BSD-licensed source modules in the Linux iwlwifi driver,
 * which were used as the reference documentation for this implementation.
 *
 ******************************************************************************
 *
 * This file is provided under a dual BSD/GPLv2 license.  When using or
 * redistributing this file, you may do so under either license.
 *
 * GPL LICENSE SUMMARY
 *
 * Copyright(c) 2017 Intel Deutschland GmbH
 * Copyright(c) 2018 - 2019 Intel Corporation
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of version 2 of the GNU General Public License as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * BSD LICENSE
 *
 * Copyright(c) 2017 Intel Deutschland GmbH
 * Copyright(c) 2018 - 2019 Intel Corporation
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 *  * Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 *  * Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in
 *    the documentation and/or other materials provided with the
 *    distribution.
 *  * Neither the name Intel Corporation nor the names of its
 *    contributors may be used to endorse or promote products derived
 *    from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 *****************************************************************************
 */

/*-
 * Copyright (c) 2007-2010 Damien Bergamini <damien.bergamini@free.fr>
 *
 * Permission to use, copy, modify, and distribute this software for any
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

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#define NBPFILTER 0

#include <sys/param.h>
#include <sys/conf.h>
#include <sys/kernel.h>
#include <sys/kmem.h>
#include <sys/malloc.h>
#include <sys/mbuf.h>
#include <sys/module.h>
#include <sys/mutex.h>
#include <sys/proc.h>
#include <sys/socket.h>
#include <sys/sockio.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/endian.h>
#include <sys/cpu.h>
#include <sys/bus.h>
#include <sys/intr.h>
#include <sys/kauth.h>

#include <dev/pci/pcireg.h>
#include <dev/pci/pcivar.h>
#include <dev/pci/pcidevs.h>

#include <net/bpf.h>
#include <net/if.h>
#include <net/if_dl.h>
#include <net/if_media.h>
#include <net/if_ether.h>

#include <netinet/in.h>

#include <net80211/ieee80211_var.h>
#include <net80211/ieee80211_radiotap.h>
#include <net80211/ieee80211_sae.h>
#include <net80211/ieee80211_beacon_ies.h>

#include <dev/pci/if_iwx_compat.h>

#define IC2IFP(_ic_) ((_ic_)->ic_ifp)

#define le16_to_cpup(_a_) (le16toh(*(const uint16_t *)(_a_)))
#define le32_to_cpup(_a_) (le32toh(*(const uint32_t *)(_a_)))

#ifdef IWX_DEBUG
#define DPRINTF(x)	do { if (iwx_debug > 0) printf x; } while (0)
#define DPRINTFN(n, x)	do { if (iwx_debug >= (n)) printf x; } while (0)
int iwx_debug = 1;
#else
#define DPRINTF(x)	do { ; } while (0)
#define DPRINTFN(n, x)	do { ; } while (0)
#endif

#include <dev/pci/if_iwxreg.h>
#define IWX_HT_ASSOC_MAX	512	/* largest (re)association body handled */
#define IWX_HT_FC0_SUBTYPE_ACTION 0xd0	/* not in the legacy net80211 */
#include <dev/pci/if_iwx_ht.h>
#include <dev/pci/if_iwxvar.h>

/* if_iwx_ht.h mirrors these firmware and net80211 values. */
CTASSERT(IWX_HT_MCC_SOURCE_WIFI == IWX_MCC_SOURCE_WIFI);
CTASSERT(IWX_HT_POS_1_BELOW == IWX_PHY_VHT_CTRL_POS_1_BELOW);
CTASSERT(IWX_HT_POS_2_BELOW == IWX_PHY_VHT_CTRL_POS_2_BELOW);
CTASSERT(IWX_HT_POS_1_ABOVE == IWX_PHY_VHT_CTRL_POS_1_ABOVE);
CTASSERT(IWX_HT_POS_2_ABOVE == IWX_PHY_VHT_CTRL_POS_2_ABOVE);
CTASSERT(IWX_HT_POS_3_BELOW == IWX_PHY_VHT_CTRL_POS_3_BELOW);
CTASSERT(IWX_HT_POS_4_BELOW == IWX_PHY_VHT_CTRL_POS_4_BELOW);
CTASSERT(IWX_HT_POS_3_ABOVE == IWX_PHY_VHT_CTRL_POS_3_ABOVE);
CTASSERT(IWX_HT_POS_4_ABOVE == IWX_PHY_VHT_CTRL_POS_4_ABOVE);
CTASSERT(IWX_HT_WIDTH_20 == IWX_PHY_VHT_CHANNEL_MODE20);
CTASSERT(IWX_HT_WIDTH_40 == IWX_PHY_VHT_CHANNEL_MODE40);
CTASSERT(IWX_HT_WIDTH_80 == IWX_PHY_VHT_CHANNEL_MODE80);
CTASSERT(IWX_HT_WIDTH_160 == IWX_PHY_VHT_CHANNEL_MODE160);
CTASSERT(IWX_HT_WIDTH_20 == IWX_TLC_MNG_CH_WIDTH_20MHZ);
CTASSERT(IWX_HT_WIDTH_40 == IWX_TLC_MNG_CH_WIDTH_40MHZ);
CTASSERT(IWX_HT_WIDTH_80 == IWX_TLC_MNG_CH_WIDTH_80MHZ);
CTASSERT(IWX_HT_WIDTH_160 == IWX_TLC_MNG_CH_WIDTH_160MHZ);
CTASSERT(IWX_HT_TLC_MODE_NON_HT == IWX_TLC_MNG_MODE_NON_HT);
CTASSERT(IWX_HT_TLC_MODE_HT == IWX_TLC_MNG_MODE_HT);
CTASSERT(IWX_HT_TLC_MODE_VHT == IWX_TLC_MNG_MODE_VHT);
CTASSERT(IWX_HT_TLC_MODE_HE == IWX_TLC_MNG_MODE_HE);
CTASSERT(IWX_HT_TLC_MODE_EHT == IWX_TLC_MNG_MODE_EHT);
CTASSERT(IWX_HT_TLC_EHT_EXTRA_LTF == IWX_TLC_MNG_CFG_FLAGS_EHT_EXTRA_LTF_MSK);
CTASSERT(IWX_HT_TLC_STBC == IWX_TLC_MNG_CFG_FLAGS_STBC_MSK);
CTASSERT(IWX_HT_TLC_LDPC == IWX_TLC_MNG_CFG_FLAGS_LDPC_MSK);
CTASSERT(IWX_HT_TLC_HE_DCM_NSS_1 == IWX_TLC_MNG_CFG_FLAGS_HE_DCM_NSS_1_MSK);
CTASSERT(sizeof(((struct iwx_he_pkt_ext_v2 *)0)->pkt_ext_qam_th) ==
    2 * 5 * 2);
CTASSERT(IWX_HT_IFM_TMASK == IFM_TMASK);
CTASSERT(IWX_HT_IFM_MMASK == IFM_MMASK);
CTASSERT(IWX_HT_IFM_MCS == IFM_IEEE80211_MCS);
CTASSERT(IWX_HT_IFM_VHT == IFM_IEEE80211_VHT);
CTASSERT(IWX_HT_IFM_11NA == IFM_IEEE80211_11NA);
CTASSERT(IWX_HT_IFM_11NG == IFM_IEEE80211_11NG);
CTASSERT(IWX_HT_IFM_11AC == IFM_IEEE80211_11AC);
CTASSERT(IWX_HT_TLC_STBC == IWX_TLC_MNG_CFG_FLAGS_STBC_MSK);
CTASSERT(IWX_HT_TLC_LDPC == IWX_TLC_MNG_CFG_FLAGS_LDPC_MSK);
CTASSERT(IWX_HT_SCO_ABOVE == IEEE80211_HTOP0_SCO_SCA);
CTASSERT(IWX_HT_SCO_BELOW == IEEE80211_HTOP0_SCO_SCB);
CTASSERT(IWX_HT_EID_HTCAP == IEEE80211_ELEMID_HTCAP);
CTASSERT(IWX_HT_EID_HTOP == IEEE80211_ELEMID_HTINFO);
CTASSERT(IWX_HT_MIN_DBM == IWX_MIN_DBM);

/*
 * Operating mode, IWX_HT_MODE_*.  0: legacy rates only; 1: HT (802.11n);
 * 2: HT and VHT (802.11ac) up to 80 MHz; 3: the same up to 160 MHz;
 * 4: with HE (802.11ax) up to 80 MHz; 5: HE up to 160 MHz; 6: with EHT
 * (802.11be) up to 80 MHz; 7: EHT up to 160 MHz.  6 and 7 have not yet
 * run on hardware.
 * Set by the module property "ht" (modload -i ht=N) and, at run time, by
 * sysctl hw.iwx.ht.  A device takes the value over when it builds an
 * association request, so a change waits for the next association.
 */
static int iwx_ht_mode = IWX_HT_MODE_VHT80;
/*
 * The module was loaded with ht=0: devices attach without QoS, which
 * every other mode needs, so the mode stays 0.  Mode 0 chosen later by
 * sysctl keeps QoS and only stops offering HT.
 */
static int iwx_ht_noqos;
/*
 * Who encrypts pairwise TX under native SAE.  0: common software CCMP on
 * the non-QoS path; 1: the firmware, on the non-QoS path; 2: the firmware,
 * with QoS and TX aggregation.  1 and 2 have not yet run on hardware; 2
 * needs an air capture that shows protected Block Ack actions.
 * Set at run time by sysctl hw.iwx.sae_tx.  A device takes the value over
 * when the interface starts.
 */
static int iwx_sae_tx_mode;
static struct sysctllog *iwx_sysctllog;

const uint8_t iwx_nvm_channels_8000[] = {
	/* 2.4 GHz */
	1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
	/* 5 GHz */
	36, 40, 44, 48, 52, 56, 60, 64, 68, 72, 76, 80, 84, 88, 92,
	96, 100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144,
	149, 153, 157, 161, 165, 169, 173, 177, 181
};

static const uint8_t iwx_nvm_channels_uhb[] = {
	/* 2.4 GHz */
	1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
	/* 5 GHz */
	36, 40, 44, 48, 52, 56, 60, 64, 68, 72, 76, 80, 84, 88, 92,
	96, 100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144,
	149, 153, 157, 161, 165, 169, 173, 177, 181,
	/* 6-7 GHz */
	1, 5, 9, 13, 17, 21, 25, 29, 33, 37, 41, 45, 49, 53, 57, 61, 65, 69,
	73, 77, 81, 85, 89, 93, 97, 101, 105, 109, 113, 117, 121, 125, 129,
	133, 137, 141, 145, 149, 153, 157, 161, 165, 169, 173, 177, 181, 185,
	189, 193, 197, 201, 205, 209, 213, 217, 221, 225, 229, 233
};

#define IWX_NUM_2GHZ_CHANNELS	14
#define IWX_NUM_5GHZ_CHANNELS	37

const struct iwx_rate {
	uint16_t rate;
	uint8_t plcp;
	uint8_t ht_plcp;
} iwx_rates[] = {
		/* Legacy */		/* HT */
	{   2,	IWX_RATE_1M_PLCP,	IWX_RATE_HT_SISO_MCS_INV_PLCP  },
	{   4,	IWX_RATE_2M_PLCP,	IWX_RATE_HT_SISO_MCS_INV_PLCP },
	{  11,	IWX_RATE_5M_PLCP,	IWX_RATE_HT_SISO_MCS_INV_PLCP  },
	{  22,	IWX_RATE_11M_PLCP,	IWX_RATE_HT_SISO_MCS_INV_PLCP },
	{  12,	IWX_RATE_6M_PLCP,	IWX_RATE_HT_SISO_MCS_0_PLCP },
	{  18,	IWX_RATE_9M_PLCP,	IWX_RATE_HT_SISO_MCS_INV_PLCP  },
	{  24,	IWX_RATE_12M_PLCP,	IWX_RATE_HT_SISO_MCS_1_PLCP },
	{  26,	IWX_RATE_INVM_PLCP,	IWX_RATE_HT_MIMO2_MCS_8_PLCP },
	{  36,	IWX_RATE_18M_PLCP,	IWX_RATE_HT_SISO_MCS_2_PLCP },
	{  48,	IWX_RATE_24M_PLCP,	IWX_RATE_HT_SISO_MCS_3_PLCP },
	{  52,	IWX_RATE_INVM_PLCP,	IWX_RATE_HT_MIMO2_MCS_9_PLCP },
	{  72,	IWX_RATE_36M_PLCP,	IWX_RATE_HT_SISO_MCS_4_PLCP },
	{  78,	IWX_RATE_INVM_PLCP,	IWX_RATE_HT_MIMO2_MCS_10_PLCP },
	{  96,	IWX_RATE_48M_PLCP,	IWX_RATE_HT_SISO_MCS_5_PLCP },
	{ 104,	IWX_RATE_INVM_PLCP,	IWX_RATE_HT_MIMO2_MCS_11_PLCP },
	{ 108,	IWX_RATE_54M_PLCP,	IWX_RATE_HT_SISO_MCS_6_PLCP },
	{ 128,	IWX_RATE_INVM_PLCP,	IWX_RATE_HT_SISO_MCS_7_PLCP },
	{ 156,	IWX_RATE_INVM_PLCP,	IWX_RATE_HT_MIMO2_MCS_12_PLCP },
	{ 208,	IWX_RATE_INVM_PLCP,	IWX_RATE_HT_MIMO2_MCS_13_PLCP },
	{ 234,	IWX_RATE_INVM_PLCP,	IWX_RATE_HT_MIMO2_MCS_14_PLCP },
	{ 260,	IWX_RATE_INVM_PLCP,	IWX_RATE_HT_MIMO2_MCS_15_PLCP },
};
#define IWX_RIDX_CCK	0
#define IWX_RIDX_OFDM	4
#define IWX_RIDX_MAX	(nitems(iwx_rates)-1)
#define IWX_RIDX_IS_CCK(_i_) ((_i_) < IWX_RIDX_OFDM)
#define IWX_RIDX_IS_OFDM(_i_) ((_i_) >= IWX_RIDX_OFDM)
#define IWX_RVAL_IS_OFDM(_i_) ((_i_) >= 12 && (_i_) != 22)

/* Convert an MCS index into an iwx_rates[] index. */
const int iwx_mcs2ridx[] = {
	IWX_RATE_MCS_0_INDEX,
	IWX_RATE_MCS_1_INDEX,
	IWX_RATE_MCS_2_INDEX,
	IWX_RATE_MCS_3_INDEX,
	IWX_RATE_MCS_4_INDEX,
	IWX_RATE_MCS_5_INDEX,
	IWX_RATE_MCS_6_INDEX,
	IWX_RATE_MCS_7_INDEX,
	IWX_RATE_MCS_8_INDEX,
	IWX_RATE_MCS_9_INDEX,
	IWX_RATE_MCS_10_INDEX,
	IWX_RATE_MCS_11_INDEX,
	IWX_RATE_MCS_12_INDEX,
	IWX_RATE_MCS_13_INDEX,
	IWX_RATE_MCS_14_INDEX,
	IWX_RATE_MCS_15_INDEX,
};

uint8_t	iwx_lookup_cmd_ver(struct iwx_softc *, uint8_t, uint8_t);
uint8_t	iwx_lookup_notif_ver(struct iwx_softc *, uint8_t, uint8_t);
int	iwx_is_mimo_ht_plcp(uint8_t);
int	iwx_store_cscheme(struct iwx_softc *, uint8_t *, size_t);
int	iwx_alloc_fw_monitor_block(struct iwx_softc *, uint8_t, uint8_t);
int	iwx_alloc_fw_monitor(struct iwx_softc *, uint8_t);
int	iwx_apply_debug_destination(struct iwx_softc *);
void	iwx_set_ltr(struct iwx_softc *);
int	iwx_ctxt_info_init(struct iwx_softc *, const struct iwx_fw_sects *);
int	iwx_ctxt_info_gen3_init(struct iwx_softc *,
	    const struct iwx_fw_sects *);
int	iwx_init_fw_sec(struct iwx_softc *, const struct iwx_fw_sects *,
	    struct iwx_context_info_dram *);
void	iwx_fw_version_str(char *, size_t, uint32_t, uint32_t, uint32_t);
int	iwx_firmware_store_section(struct iwx_softc *, enum iwx_ucode_type,
	    uint8_t *, size_t);
int	iwx_set_default_calib(struct iwx_softc *, const void *);
void	iwx_fw_info_free(struct iwx_fw_info *);
int	iwx_read_firmware(struct iwx_softc *);
uint32_t iwx_prph_addr_mask(struct iwx_softc *);
uint32_t iwx_read_prph_unlocked(struct iwx_softc *, uint32_t);
uint32_t iwx_read_prph(struct iwx_softc *, uint32_t);
void	iwx_write_prph_unlocked(struct iwx_softc *, uint32_t, uint32_t);
void	iwx_write_prph(struct iwx_softc *, uint32_t, uint32_t);
uint32_t iwx_read_umac_prph_unlocked(struct iwx_softc *, uint32_t);
uint32_t iwx_read_umac_prph(struct iwx_softc *, uint32_t);
void	iwx_write_umac_prph_unlocked(struct iwx_softc *, uint32_t, uint32_t);
void	iwx_write_umac_prph(struct iwx_softc *, uint32_t, uint32_t);
int	iwx_read_mem(struct iwx_softc *, uint32_t, void *, int);
int	iwx_write_mem(struct iwx_softc *, uint32_t, const void *, int);
int	iwx_write_mem32(struct iwx_softc *, uint32_t, uint32_t);
int	iwx_poll_bit(struct iwx_softc *, int, uint32_t, uint32_t, int);
int	iwx_nic_lock(struct iwx_softc *);
void	iwx_nic_assert_locked(struct iwx_softc *);
void	iwx_nic_unlock(struct iwx_softc *);
int	iwx_set_bits_mask_prph(struct iwx_softc *, uint32_t, uint32_t,
	    uint32_t);
int	iwx_set_bits_prph(struct iwx_softc *, uint32_t, uint32_t);
int	iwx_clear_bits_prph(struct iwx_softc *, uint32_t, uint32_t);
int	iwx_dma_contig_alloc(bus_dma_tag_t, struct iwx_dma_info *, bus_size_t,
	    bus_size_t);
void	iwx_dma_contig_free(struct iwx_dma_info *);
int	iwx_dma_contig_keep(bus_dma_tag_t, struct iwx_dma_info *, bus_size_t);
int	iwx_alloc_rx_ring(struct iwx_softc *, struct iwx_rx_ring *);
void	iwx_disable_rx_dma(struct iwx_softc *);
void	iwx_reset_rx_ring(struct iwx_softc *, struct iwx_rx_ring *);
void	iwx_free_rx_ring(struct iwx_softc *, struct iwx_rx_ring *);
int	iwx_alloc_tx_ring(struct iwx_softc *, struct iwx_tx_ring *, int);
void	iwx_reset_tx_ring(struct iwx_softc *, struct iwx_tx_ring *);
void	iwx_free_tx_ring(struct iwx_softc *, struct iwx_tx_ring *);
void	iwx_enable_rfkill_int(struct iwx_softc *);
int	iwx_check_rfkill(struct iwx_softc *);
void	iwx_enable_interrupts(struct iwx_softc *);
void	iwx_enable_fwload_interrupt(struct iwx_softc *);
void	iwx_restore_interrupts(struct iwx_softc *);
void	iwx_disable_interrupts(struct iwx_softc *);
void	iwx_ict_reset(struct iwx_softc *);
int	iwx_set_hw_ready(struct iwx_softc *);
int	iwx_prepare_card_hw(struct iwx_softc *);
int	iwx_force_power_gating(struct iwx_softc *);
void	iwx_apm_config(struct iwx_softc *);
int	iwx_apm_init(struct iwx_softc *);
void	iwx_apm_stop(struct iwx_softc *);
int	iwx_allow_mcast(struct iwx_softc *);
void	iwx_init_msix_hw(struct iwx_softc *);
void	iwx_conf_msix_hw(struct iwx_softc *, int);
int	iwx_clear_persistence_bit(struct iwx_softc *);
int	iwx_start_hw(struct iwx_softc *);
void	iwx_stop_device(struct iwx_softc *);
void	iwx_nic_config(struct iwx_softc *);
int	iwx_nic_rx_init(struct iwx_softc *);
int	iwx_nic_init(struct iwx_softc *);
int	iwx_enable_txq(struct iwx_softc *, int, int, int, int);
int	iwx_disable_txq(struct iwx_softc *sc, int, int, uint8_t);
void	iwx_post_alive(struct iwx_softc *);
int	iwx_schedule_session_protection(struct iwx_softc *, struct iwx_node *,
	    uint32_t);
void	iwx_unprotect_session(struct iwx_softc *, struct iwx_node *);
void	iwx_init_channel_map(struct iwx_softc *, uint16_t *, uint32_t *, int);
int	iwx_mimo_enabled(struct iwx_softc *);
int	iwx_eht_cmds_known(struct iwx_softc *);
void	iwx_mac_ctxt_task(void *);
void	iwx_phy_ctxt_task(void *);
#if defined(IWX_HT)
void	iwx_updatechan(struct ieee80211com *);
void	iwx_updateprot(struct ieee80211com *);
void	iwx_updateedca(struct ieee80211com *);
void	iwx_updatedtim(struct ieee80211com *);
#endif
void	iwx_updateslot(struct ifnet *);
#if defined(IWX_HT)
void	iwx_setup_ht_rates(struct iwx_softc *);
void	iwx_setup_vht_rates(struct iwx_softc *);
void	iwx_init_reorder_buffer(struct iwx_reorder_buffer *, uint16_t,
	    uint16_t);
void	iwx_clear_reorder_buffer(struct iwx_softc *, struct iwx_rxba_data *);
int	iwx_ampdu_rx_start(struct ieee80211com *, struct ieee80211_node *,
	    uint8_t);
void	iwx_ampdu_rx_stop(struct ieee80211com *, struct ieee80211_node *,
	    uint8_t);
int	iwx_ampdu_tx_start(struct ieee80211com *, struct ieee80211_node *,
	    uint8_t);
void	iwx_rx_ba_session_expired(void *);
void	iwx_rx_bar_frame_release(struct iwx_softc *, struct iwx_rx_packet *,
	    struct mbuf_list *);
void	iwx_sta_rx_agg(struct iwx_softc *, struct ieee80211_node *, uint8_t,
	    uint16_t, uint16_t, int, int);
void	iwx_sta_tx_agg_start(struct iwx_softc *, struct ieee80211_node *,
	    uint8_t);
void	iwx_ba_task(void *);
#endif /* IWX_HT */

void	iwx_set_mac_addr_from_csr(struct iwx_softc *, struct iwx_nvm_data *);
int	iwx_is_valid_mac_addr(const uint8_t *);
void	iwx_flip_hw_address(uint32_t, uint32_t, uint8_t *);
int	iwx_nvm_get(struct iwx_softc *);
int	iwx_load_firmware(struct iwx_softc *);
int	iwx_start_fw(struct iwx_softc *);
int	iwx_pnvm_handle_section(struct iwx_softc *, const uint8_t *, size_t);
int	iwx_pnvm_parse(struct iwx_softc *, const uint8_t *, size_t);
void	iwx_ctxt_info_gen3_set_pnvm(struct iwx_softc *);
int	iwx_load_pnvm(struct iwx_softc *);
int	iwx_send_tx_ant_cfg(struct iwx_softc *, uint8_t);
int	iwx_send_phy_cfg_cmd(struct iwx_softc *);
int	iwx_load_ucode_wait_alive(struct iwx_softc *);
int	iwx_send_dqa_cmd(struct iwx_softc *);
int	iwx_run_init_mvm_ucode(struct iwx_softc *, int);
int	iwx_config_ltr(struct iwx_softc *);
void	iwx_update_rx_desc(struct iwx_softc *, struct iwx_rx_ring *, int);
int	iwx_rx_addbuf(struct iwx_softc *, int, int);
int	iwx_rxmq_get_signal_strength(struct iwx_softc *, struct iwx_rx_mpdu_desc *);
void	iwx_rx_rx_phy_cmd(struct iwx_softc *, struct iwx_rx_packet *,
	    struct iwx_rx_data *);
int	iwx_get_noise(const struct iwx_statistics_rx_non_phy *);
int	iwx_rx_hwdecrypt(struct iwx_softc *, struct mbuf *, uint32_t,
	    struct ieee80211_rxinfo *);
int	iwx_ccmp_decap(struct iwx_softc *, struct mbuf *,
	    struct ieee80211_node *, struct ieee80211_rxinfo *);
void	iwx_rx_frame(struct iwx_softc *, struct mbuf *, int, uint32_t, int, int,
	    uint32_t, struct ieee80211_rxinfo *);
void	iwx_clear_tx_desc(struct iwx_softc *, struct iwx_tx_ring *, int);
void	iwx_txd_done(struct iwx_softc *, struct iwx_tx_data *);
void	iwx_txq_advance(struct iwx_softc *, struct iwx_tx_ring *, uint16_t);
void	iwx_rx_tx_cmd(struct iwx_softc *, struct iwx_rx_packet *,
	    struct iwx_rx_data *);
void	iwx_clear_oactive(struct iwx_softc *, struct iwx_tx_ring *);
void	iwx_tx_resume(struct iwx_softc *);
void	iwx_rx_bmiss(struct iwx_softc *, struct iwx_rx_packet *,
	    struct iwx_rx_data *);
int	iwx_binding_cmd(struct iwx_softc *, struct iwx_node *, uint32_t);
uint8_t	iwx_get_vht_ctrl_pos(struct ieee80211com *, struct ieee80211_channel *);
int	iwx_phy_ctxt_cmd_uhb_v3_v4(struct iwx_softc *, struct iwx_phy_ctxt *,
	    uint8_t, uint8_t, uint32_t, uint8_t, uint8_t, int);
int	iwx_phy_ctxt_cmd_v3_v4(struct iwx_softc *, struct iwx_phy_ctxt *,
	    uint8_t, uint8_t, uint32_t, uint8_t, uint8_t, int);
int	iwx_phy_ctxt_cmd(struct iwx_softc *, struct iwx_phy_ctxt *, uint8_t,
	    uint8_t, uint32_t, uint32_t, uint8_t, uint8_t);
int	iwx_send_cmd(struct iwx_softc *, struct iwx_host_cmd *);
int	iwx_send_cmd_pdu(struct iwx_softc *, uint32_t, uint32_t, uint16_t,
	    const void *);
int	iwx_send_cmd_status(struct iwx_softc *, struct iwx_host_cmd *,
	    uint32_t *);
int	iwx_send_cmd_pdu_status(struct iwx_softc *, uint32_t, uint16_t,
	    const void *, uint32_t *);
void	iwx_free_resp(struct iwx_softc *, struct iwx_host_cmd *);
void	iwx_cmd_done(struct iwx_softc *, int, int, int);
uint32_t iwx_fw_rateidx_ofdm(uint8_t);
uint32_t iwx_fw_rateidx_cck(uint8_t);
const struct iwx_rate *iwx_tx_fill_cmd(struct iwx_softc *, struct iwx_node *,
	    struct ieee80211_frame *, uint16_t *, uint32_t *);
void	iwx_tx_update_byte_tbl(struct iwx_softc *, struct iwx_tx_ring *, int,
	    uint16_t, uint16_t);
int	iwx_tx(struct iwx_softc *, struct mbuf *, struct ieee80211_node *);
int	iwx_flush_sta_tids(struct iwx_softc *, int, uint16_t);
int	iwx_drain_sta(struct iwx_softc *sc, struct iwx_node *, int);
int	iwx_flush_sta(struct iwx_softc *, struct iwx_node *);
int	iwx_beacon_filter_send_cmd(struct iwx_softc *,
	    struct iwx_beacon_filter_cmd *);
int	iwx_update_beacon_abort(struct iwx_softc *, struct iwx_node *, int);
int	iwx_set_pslevel(struct iwx_softc *, int, int, int);
int	iwx_enable_beacon_filter(struct iwx_softc *, struct iwx_node *);
int	iwx_disable_beacon_filter(struct iwx_softc *);
int	iwx_add_sta_cmd(struct iwx_softc *, struct iwx_node *, int);
int	iwx_mld_add_sta_cmd(struct iwx_softc *, struct iwx_node *, int);
int	iwx_rm_sta_cmd(struct iwx_softc *, struct iwx_node *);
int	iwx_mld_rm_sta_cmd(struct iwx_softc *, struct iwx_node *);
int	iwx_rm_sta(struct iwx_softc *, struct iwx_node *);
int	iwx_fill_probe_req(struct iwx_softc *, struct iwx_scan_probe_req *);
int	iwx_config_umac_scan_reduced(struct iwx_softc *);
uint16_t iwx_scan_umac_flags_v2(struct iwx_softc *, int);
void	iwx_scan_umac_dwell_v10(struct iwx_softc *,
	    struct iwx_scan_general_params_v10 *, int);
void	iwx_scan_umac_fill_general_p_v10(struct iwx_softc *,
	    struct iwx_scan_general_params_v10 *, uint16_t, int);
void	iwx_scan_umac_fill_general_p_v11(struct iwx_softc *,
	    struct iwx_scan_general_params_v11 *, uint16_t, int);
void	iwx_scan_umac_fill_ch_p_v6(struct iwx_softc *,
	    struct iwx_scan_channel_params_v6 *, uint32_t, int);
void	iwx_scan_umac_fill_ch_p_v7(struct iwx_softc *,
	    struct iwx_scan_channel_params_v7 *, uint32_t, int);
int	iwx_umac_scan_v17(struct iwx_softc *, int);
int	iwx_umac_scan_v14(struct iwx_softc *, int);
void	iwx_mcc_update(struct iwx_softc *, struct iwx_mcc_chub_notif *);
uint8_t	iwx_ridx2rate(struct ieee80211_rateset *, int);
int	iwx_rval2ridx(int);
void	iwx_ack_rates(struct iwx_softc *, struct iwx_node *, int *, int *);
void	iwx_mac_ctxt_cmd_common(struct iwx_softc *, struct iwx_node *,
	    struct iwx_mac_ctx_cmd *, uint32_t);
void	iwx_mac_ctxt_cmd_fill_sta(struct iwx_softc *, struct iwx_node *,
	    struct iwx_mac_data_sta *, int);
int	iwx_mac_ctxt_cmd(struct iwx_softc *, struct iwx_node *, uint32_t, int);
int	iwx_mld_mac_ctxt_cmd(struct iwx_softc *, struct iwx_node *, uint32_t,
	    int);
int	iwx_clear_statistics(struct iwx_softc *);
void	iwx_add_task(struct iwx_softc *, struct taskq *, struct task *);
void	iwx_del_task(struct iwx_softc *, struct taskq *, struct task *);
int	iwx_initiate_scan(struct iwx_softc *, int);
int	iwx_scan(struct iwx_softc *);
void	iwx_bss_own(struct iwx_softc *, struct iwx_node *);
struct iwx_node *iwx_bss_owner(struct iwx_softc *);
int	iwx_bss_joined(struct iwx_softc *);
void	iwx_bss_disown(struct iwx_softc *, int);
int	iwx_scan_assoc_start(struct iwx_softc *);
void	iwx_scan_assoc_timeout(void *);
void	iwx_scan_assoc_task(void *);
int	iwx_scan_assoc_req(struct iwx_softc *, u_long, void *, int *);
int	iwx_bgscan(struct ieee80211com *);
void	iwx_bgscan_done(struct ieee80211com *,
	    struct ieee80211_node_switch_bss_arg *, size_t);
void	iwx_bgscan_done_task(void *);
int	iwx_umac_scan_abort(struct iwx_softc *);
int	iwx_scan_abort(struct iwx_softc *);
int	iwx_enable_mgmt_queue(struct iwx_softc *);
int	iwx_disable_mgmt_queue(struct iwx_softc *);
int	iwx_rs_rval2idx(uint8_t);
uint16_t iwx_rs_ht_rates(struct iwx_softc *, struct ieee80211_node *, int);
uint16_t iwx_rs_vht_rates(struct iwx_softc *, struct ieee80211_node *, int);
int	iwx_rs_init_v3(struct iwx_softc *, struct iwx_node *);
int	iwx_rs_init_v4(struct iwx_softc *, struct iwx_node *);
int	iwx_rs_init(struct iwx_softc *, struct iwx_node *);
int	iwx_phy_send_rlc(struct iwx_softc *, struct iwx_phy_ctxt *,
	    uint8_t, uint8_t);
int	iwx_phy_ctxt_update(struct iwx_softc *, struct iwx_phy_ctxt *,
	    struct ieee80211_channel *, uint8_t, uint8_t, uint32_t, uint8_t,
	    uint8_t);
int	iwx_auth(struct iwx_softc *);
int	iwx_deauth(struct iwx_softc *);
int	iwx_run(struct iwx_softc *);
void	iwx_leave_finish(struct iwx_softc *);
void	iwx_leave_notify(struct iwx_softc *, int);
int	iwx_leave_send(struct iwx_softc *, int);
int	iwx_run_stop(struct iwx_softc *);
struct ieee80211_node *iwx_node_alloc(struct ieee80211_node_table *);
int	iwx_set_key(struct ieee80211com *, struct ieee80211_node *,
	    struct ieee80211_key *);
void	iwx_setkey_task(void *);
void	iwx_delete_key(struct ieee80211com *,
	    struct ieee80211_node *, struct ieee80211_key *);
int	iwx_media_change(struct ifnet *);
void	iwx_media_status(struct ifnet *, struct ifmediareq *);
void	iwx_newstate_task(void *);
int	iwx_newstate(struct ieee80211com *, enum ieee80211_state, int);
void	iwx_endscan(struct iwx_softc *);
void	iwx_fill_sf_command(struct iwx_softc *, struct iwx_sf_cfg_cmd *,
	    struct ieee80211_node *);
int	iwx_sf_config(struct iwx_softc *, int);
int	iwx_send_bt_init_conf(struct iwx_softc *);
int	iwx_send_soc_conf(struct iwx_softc *);
int	iwx_send_update_mcc_cmd(struct iwx_softc *, const char *);
void	iwx_mcc_task(void *);
int	iwx_wme_update(struct ieee80211com *);
void	iwx_ht_local(struct iwx_softc *, struct ieee80211_channel *,
	    struct iwx_ht_local *);
struct mbuf *iwx_ht_tx_assoc(struct iwx_softc *, struct mbuf *,
	    struct ieee80211_node *);
void	iwx_ht_rx_assoc(struct iwx_softc *, struct mbuf *);
void	iwx_ht_rx_action(struct iwx_softc *, struct mbuf *);
void	iwx_csa_rx(struct iwx_softc *, struct mbuf *);
void	iwx_csa_task(void *);
void	iwx_csa_timeout(void *);
void	iwx_csa_clear(struct iwx_softc *);
int	iwx_csa_switch(struct iwx_softc *, struct iwx_node *,
	    struct ieee80211_channel *, uint8_t, uint8_t, uint8_t);
int	iwx_mld_link_modify(struct iwx_softc *, struct iwx_node *, int, int);
void	iwx_recv_mgmt(struct ieee80211com *, struct mbuf *,
	    struct ieee80211_node *, int, int, uint32_t);
void	iwx_ht_send_action(struct iwx_softc *, const uint8_t *, size_t);
void	iwx_ba_task(void *);
void	iwx_ba_release(void *, void *);
void	iwx_ba_drop(void *, void *);
void	iwx_ba_stop(struct iwx_softc *, int, int);
void	iwx_ba_reset(struct iwx_softc *, int);
void	iwx_txq_task(void *);
void	iwx_rx_ba_notif(struct iwx_softc *, struct iwx_rx_packet *);
void	iwx_sae_fence(struct ieee80211com *);
int	iwx_sae_replace(struct ieee80211com *, uint64_t,
	    const struct ieee80211_sae_hw_key *, size_t);
int	iwx_sae_legacy_key_cmd(struct iwx_softc *, unsigned,
	    const struct ieee80211_sae_hw_key *);
int	iwx_sae_key_cmd(struct iwx_softc *, unsigned,
	    const struct ieee80211_sae_hw_key *);
void	iwx_sae_forget(struct iwx_softc *);
int	iwx_sae_fw_tx(struct iwx_softc *);
void	iwx_sae_select(struct iwx_softc *);
int	iwx_sae_agg_stop(struct iwx_softc *);
int	iwx_sae_tx(struct iwx_softc *, struct ieee80211_node *, struct mbuf *);
int	iwx_tx_crypto(struct iwx_softc *, struct ieee80211_node *,
	    struct mbuf *, uint16_t *);
int	iwx_agg_tx_allowed(struct iwx_softc *);
int	iwx_sae_send_cmd(struct iwx_softc *, uint32_t, uint16_t, const void *);
int	iwx_sae_sync_rx(struct iwx_softc *);
void	iwx_sae_rx_synced(struct iwx_softc *, struct iwx_rx_packet *);
int	iwx_sae_rx(struct iwx_softc *, struct mbuf *,
	    const struct iwx_rx_mpdu_desc *);
int	iwx_rx_mpdu_prepare(struct ieee80211com *, struct mbuf *, void *,
	    size_t, size_t);
int	iwx_ba_rx_input(struct iwx_softc *, struct mbuf *,
	    struct iwx_rx_mpdu_desc *, int, uint32_t, int, uint32_t, uint32_t,
	    struct ieee80211_rxinfo *);
void	iwx_ba_frame_release(struct iwx_softc *, int, uint16_t);
void	iwx_ht_print_ies(struct iwx_softc *, const char *, const uint8_t *,
	    size_t);
void	iwx_ht_setup_node(struct iwx_softc *, struct iwx_node *);
void	iwx_dbg_rate(struct iwx_softc *, uint32_t, char *, size_t);
void	iwx_dbg_report(struct iwx_softc *);
void	iwx_phy_ctxt_layout(struct iwx_softc *, uint8_t, uint8_t,
	    uint8_t *, uint8_t *);
int	iwx_send_temp_report_ths_cmd(struct iwx_softc *);
int	iwx_init_hw(struct iwx_softc *);
int	iwx_init(struct ifnet *);
void	iwx_start(struct ifnet *);
void	iwx_mfp_leave(struct iwx_softc *);
void	iwx_stop(struct ifnet *, int);
void	iwx_watchdog(struct ifnet *);
int	iwx_ioctl(struct ifnet *, u_long, void *);
const char *iwx_desc_lookup(uint32_t);
void	iwx_nic_error(struct iwx_softc *);
void	iwx_dump_driver_status(struct iwx_softc *);
void	iwx_nic_umac_error(struct iwx_softc *);
#if defined(IWX_HT)
int	iwx_detect_duplicate(struct iwx_softc *, struct mbuf *,
	    struct iwx_rx_mpdu_desc *, struct ieee80211_rxinfo *);
void	iwx_release_frames(struct iwx_softc *, struct ieee80211_node *,
	    struct iwx_rxba_data *, struct iwx_reorder_buffer *, uint16_t,
	    struct mbuf_list *);
int	iwx_rx_reorder(struct iwx_softc *, struct mbuf *, int,
	    struct iwx_rx_mpdu_desc *, int, int, uint32_t,
	    struct ieee80211_rxinfo *);
#endif
void	iwx_rx_mpdu_mq(struct iwx_softc *, struct mbuf *, void *, size_t);
int	iwx_rx_pkt_valid(struct iwx_rx_packet *);
int	iwx_ctxt_info_alloc_dma(struct iwx_softc *,
	    const struct iwx_fw_onesect *, struct iwx_dma_info *);
int	iwx_get_num_sections(const struct iwx_fw_sects *, int);
void	iwx_sw_reset(struct iwx_softc *);
uint8_t iwx_fw_valid_tx_ant(struct iwx_softc *);
uint8_t iwx_fw_valid_rx_ant(struct iwx_softc *);
int	iwx_fw_num_ant(uint8_t);
int	iwx_pnvm_setup_fragmented(struct iwx_softc *, uint8_t **,
	    size_t *, int);
int	iwx_pnvm_setup(struct iwx_softc *, uint8_t **, size_t *, int);
void	iwx_mld_modify_link_fill(struct iwx_softc *, struct iwx_node *,
	    struct iwx_link_config_cmd *, int, int);
uint8_t iwx_umac_scan_fill_channels(struct iwx_softc *,
	    struct iwx_scan_channel_cfg_umac *, size_t, int, uint32_t);
uint8_t iwx_umac_scan_fill_channels_v5(struct iwx_softc *,
	    struct iwx_scan_channel_cfg_umac_v5 *, size_t, int, uint32_t);
void	iwx_scan_umac_dwell_v11(struct iwx_softc *,
	    struct iwx_scan_general_params_v11 *, int);
int	iwx_send_statistics_cmd_clear(struct iwx_softc *);
int	iwx_send_system_statistics_cmd_clear(struct iwx_softc *);
void	iwx_get_crf_id(struct iwx_softc *);
void	iwx_rx_pkt(struct iwx_softc *, struct iwx_rx_data *);
void	iwx_notif_intr(struct iwx_softc *);
int	iwx_intr(void *);
int	iwx_intr_msix(void *);
void	iwx_softintr(void *);
int	iwx_intr_soft(struct iwx_softc *);
int	iwx_intr_msix_soft(struct iwx_softc *);
int	iwx_match(struct device *, cfdata_t, void *);
int	iwx_preinit(struct iwx_softc *);
void	iwx_attach_hook(struct device *);
const struct iwx_device_cfg *iwx_find_device_cfg(struct iwx_softc *);
void	iwx_attach(struct device *, struct device *, void *);
void	iwx_init_task(void *);
void	iwx_restart_task(void *);
void	iwx_restart_timeout(void *);
void	iwx_restart_later(struct iwx_softc *, int, int);
void	iwx_fw_err_report(struct iwx_softc *);
void	iwx_init_abort(struct iwx_softc *);
int	iwx_activate(struct device *, enum devact);
void	iwx_resume(struct iwx_softc *);
int	iwx_wakeup(struct iwx_softc *);

#if NBPFILTER > 0
void	iwx_radiotap_attach(struct iwx_softc *);
#endif

uint8_t
iwx_lookup_cmd_ver(struct iwx_softc *sc, uint8_t grp, uint8_t cmd)
{
	const struct iwx_fw_cmd_version *entry;
	int i;

	for (i = 0; i < sc->n_cmd_versions; i++) {
		entry = &sc->cmd_versions[i];
		if (entry->group == grp && entry->cmd == cmd)
			return entry->cmd_ver;
	}

	return IWX_FW_CMD_VER_UNKNOWN;
}

uint8_t
iwx_lookup_notif_ver(struct iwx_softc *sc, uint8_t grp, uint8_t cmd)
{
	const struct iwx_fw_cmd_version *entry;
	int i;

	for (i = 0; i < sc->n_cmd_versions; i++) {
		entry = &sc->cmd_versions[i];
		if (entry->group == grp && entry->cmd == cmd)
			return entry->notif_ver;
	}

	return IWX_FW_CMD_VER_UNKNOWN;
}

int
iwx_is_mimo_ht_plcp(uint8_t ht_plcp)
{
	switch (ht_plcp) {
	case IWX_RATE_HT_MIMO2_MCS_8_PLCP:
	case IWX_RATE_HT_MIMO2_MCS_9_PLCP:
	case IWX_RATE_HT_MIMO2_MCS_10_PLCP:
	case IWX_RATE_HT_MIMO2_MCS_11_PLCP:
	case IWX_RATE_HT_MIMO2_MCS_12_PLCP:
	case IWX_RATE_HT_MIMO2_MCS_13_PLCP:
	case IWX_RATE_HT_MIMO2_MCS_14_PLCP:
	case IWX_RATE_HT_MIMO2_MCS_15_PLCP:
		return 1;
	default:
		break;
	}

	return 0;
}

int
iwx_store_cscheme(struct iwx_softc *sc, uint8_t *data, size_t dlen)
{
	struct iwx_fw_cscheme_list *l = (void *)data;

	if (dlen < sizeof(*l) ||
	    dlen < sizeof(l->size) + l->size * sizeof(*l->cs))
		return EINVAL;

	/* we don't actually store anything for now, always use s/w crypto */

	return 0;
}

int
iwx_ctxt_info_alloc_dma(struct iwx_softc *sc,
    const struct iwx_fw_onesect *sec, struct iwx_dma_info *dram)
{
	int err = iwx_dma_contig_keep(sc->sc_dmat, dram, sec->fws_len);
	if (err) {
		printf("%s: could not allocate context info DMA memory\n",
		    device_xname(sc->sc_dev));
		return err;
	}

	memcpy(dram->vaddr, sec->fws_data, sec->fws_len);
	bus_dmamap_sync(sc->sc_dmat, dram->map, 0, sec->fws_len,
	    BUS_DMASYNC_PREWRITE);

	return 0;
}

int
iwx_get_num_sections(const struct iwx_fw_sects *fws, int start)
{
	int i = 0;

	while (start < fws->fw_count &&
	       fws->fw_sect[start].fws_devoff != IWX_CPU1_CPU2_SEPARATOR_SECTION &&
	       fws->fw_sect[start].fws_devoff != IWX_PAGING_SEPARATOR_SECTION) {
		start++;
		i++;
	}

	return i;
}

int
iwx_init_fw_sec(struct iwx_softc *sc, const struct iwx_fw_sects *fws,
    struct iwx_context_info_dram *ctxt_dram)
{
	struct iwx_self_init_dram *dram = &sc->init_dram;
	int i, ret, fw_cnt = 0;

	dram->lmac_cnt = iwx_get_num_sections(fws, 0);
	/* add 1 due to separator */
	dram->umac_cnt = iwx_get_num_sections(fws, dram->lmac_cnt + 1);
	/* add 2 due to separators */
	dram->paging_cnt = iwx_get_num_sections(fws,
	    dram->lmac_cnt + dram->umac_cnt + 2);

	/* The image does not change: the arrays and buffers are reused. */
	if (dram->fw == NULL)
		dram->fw = mallocarray(dram->umac_cnt + dram->lmac_cnt,
		    sizeof(*dram->fw), M_DEVBUF,  M_ZERO | M_NOWAIT);
	if (!dram->fw) {
		printf("%s: could not allocate memory for firmware sections\n",
		    device_xname(sc->sc_dev));
		return ENOMEM;
	}

	if (dram->paging == NULL)
		dram->paging = mallocarray(dram->paging_cnt,
		    sizeof(*dram->paging), M_DEVBUF, M_ZERO | M_NOWAIT);
	if (!dram->paging) {
		printf("%s: could not allocate memory for firmware paging\n",
		    device_xname(sc->sc_dev));
		return ENOMEM;
	}

	/* initialize lmac sections */
	for (i = 0; i < dram->lmac_cnt; i++) {
		ret = iwx_ctxt_info_alloc_dma(sc, &fws->fw_sect[i],
						   &dram->fw[fw_cnt]);
		if (ret)
			return ret;
		ctxt_dram->lmac_img[i] =
			htole64(dram->fw[fw_cnt].paddr);
		DPRINTF(("%s: firmware LMAC section %d at 0x%llx size %lld\n", __func__, i,
		    (unsigned long long)dram->fw[fw_cnt].paddr,
		    (unsigned long long)dram->fw[fw_cnt].size));
		fw_cnt++;
	}

	/* initialize umac sections */
	for (i = 0; i < dram->umac_cnt; i++) {
		/* access FW with +1 to make up for lmac separator */
		ret = iwx_ctxt_info_alloc_dma(sc,
		    &fws->fw_sect[fw_cnt + 1], &dram->fw[fw_cnt]);
		if (ret)
			return ret;
		ctxt_dram->umac_img[i] =
			htole64(dram->fw[fw_cnt].paddr);
		DPRINTF(("%s: firmware UMAC section %d at 0x%llx size %lld\n", __func__, i,
			(unsigned long long)dram->fw[fw_cnt].paddr,
			(unsigned long long)dram->fw[fw_cnt].size));
		fw_cnt++;
	}

	/*
	 * Initialize paging.
	 * Paging memory isn't stored in dram->fw as the umac and lmac - it is
	 * stored separately.
	 * This is since the timing of its release is different -
	 * while fw memory can be released on alive, the paging memory can be
	 * freed only when the device goes down.
	 * Given that, the logic here in accessing the fw image is a bit
	 * different - fw_cnt isn't changing so loop counter is added to it.
	 */
	for (i = 0; i < dram->paging_cnt; i++) {
		/* access FW with +2 to make up for lmac & umac separators */
		int fw_idx = fw_cnt + i + 2;

		ret = iwx_ctxt_info_alloc_dma(sc,
		    &fws->fw_sect[fw_idx], &dram->paging[i]);
		if (ret)
			return ret;

		ctxt_dram->virtual_img[i] = htole64(dram->paging[i].paddr);
		DPRINTF(("%s: firmware paging section %d at 0x%llx size %lld\n", __func__, i,
		    (unsigned long long)dram->paging[i].paddr,
		    (unsigned long long)dram->paging[i].size));
	}

	return 0;
}

void
iwx_fw_version_str(char *buf, size_t bufsize,
    uint32_t major, uint32_t minor, uint32_t api)
{
	/*
	 * Starting with major version 35 the Linux driver prints the minor
	 * version in hexadecimal.
	 */
	if (major >= 35)
		snprintf(buf, bufsize, "%u.%08x.%u", major, minor, api);
	else
		snprintf(buf, bufsize, "%u.%u.%u", major, minor, api);
}

int
iwx_alloc_fw_monitor_block(struct iwx_softc *sc, uint8_t max_power,
    uint8_t min_power)
{
	struct iwx_dma_info *fw_mon = &sc->fw_mon;
	uint32_t size = 0;
	int power;
	int err;

	if (fw_mon->size)
		return 0;
	if (min_power < 11 || max_power > 26 || min_power > max_power)
		return EINVAL;

	for (power = max_power;; power--) {
		size = (1U << power);

		err = iwx_dma_contig_alloc(sc->sc_dmat, fw_mon, size, 0);
		if (err == 0)
			break;
		if (power == min_power) {
			fw_mon->size = 0;
			return err;
		}
	}
	DPRINTF(("%s: allocated 0x%08x bytes for firmware monitor.\n",
		 device_xname(sc->sc_dev), size));

	if (power != max_power)
		DPRINTF(("%s: Sorry - debug buffer is only %luK while you requested %luK\n",
			device_xname(sc->sc_dev), (unsigned long)(1 << (power - 10)),
			(unsigned long)(1 << (max_power - 10))));

	return 0;
}

int
iwx_alloc_fw_monitor(struct iwx_softc *sc, uint8_t max_power)
{
	if (!max_power) {
		/* default max_power is maximum */
		max_power = 26;
	} else {
		max_power += 11;
	}

	if (max_power > 26) {
		DPRINTF(("%s: External buffer size for monitor is too big %d, "
		     "check the FW TLV\n", device_xname(sc->sc_dev), max_power));
		return 0;
	}

	if (sc->fw_mon.size)
		return 0;

	return iwx_alloc_fw_monitor_block(sc, max_power, 11);
}

int
iwx_apply_debug_destination(struct iwx_softc *sc)
{
	struct iwx_fw_dbg_dest_tlv_v1 *dest_v1;
	int i, err;
	uint8_t mon_mode, size_power, base_shift, end_shift;
	uint32_t base_reg, end_reg;

	dest_v1 = sc->sc_fw.dbg_dest_tlv_v1;
	mon_mode = dest_v1->monitor_mode;
	size_power = dest_v1->size_power;
	base_reg = le32toh(dest_v1->base_reg);
	end_reg = le32toh(dest_v1->end_reg);
	base_shift = dest_v1->base_shift;
	end_shift = dest_v1->end_shift;

	DPRINTF(("%s: applying debug destination %d\n", device_xname(sc->sc_dev), mon_mode));

	if (mon_mode == EXTERNAL_MODE) {
		err = iwx_alloc_fw_monitor(sc, size_power);
		if (err)
			return err;
	}

	if (!iwx_nic_lock(sc))
		return EBUSY;

	for (i = 0; i < sc->sc_fw.n_dest_reg; i++) {
		uint32_t addr, val;
		uint8_t op;

		addr = le32toh(dest_v1->reg_ops[i].addr);
		val = le32toh(dest_v1->reg_ops[i].val);
		op = dest_v1->reg_ops[i].op;

		DPRINTF(("%s: op=%u addr=%u val=%u\n", __func__, op, addr, val));
		switch (op) {
		case CSR_ASSIGN:
			IWX_WRITE(sc, addr, val);
			break;
		case CSR_SETBIT:
			IWX_SETBITS(sc, addr, (1 << val));
			break;
		case CSR_CLEARBIT:
			IWX_CLRBITS(sc, addr, (1 << val));
			break;
		case PRPH_ASSIGN:
			iwx_write_prph(sc, addr, val);
			break;
		case PRPH_SETBIT:
			err = iwx_set_bits_prph(sc, addr, (1 << val));
			if (err)
				return err;
			break;
		case PRPH_CLEARBIT:
			err = iwx_clear_bits_prph(sc, addr, (1 << val));
			if (err)
				return err;
			break;
		case PRPH_BLOCKBIT:
			if (iwx_read_prph(sc, addr) & (1 << val))
				goto monitor;
			break;
		default:
			DPRINTF(("%s: FW debug - unknown OP %d\n",
			    device_xname(sc->sc_dev), op));
			break;
		}
	}

monitor:
	if (mon_mode == EXTERNAL_MODE && sc->fw_mon.size) {
		iwx_write_prph(sc, le32toh(base_reg),
		    sc->fw_mon.paddr >> base_shift);
		iwx_write_prph(sc, end_reg,
		    (sc->fw_mon.paddr + sc->fw_mon.size - 256)
		    >> end_shift);
	}

	iwx_nic_unlock(sc);
	return 0;
}

void
iwx_set_ltr(struct iwx_softc *sc)
{
	uint32_t ltr_val = IWX_CSR_LTR_LONG_VAL_AD_NO_SNOOP_REQ |
	    ((IWX_CSR_LTR_LONG_VAL_AD_SCALE_USEC <<
	    IWX_CSR_LTR_LONG_VAL_AD_NO_SNOOP_SCALE_SHIFT) &
	    IWX_CSR_LTR_LONG_VAL_AD_NO_SNOOP_SCALE_MASK) |
	    ((250 << IWX_CSR_LTR_LONG_VAL_AD_NO_SNOOP_VAL_SHIFT) &
	    IWX_CSR_LTR_LONG_VAL_AD_NO_SNOOP_VAL_MASK) |
	    IWX_CSR_LTR_LONG_VAL_AD_SNOOP_REQ |
	    ((IWX_CSR_LTR_LONG_VAL_AD_SCALE_USEC <<
	    IWX_CSR_LTR_LONG_VAL_AD_SNOOP_SCALE_SHIFT) &
	    IWX_CSR_LTR_LONG_VAL_AD_SNOOP_SCALE_MASK) |
	    (250 & IWX_CSR_LTR_LONG_VAL_AD_SNOOP_VAL);

	/*
	 * To workaround hardware latency issues during the boot process,
	 * initialize the LTR to ~250 usec (see ltr_val above).
	 * The firmware initializes this again later (to a smaller value).
	 */
	if (!sc->sc_integrated) {
		IWX_WRITE(sc, IWX_CSR_LTR_LONG_VAL_AD, ltr_val);
	} else if (sc->sc_integrated &&
		   sc->sc_device_family == IWX_DEVICE_FAMILY_22000) {
		iwx_write_prph(sc, IWX_HPM_MAC_LTR_CSR,
		    IWX_HPM_MAC_LRT_ENABLE_ALL);
		iwx_write_prph(sc, IWX_HPM_UMAC_LTR, ltr_val);
	}
}

int
iwx_ctxt_info_init(struct iwx_softc *sc, const struct iwx_fw_sects *fws)
{
	struct iwx_context_info *ctxt_info;
	struct iwx_context_info_rbd_cfg *rx_cfg;
	uint32_t control_flags = 0;
	uint64_t paddr;
	int err;

	ctxt_info = sc->ctxt_info_dma.vaddr;
	memset(ctxt_info, 0, sizeof(*ctxt_info));

	ctxt_info->version.version = 0;
	ctxt_info->version.mac_id =
		htole16((uint16_t)IWX_READ(sc, IWX_CSR_HW_REV));

	/* size is in DWs */
	ctxt_info->version.size = htole16(sizeof(*ctxt_info) / 4);

	KASSERT(IWX_RX_QUEUE_CB_SIZE(IWX_MQ_RX_TABLE_SIZE) < 0xF);
	control_flags = IWX_CTXT_INFO_TFD_FORMAT_LONG |
			(IWX_RX_QUEUE_CB_SIZE(IWX_MQ_RX_TABLE_SIZE) <<
			 IWX_CTXT_INFO_RB_CB_SIZE_POS) |
			(IWX_CTXT_INFO_RB_SIZE_2K << IWX_CTXT_INFO_RB_SIZE_POS);
	ctxt_info->control.control_flags = htole32(control_flags);

	/* initialize RX default queue */
	rx_cfg = &ctxt_info->rbd_cfg;
	rx_cfg->free_rbd_addr = htole64(sc->rxq.free_desc_dma.paddr);
	rx_cfg->used_rbd_addr = htole64(sc->rxq.used_desc_dma.paddr);
	rx_cfg->status_wr_ptr = htole64(sc->rxq.stat_dma.paddr);

	/* initialize TX command queue */
	ctxt_info->hcmd_cfg.cmd_queue_addr =
	    htole64(sc->txq[IWX_DQA_CMD_QUEUE].desc_dma.paddr);
	ctxt_info->hcmd_cfg.cmd_queue_size =
		IWX_TFD_QUEUE_CB_SIZE(IWX_TX_RING_COUNT);

	/* allocate ucode sections in dram and set addresses */
	err = iwx_init_fw_sec(sc, fws, &ctxt_info->dram);
	if (err)
		return err;

	/* Configure debug, if exists */
	if (sc->sc_fw.dbg_dest_tlv_v1) {
		err = iwx_apply_debug_destination(sc);
		if (err)
			return err;
	}

	/*
	 * Write the context info DMA base address. The device expects a
	 * 64-bit address but a simple bus_space_write_8 to this register
	 * won't work on some devices, such as the AX201.
	 */
	paddr = sc->ctxt_info_dma.paddr;
	IWX_WRITE(sc, IWX_CSR_CTXT_INFO_BA, paddr & 0xffffffff);
	IWX_WRITE(sc, IWX_CSR_CTXT_INFO_BA + 4, paddr >> 32);

	/* kick FW self load */
	if (!iwx_nic_lock(sc))
		return EBUSY;

	iwx_set_ltr(sc);
	iwx_write_prph(sc, IWX_UREG_CPU_INIT_RUN, 1);
	iwx_nic_unlock(sc);

	return 0;
}

int
iwx_ctxt_info_gen3_init(struct iwx_softc *sc, const struct iwx_fw_sects *fws)
{
	struct iwx_context_info_gen3 *ctxt_info_gen3;
	struct iwx_prph_scratch *prph_scratch;
	struct iwx_prph_scratch_ctrl_cfg *prph_sc_ctrl;
	uint16_t cb_size;
	uint32_t control_flags, scratch_size;
	uint64_t paddr;
	int err;

	if (sc->sc_fw.iml == NULL || sc->sc_fw.iml_len == 0) {
		printf("%s: no image loader found in firmware file\n",
		    device_xname(sc->sc_dev));
		return EINVAL;
	}

	err = iwx_dma_contig_keep(sc->sc_dmat, &sc->iml_dma,
	    sc->sc_fw.iml_len);
	if (err) {
		printf("%s: could not allocate DMA memory for "
		    "firmware image loader\n", device_xname(sc->sc_dev));
		return ENOMEM;
	}

	prph_scratch = sc->prph_scratch_dma.vaddr;
	memset(prph_scratch, 0, sizeof(*prph_scratch));
	prph_sc_ctrl = &prph_scratch->ctrl_cfg;
	prph_sc_ctrl->version.version = 0;
	/*
	 * Linux passes the raw CSR_HW_REV for every family (trans.c keeps
	 * info->hw_rev unconverted); the converted sc_hw_rev differs in the
	 * step bits on BZ/GL.
	 */
	prph_sc_ctrl->version.mac_id = htole16(IWX_READ(sc, IWX_CSR_HW_REV));
	prph_sc_ctrl->version.size = htole16(sizeof(*prph_scratch) / 4);

	/* No RB_SIZE flag: 2 KB receive buffers (see IWX_RBUF_SIZE). */
	control_flags = IWX_PRPH_SCRATCH_MTR_MODE |
	    (IWX_PRPH_MTR_FORMAT_256B & IWX_PRPH_SCRATCH_MTR_FORMAT);
	if (sc->sc_imr_enabled)
		control_flags |= IWX_PRPH_SCRATCH_IMR_DEBUG_EN;
	prph_sc_ctrl->control.control_flags = htole32(control_flags);

	/* initialize RX default queue */
	prph_sc_ctrl->rbd_cfg.free_rbd_addr =
	    htole64(sc->rxq.free_desc_dma.paddr);

	/* allocate ucode sections in dram and set addresses */
	err = iwx_init_fw_sec(sc, fws, &prph_scratch->dram);
	if (err) {
		return err;
	}

	ctxt_info_gen3 = sc->ctxt_info_dma.vaddr;
	memset(ctxt_info_gen3, 0, sizeof(*ctxt_info_gen3));
	ctxt_info_gen3->prph_info_base_addr = htole64(sc->prph_info_dma.paddr);
	ctxt_info_gen3->prph_scratch_base_addr =
	    htole64(sc->prph_scratch_dma.paddr);
	scratch_size = sizeof(*prph_scratch);
	ctxt_info_gen3->prph_scratch_size = htole32(scratch_size);
	ctxt_info_gen3->cr_head_idx_arr_base_addr =
	    htole64(sc->rxq.stat_dma.paddr);
	ctxt_info_gen3->tr_tail_idx_arr_base_addr =
	    htole64(sc->prph_info_dma.paddr + PAGE_SIZE / 2);
	ctxt_info_gen3->cr_tail_idx_arr_base_addr =
	    htole64(sc->prph_info_dma.paddr + 3 * PAGE_SIZE / 4);
	ctxt_info_gen3->mtr_base_addr =
	    htole64(sc->txq[IWX_DQA_CMD_QUEUE].desc_dma.paddr);
	ctxt_info_gen3->mcr_base_addr = htole64(sc->rxq.used_desc_dma.paddr);
	cb_size = IWX_TFD_QUEUE_CB_SIZE(IWX_TX_RING_COUNT);
	ctxt_info_gen3->mtr_size = htole16(cb_size);
	cb_size = IWX_RX_QUEUE_CB_SIZE(IWX_MQ_RX_TABLE_SIZE);
	ctxt_info_gen3->mcr_size = htole16(cb_size);

	memcpy(sc->iml_dma.vaddr, sc->sc_fw.iml, sc->sc_fw.iml_len);

	paddr = sc->ctxt_info_dma.paddr;
	IWX_WRITE(sc, IWX_CSR_CTXT_INFO_ADDR, paddr & 0xffffffff);
	IWX_WRITE(sc, IWX_CSR_CTXT_INFO_ADDR + 4, paddr >> 32);

	paddr = sc->iml_dma.paddr;
	IWX_WRITE(sc, IWX_CSR_IML_DATA_ADDR, paddr & 0xffffffff);
	IWX_WRITE(sc, IWX_CSR_IML_DATA_ADDR + 4, paddr >> 32);
	IWX_WRITE(sc, IWX_CSR_IML_SIZE_ADDR, sc->sc_fw.iml_len);

	IWX_SETBITS(sc, IWX_CSR_CTXT_INFO_BOOT_CTRL,
		    IWX_CSR_AUTO_FUNC_BOOT_ENA);

	/* kick FW self load */
	if (!iwx_nic_lock(sc)) {
		return EBUSY;
	}
	iwx_set_ltr(sc);
	if (sc->sc_device_family < IWX_DEVICE_FAMILY_BZ)
		iwx_write_umac_prph(sc, IWX_UREG_CPU_INIT_RUN, 1);
	iwx_nic_unlock(sc);

	/*
	 * BZ: start the ROM with the MAC access request released, in the
	 * order of Linux iwl_trans_pcie_gen2_start_fw().
	 */
	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_BZ) {
		IWX_WRITE(sc, IWX_CSR_FUNC_SCRATCH,
		    IWX_CSR_FUNC_SCRATCH_INIT_VALUE);
		IWX_SETBITS(sc, IWX_CSR_GP_CNTRL,
		    IWX_CSR_GP_CNTRL_REG_FLAG_ROM_START);
	}

	return 0;
}

int
iwx_firmware_store_section(struct iwx_softc *sc, enum iwx_ucode_type type,
    uint8_t *data, size_t dlen)
{
	struct iwx_fw_sects *fws;
	struct iwx_fw_onesect *fwone;

	if (type >= IWX_UCODE_TYPE_MAX)
		return EINVAL;
	if (dlen < sizeof(uint32_t))
		return EINVAL;

	fws = &sc->sc_fw.fw_sects[type];
	DPRINTF(("%s: ucode type %d section %d\n", device_xname(sc->sc_dev), type, fws->fw_count));
	if (fws->fw_count >= IWX_UCODE_SECT_MAX)
		return EINVAL;

	fwone = &fws->fw_sect[fws->fw_count];

	/* first 32bit are device load offset */
	memcpy(&fwone->fws_devoff, data, sizeof(uint32_t));

	/* rest is data */
	fwone->fws_data = data + sizeof(uint32_t);
	fwone->fws_len = dlen - sizeof(uint32_t);

	fws->fw_count++;
	fws->fw_totlen += fwone->fws_len;

	return 0;
}

#define IWX_DEFAULT_SCAN_CHANNELS	40
/* Newer firmware might support more channels. Raise this value if needed. */
#define IWX_MAX_SCAN_CHANNELS		67 /* as of iwx-cc-a0-62 firmware */

struct iwx_tlv_calib_data {
	uint32_t ucode_type;
	struct iwx_tlv_calib_ctrl calib;
} __packed;

int
iwx_set_default_calib(struct iwx_softc *sc, const void *data)
{
	const struct iwx_tlv_calib_data *def_calib = data;
	uint32_t ucode_type = le32toh(def_calib->ucode_type);

	if (ucode_type >= IWX_UCODE_TYPE_MAX)
		return EINVAL;

	sc->sc_default_calib[ucode_type].flow_trigger =
	    def_calib->calib.flow_trigger;
	sc->sc_default_calib[ucode_type].event_trigger =
	    def_calib->calib.event_trigger;

	return 0;
}

void
iwx_fw_info_free(struct iwx_fw_info *fw)
{
	iwx_firmware_free(fw->fw_rawdata, fw->fw_rawsize);
	fw->fw_rawdata = NULL;
	fw->fw_rawsize = 0;
	/* don't touch fw->fw_status */
	memset(fw->fw_sects, 0, sizeof(fw->fw_sects));
	iwx_free(fw->iml, M_DEVBUF, fw->iml_len);
	fw->iml = NULL;
	fw->iml_len = 0;
	iwx_free(fw->pnvm, M_DEVBUF, fw->pnvm_len);
	fw->pnvm = NULL;
	fw->pnvm_len = 0;
}

#define IWX_FW_ADDR_CACHE_CONTROL 0xC0000000

int
iwx_read_firmware(struct iwx_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_fw_info *fw = &sc->sc_fw;
	struct iwx_tlv_ucode_header *uhdr;
	struct iwx_ucode_tlv tlv;
	uint32_t tlv_type;
	uint8_t *data;
	int err;
	size_t len;

	if (fw->fw_status == IWX_FW_STATUS_DONE)
		return 0;

	while (fw->fw_status == IWX_FW_STATUS_INPROGRESS)
		tsleep_nsec(&sc->sc_fw, 0, "iwxfwp", INFSLP);
	fw->fw_status = IWX_FW_STATUS_INPROGRESS;

	if (fw->fw_rawdata != NULL)
		iwx_fw_info_free(fw);

	err = loadfirmware(sc->sc_fwname,
	    (u_char **)&fw->fw_rawdata, &fw->fw_rawsize);
	if (err) {
		printf("%s: could not read firmware %s (error %d)\n",
		    device_xname(sc->sc_dev), sc->sc_fwname, err);
		goto out;
	}

	if (ic->ic_ifp->if_flags & IFF_DEBUG)
		printf("%s: using firmware %s\n", device_xname(sc->sc_dev), sc->sc_fwname);

	sc->sc_capaflags = 0;
	sc->sc_capa_n_scan_channels = IWX_DEFAULT_SCAN_CHANNELS;
	memset(sc->sc_enabled_capa, 0, sizeof(sc->sc_enabled_capa));
	memset(sc->sc_ucode_api, 0, sizeof(sc->sc_ucode_api));
	sc->n_cmd_versions = 0;

	uhdr = (void *)fw->fw_rawdata;
	if (*(uint32_t *)fw->fw_rawdata != 0
	    || le32toh(uhdr->magic) != IWX_TLV_UCODE_MAGIC) {
		printf("%s: invalid firmware %s\n",
		    device_xname(sc->sc_dev), sc->sc_fwname);
		err = EINVAL;
		goto out;
	}

	iwx_fw_version_str(sc->sc_fwver, sizeof(sc->sc_fwver),
	    IWX_UCODE_MAJOR(le32toh(uhdr->ver)),
	    IWX_UCODE_MINOR(le32toh(uhdr->ver)),
	    IWX_UCODE_API(le32toh(uhdr->ver)));

	data = uhdr->data;
	len = fw->fw_rawsize - sizeof(*uhdr);

	while (len >= sizeof(tlv)) {
		size_t tlv_len;
		void *tlv_data;

		memcpy(&tlv, data, sizeof(tlv));
		tlv_len = le32toh(tlv.length);
		tlv_type = le32toh(tlv.type);

		len -= sizeof(tlv);
		data += sizeof(tlv);
		tlv_data = data;

		if (len < tlv_len) {
			printf("%s: firmware too short: %zu bytes\n",
			    device_xname(sc->sc_dev), len);
			err = EINVAL;
			goto parse_out;
		}

		switch (tlv_type) {
		case IWX_UCODE_TLV_PROBE_MAX_LEN:
			if (tlv_len < sizeof(uint32_t)) {
				err = EINVAL;
				goto parse_out;
			}
			sc->sc_capa_max_probe_len
			    = le32toh(*(uint32_t *)tlv_data);
			if (sc->sc_capa_max_probe_len >
			    IWX_SCAN_OFFLOAD_PROBE_REQ_SIZE) {
				err = EINVAL;
				goto parse_out;
			}
			break;
		case IWX_UCODE_TLV_PAN:
			if (tlv_len) {
				err = EINVAL;
				goto parse_out;
			}
			sc->sc_capaflags |= IWX_UCODE_TLV_FLAGS_PAN;
			break;
		case IWX_UCODE_TLV_FLAGS:
			if (tlv_len < sizeof(uint32_t)) {
				err = EINVAL;
				goto parse_out;
			}
			/*
			 * Apparently there can be many flags, but Linux driver
			 * parses only the first one, and so do we.
			 *
			 * XXX: why does this override IWX_UCODE_TLV_PAN?
			 * Intentional or a bug?  Observations from
			 * current firmware file:
			 *  1) TLV_PAN is parsed first
			 *  2) TLV_FLAGS contains TLV_FLAGS_PAN
			 * ==> this resets TLV_PAN to itself... hnnnk
			 */
			sc->sc_capaflags = le32toh(*(uint32_t *)tlv_data);
			break;
		case IWX_UCODE_TLV_CSCHEME:
			err = iwx_store_cscheme(sc, tlv_data, tlv_len);
			if (err)
				goto parse_out;
			break;
		case IWX_UCODE_TLV_NUM_OF_CPU: {
			uint32_t num_cpu;
			if (tlv_len != sizeof(uint32_t)) {
				err = EINVAL;
				goto parse_out;
			}
			num_cpu = le32toh(*(uint32_t *)tlv_data);
			if (num_cpu < 1 || num_cpu > 2) {
				err = EINVAL;
				goto parse_out;
			}
			break;
		}
		case IWX_UCODE_TLV_SEC_RT:
			err = iwx_firmware_store_section(sc,
			    IWX_UCODE_TYPE_REGULAR, tlv_data, tlv_len);
			if (err)
				goto parse_out;
			break;
		case IWX_UCODE_TLV_SEC_INIT:
			err = iwx_firmware_store_section(sc,
			    IWX_UCODE_TYPE_INIT, tlv_data, tlv_len);
			if (err)
				goto parse_out;
			break;
		case IWX_UCODE_TLV_SEC_WOWLAN:
			err = iwx_firmware_store_section(sc,
			    IWX_UCODE_TYPE_WOW, tlv_data, tlv_len);
			if (err)
				goto parse_out;
			break;
		case IWX_UCODE_TLV_DEF_CALIB:
			if (tlv_len != sizeof(struct iwx_tlv_calib_data)) {
				err = EINVAL;
				goto parse_out;
			}
			err = iwx_set_default_calib(sc, tlv_data);
			if (err)
				goto parse_out;
			break;
		case IWX_UCODE_TLV_PHY_SKU:
			if (tlv_len != sizeof(uint32_t)) {
				err = EINVAL;
				goto parse_out;
			}
			sc->sc_fw_phy_config = le32toh(*(uint32_t *)tlv_data);
			break;

		case IWX_UCODE_TLV_API_CHANGES_SET: {
			struct iwx_ucode_api *api;
			uint32_t idx;
			int i;
			if (tlv_len != sizeof(*api)) {
				err = EINVAL;
				goto parse_out;
			}
			api = (struct iwx_ucode_api *)tlv_data;
			idx = le32toh(api->api_index);
			if (idx >= howmany(IWX_NUM_UCODE_TLV_API, 32)) {
				err = EINVAL;
				goto parse_out;
			}
			for (i = 0; i < 32; i++) {
				if ((le32toh(api->api_flags) & (1U << i)) == 0)
					continue;
				setbit(sc->sc_ucode_api, i + (32 * idx));
			}
			break;
		}

		case IWX_UCODE_TLV_ENABLED_CAPABILITIES: {
			struct iwx_ucode_capa *capa;
			uint32_t idx;
			int i;
			if (tlv_len != sizeof(*capa)) {
				err = EINVAL;
				goto parse_out;
			}
			capa = (struct iwx_ucode_capa *)tlv_data;
			idx = le32toh(capa->api_index);
			if (idx >= howmany(IWX_NUM_UCODE_TLV_CAPA, 32)) {
				err = EINVAL;
				goto parse_out;
			}
			for (i = 0; i < 32; i++) {
				if ((le32toh(capa->api_capa) & (1U << i)) == 0)
					continue;
				setbit(sc->sc_enabled_capa, i + (32 * idx));
			}
			break;
		}

		case IWX_UCODE_TLV_SDIO_ADMA_ADDR:
		case IWX_UCODE_TLV_FW_GSCAN_CAPA:
			/* ignore, not used by current driver */
			break;

		case IWX_UCODE_TLV_SEC_RT_USNIFFER:
			err = iwx_firmware_store_section(sc,
			    IWX_UCODE_TYPE_REGULAR_USNIFFER, tlv_data,
			    tlv_len);
			if (err)
				goto parse_out;
			break;

		case IWX_UCODE_TLV_PAGING:
			if (tlv_len != sizeof(uint32_t)) {
				err = EINVAL;
				goto parse_out;
			}
			break;

		case IWX_UCODE_TLV_N_SCAN_CHANNELS:
			if (tlv_len != sizeof(uint32_t)) {
				err = EINVAL;
				goto parse_out;
			}
			sc->sc_capa_n_scan_channels =
			  le32toh(*(uint32_t *)tlv_data);
			if (sc->sc_capa_n_scan_channels > IWX_MAX_SCAN_CHANNELS) {
				err = ERANGE;
				goto parse_out;
			}
			break;

		case IWX_UCODE_TLV_FW_VERSION:
			if (tlv_len != sizeof(uint32_t) * 3) {
				err = EINVAL;
				goto parse_out;
			}

			iwx_fw_version_str(sc->sc_fwver, sizeof(sc->sc_fwver),
			    le32toh(((uint32_t *)tlv_data)[0]),
			    le32toh(((uint32_t *)tlv_data)[1]),
			    le32toh(((uint32_t *)tlv_data)[2]));
			break;

		case IWX_UCODE_TLV_FW_DBG_DEST: {
			struct iwx_fw_dbg_dest_tlv_v1 *dest_v1 = NULL;

			fw->dbg_dest_ver = (uint8_t *)tlv_data;
			if (*fw->dbg_dest_ver != 0) {
				err = EINVAL;
				goto parse_out;
			}

			if (fw->dbg_dest_tlv_init)
				break;
			fw->dbg_dest_tlv_init = true;

			dest_v1 = (void *)tlv_data;
			fw->dbg_dest_tlv_v1 = dest_v1;
			fw->n_dest_reg = tlv_len -
			    offsetof(struct iwx_fw_dbg_dest_tlv_v1, reg_ops);
			fw->n_dest_reg /= sizeof(dest_v1->reg_ops[0]);
			DPRINTF(("%s: found debug dest; n_dest_reg=%d\n", __func__, fw->n_dest_reg));
			break;
		}

		case IWX_UCODE_TLV_FW_DBG_CONF: {
			struct iwx_fw_dbg_conf_tlv *conf = (void *)tlv_data;

			if (!fw->dbg_dest_tlv_init ||
			    conf->id >= nitems(fw->dbg_conf_tlv) ||
			    fw->dbg_conf_tlv[conf->id] != NULL)
				break;

			DPRINTF(("Found debug configuration: %d\n", conf->id));
			fw->dbg_conf_tlv[conf->id] = conf;
			fw->dbg_conf_tlv_len[conf->id] = tlv_len;
			break;
		}

		case IWX_UCODE_TLV_UMAC_DEBUG_ADDRS: {
			struct iwx_umac_debug_addrs *dbg_ptrs =
				(void *)tlv_data;

			if (tlv_len != sizeof(*dbg_ptrs)) {
				err = EINVAL;
				goto parse_out;
			}
			if (sc->sc_device_family < IWX_DEVICE_FAMILY_22000)
				break;
			sc->sc_uc.uc_umac_error_event_table =
				le32toh(dbg_ptrs->error_info_addr) &
				~IWX_FW_ADDR_CACHE_CONTROL;
			sc->sc_uc.error_event_table_tlv_status |=
				IWX_ERROR_EVENT_TABLE_UMAC;
			break;
		}

		case IWX_UCODE_TLV_LMAC_DEBUG_ADDRS: {
			struct iwx_lmac_debug_addrs *dbg_ptrs =
				(void *)tlv_data;

			if (tlv_len != sizeof(*dbg_ptrs)) {
				err = EINVAL;
				goto parse_out;
			}
			if (sc->sc_device_family < IWX_DEVICE_FAMILY_22000)
				break;
			sc->sc_uc.uc_lmac_error_event_table[0] =
				le32toh(dbg_ptrs->error_event_table_ptr) &
				~IWX_FW_ADDR_CACHE_CONTROL;
			sc->sc_uc.error_event_table_tlv_status |=
				IWX_ERROR_EVENT_TABLE_LMAC1;
			break;
		}

		case IWX_UCODE_TLV_FW_MEM_SEG:
			break;

		case IWX_UCODE_TLV_IML:
			if (sc->sc_fw.iml != NULL) {
				iwx_free(fw->iml, M_DEVBUF, fw->iml_len);
				fw->iml_len = 0;
			}
			sc->sc_fw.iml = malloc(tlv_len, M_DEVBUF,
			    M_WAIT | M_CANFAIL | M_ZERO);
			if (sc->sc_fw.iml == NULL) {
				err = ENOMEM;
				goto parse_out;
			}
			memcpy(sc->sc_fw.iml, tlv_data, tlv_len);
			sc->sc_fw.iml_len = tlv_len;
			break;

		case IWX_UCODE_TLV_CMD_VERSIONS:
			if (tlv_len % sizeof(struct iwx_fw_cmd_version)) {
				tlv_len /= sizeof(struct iwx_fw_cmd_version);
				tlv_len *= sizeof(struct iwx_fw_cmd_version);
			}
			if (sc->n_cmd_versions != 0) {
				err = EINVAL;
				goto parse_out;
			}
			if (tlv_len > sizeof(sc->cmd_versions)) {
				err = EINVAL;
				goto parse_out;
			}
			memcpy(&sc->cmd_versions[0], tlv_data, tlv_len);
			sc->n_cmd_versions = tlv_len / sizeof(struct iwx_fw_cmd_version);
			break;

		case IWX_UCODE_TLV_FW_RECOVERY_INFO:
			break;

		case IWX_UCODE_TLV_PNVM_DATA:
			if (fw->pnvm != NULL)
				break;
			fw->pnvm = malloc(tlv_len, M_DEVBUF,
			    M_WAITOK | M_CANFAIL);
			if (fw->pnvm == NULL) {
				err = ENOMEM;
				goto parse_out;
			}
			memcpy(fw->pnvm, tlv_data, tlv_len);
			fw->pnvm_len = tlv_len;
			break;

		case IWX_UCODE_TLV_FW_FSEQ_VERSION:
		case IWX_UCODE_TLV_PHY_INTEGRATION_VERSION:
		case IWX_UCODE_TLV_FW_NUM_STATIONS:
		case IWX_UCODE_TLV_FW_NUM_BEACONS:
			break;

		/* undocumented TLVs found in iwx-cc-a0-46 image */
		case 58:
		case 0x1000003:
		case 0x1000004:
			break;

		/* undocumented TLVs found in iwx-cc-a0-48 image */
		case 0x1000000:
		case 0x1000002:
			break;

		case IWX_UCODE_TLV_TYPE_DEBUG_INFO:
		case IWX_UCODE_TLV_TYPE_BUFFER_ALLOCATION:
		case IWX_UCODE_TLV_TYPE_HCMD:
		case IWX_UCODE_TLV_TYPE_REGIONS:
		case IWX_UCODE_TLV_TYPE_TRIGGERS:
		case IWX_UCODE_TLV_TYPE_CONF_SET:
		case IWX_UCODE_TLV_SEC_TABLE_ADDR:
		case IWX_UCODE_TLV_D3_KEK_KCK_ADDR:
		case IWX_UCODE_TLV_CURRENT_PC:
			break;

		/* undocumented TLV found in iwx-cc-a0-67 image */
		case 0x100000b:
			break;

		/* undocumented TLV found in iwx-ty-a0-gf-a0-73 image */
		case 0x101:
			break;

		/* undocumented TLV found in iwx-ty-a0-gf-a0-77 image */
		case 0x100000c:
			break;
	
		/* undocumented TLVs found in iwx-bz-a0-gf-a0-92 image */
		case 65:
		case 69:
		case 1092:
			break;

		default:
			err = EINVAL;
			goto parse_out;
		}

		/*
		 * Check for size_t overflow and ignore missing padding at
		 * end of firmware file.
		 */
		if (roundup(tlv_len, 4) > len)
			break;

		len -= roundup(tlv_len, 4);
		data += roundup(tlv_len, 4);
	}

	KASSERT(err == 0);

 parse_out:
	if (err) {
		printf("%s: firmware parse error %d, "
		    "section type %u\n", device_xname(sc->sc_dev), err, tlv_type);
	}

 out:
	if (err) {
		fw->fw_status = IWX_FW_STATUS_NONE;
		if (fw->fw_rawdata != NULL)
			iwx_fw_info_free(fw);
	} else
		fw->fw_status = IWX_FW_STATUS_DONE;
	wakeup(&sc->sc_fw);

	return err;
}

uint32_t
iwx_prph_addr_mask(struct iwx_softc *sc)
{
	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210)
		return 0x00ffffff;
	else
		return 0x000fffff;
}

uint32_t
iwx_read_prph_unlocked(struct iwx_softc *sc, uint32_t addr)
{
	uint32_t mask = iwx_prph_addr_mask(sc);
	IWX_WRITE(sc, IWX_HBUS_TARG_PRPH_RADDR, ((addr & mask) | (3 << 24)));
	IWX_BARRIER_READ_WRITE(sc);
	return IWX_READ(sc, IWX_HBUS_TARG_PRPH_RDAT);
}

uint32_t
iwx_read_prph(struct iwx_softc *sc, uint32_t addr)
{
	iwx_nic_assert_locked(sc);
	return iwx_read_prph_unlocked(sc, addr);
}

void
iwx_write_prph_unlocked(struct iwx_softc *sc, uint32_t addr, uint32_t val)
{
	uint32_t mask = iwx_prph_addr_mask(sc);
	IWX_WRITE(sc, IWX_HBUS_TARG_PRPH_WADDR, ((addr & mask) | (3 << 24)));
	IWX_BARRIER_WRITE(sc);
	IWX_WRITE(sc, IWX_HBUS_TARG_PRPH_WDAT, val);
}

void
iwx_write_prph(struct iwx_softc *sc, uint32_t addr, uint32_t val)
{
	iwx_nic_assert_locked(sc);
	iwx_write_prph_unlocked(sc, addr, val);
}

uint32_t
iwx_read_umac_prph_unlocked(struct iwx_softc *sc, uint32_t addr)
{
	return iwx_read_prph_unlocked(sc, addr + sc->sc_umac_prph_offset);
}

uint32_t
iwx_read_umac_prph(struct iwx_softc *sc, uint32_t addr)
{
	return iwx_read_prph(sc, addr + sc->sc_umac_prph_offset);
}

void
iwx_write_umac_prph_unlocked(struct iwx_softc *sc, uint32_t addr, uint32_t val)
{
	iwx_write_prph_unlocked(sc, addr + sc->sc_umac_prph_offset, val);
}

void
iwx_write_umac_prph(struct iwx_softc *sc, uint32_t addr, uint32_t val)
{
	iwx_write_prph(sc, addr + sc->sc_umac_prph_offset, val);
}

int
iwx_read_mem(struct iwx_softc *sc, uint32_t addr, void *buf, int dwords)
{
	int offs, err = 0;
	uint32_t *vals = buf;

	if (iwx_nic_lock(sc)) {
		IWX_WRITE(sc, IWX_HBUS_TARG_MEM_RADDR, addr);
		for (offs = 0; offs < dwords; offs++)
			vals[offs] = le32toh(IWX_READ(sc, IWX_HBUS_TARG_MEM_RDAT));
		iwx_nic_unlock(sc);
	} else {
		err = EBUSY;
	}
	return err;
}

int
iwx_write_mem(struct iwx_softc *sc, uint32_t addr, const void *buf, int dwords)
{
	int offs;
	const uint32_t *vals = buf;

	if (iwx_nic_lock(sc)) {
		IWX_WRITE(sc, IWX_HBUS_TARG_MEM_WADDR, addr);
		/* WADDR auto-increments */
		for (offs = 0; offs < dwords; offs++) {
			uint32_t val = vals ? vals[offs] : 0;
			IWX_WRITE(sc, IWX_HBUS_TARG_MEM_WDAT, val);
		}
		iwx_nic_unlock(sc);
	} else {
		return EBUSY;
	}
	return 0;
}

int
iwx_write_mem32(struct iwx_softc *sc, uint32_t addr, uint32_t val)
{
	return iwx_write_mem(sc, addr, &val, 1);
}

int
iwx_poll_bit(struct iwx_softc *sc, int reg, uint32_t bits, uint32_t mask,
    int timo)
{
	for (;;) {
		if ((IWX_READ(sc, reg) & mask) == (bits & mask)) {
			return 1;
		}
		if (timo < 10) {
			return 0;
		}
		timo -= 10;
		DELAY(10);
	}
}

int
iwx_nic_lock(struct iwx_softc *sc)
{
	uint32_t access_req, ready, mask;

	if (sc->sc_nic_locks > 0) {
		iwx_nic_assert_locked(sc);
		sc->sc_nic_locks++;
		return 1; /* already locked */
	}

	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_BZ) {
		access_req = IWX_CSR_GP_CNTRL_REG_FLAG_BZ_MAC_ACCESS_REQ;
		ready = IWX_CSR_GP_CNTRL_REG_FLAG_MAC_STATUS;
		mask = IWX_CSR_GP_CNTRL_REG_FLAG_MAC_STATUS;
	} else {
		access_req = IWX_CSR_GP_CNTRL_REG_FLAG_MAC_ACCESS_REQ;
		ready = IWX_CSR_GP_CNTRL_REG_VAL_MAC_ACCESS_EN;
		mask = IWX_CSR_GP_CNTRL_REG_FLAG_MAC_CLOCK_READY |
		    IWX_CSR_GP_CNTRL_REG_FLAG_GOING_TO_SLEEP;
	}

	IWX_SETBITS(sc, IWX_CSR_GP_CNTRL, access_req);

	DELAY(2);

	if (iwx_poll_bit(sc, IWX_CSR_GP_CNTRL, ready, mask, 150000)) {
		sc->sc_nic_locks++;
		return 1;
	}

	printf("%s: acquiring device failed\n", device_xname(sc->sc_dev));
	return 0;
}

void
iwx_nic_assert_locked(struct iwx_softc *sc)
{
	if (sc->sc_nic_locks <= 0)
		panic("%s: nic locks counter %d", device_xname(sc->sc_dev), sc->sc_nic_locks);
}

void
iwx_nic_unlock(struct iwx_softc *sc)
{
	uint32_t access_req;

	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_BZ)
		access_req = IWX_CSR_GP_CNTRL_REG_FLAG_BZ_MAC_ACCESS_REQ;
	else
		access_req = IWX_CSR_GP_CNTRL_REG_FLAG_MAC_ACCESS_REQ;

	if (sc->sc_nic_locks > 0) {
		if (--sc->sc_nic_locks == 0)
			IWX_CLRBITS(sc, IWX_CSR_GP_CNTRL, access_req);
	} else
		printf("%s: NIC already unlocked\n", device_xname(sc->sc_dev));
}

int
iwx_set_bits_mask_prph(struct iwx_softc *sc, uint32_t reg, uint32_t bits,
    uint32_t mask)
{
	uint32_t val;

	if (iwx_nic_lock(sc)) {
		val = iwx_read_prph(sc, reg) & mask;
		val |= bits;
		iwx_write_prph(sc, reg, val);
		iwx_nic_unlock(sc);
		return 0;
	}
	return EBUSY;
}

int
iwx_set_bits_prph(struct iwx_softc *sc, uint32_t reg, uint32_t bits)
{
	return iwx_set_bits_mask_prph(sc, reg, bits, ~0);
}

int
iwx_clear_bits_prph(struct iwx_softc *sc, uint32_t reg, uint32_t bits)
{
	return iwx_set_bits_mask_prph(sc, reg, 0, ~bits);
}

int
iwx_dma_contig_alloc(bus_dma_tag_t tag, struct iwx_dma_info *dma,
    bus_size_t size, bus_size_t alignment)
{
	int nsegs, err;
	caddr_t va;

	dma->tag = tag;
	dma->size = size;

	err = bus_dmamap_create(tag, size, 1, size, 0,
	    BUS_DMA_NOWAIT | BUS_DMA_64BIT, &dma->map);
	if (err)
		goto fail;

	err = bus_dmamem_alloc(tag, size, alignment, 0, &dma->seg, 1, &nsegs,
	    BUS_DMA_NOWAIT | BUS_DMA_ZERO | BUS_DMA_64BIT);
	if (err)
		goto fail;

	if (nsegs > 1) {
		err = ENOMEM;
		goto fail;
	}

	err = bus_dmamem_map(tag, &dma->seg, 1, size, (void **)&va,
	    BUS_DMA_NOWAIT | BUS_DMA_COHERENT);
	if (err)
		goto fail;
	dma->vaddr = va;
	memset(dma->vaddr, 0, size);

	err = bus_dmamap_load(tag, dma->map, dma->vaddr, size, NULL,
	    BUS_DMA_NOWAIT);
	if (err)
		goto fail;

	bus_dmamap_sync(tag, dma->map, 0, size, BUS_DMASYNC_PREWRITE);
	dma->paddr = dma->map->dm_segs[0].ds_addr;

	return 0;

fail:	iwx_dma_contig_free(dma);
	return err;
}

/*
 * Firmware load memory stays with the device.  A restart after hours of
 * uptime cannot count on contiguous memory of this size: the first load
 * gets it, and each next start fills it again.
 */
int
iwx_dma_contig_keep(bus_dma_tag_t tag, struct iwx_dma_info *dma,
    bus_size_t size)
{
	if (dma->vaddr != NULL && dma->size == size) {
		memset(dma->vaddr, 0, size);
		return 0;
	}
	iwx_dma_contig_free(dma);
	return iwx_dma_contig_alloc(tag, dma, size, 0);
}

void
iwx_dma_contig_free(struct iwx_dma_info *dma)
{
	if (dma->map != NULL) {
		if (dma->vaddr != NULL) {
			bus_dmamap_sync(dma->tag, dma->map, 0, dma->size,
			    BUS_DMASYNC_POSTREAD | BUS_DMASYNC_POSTWRITE);
			bus_dmamap_unload(dma->tag, dma->map);
			bus_dmamem_unmap(dma->tag, dma->vaddr, dma->size);
			bus_dmamem_free(dma->tag, &dma->seg, 1);
			dma->vaddr = NULL;
		}
		bus_dmamap_destroy(dma->tag, dma->map);
		dma->map = NULL;
	}
}

int
iwx_alloc_rx_ring(struct iwx_softc *sc, struct iwx_rx_ring *ring)
{
	bus_size_t size;
	int i, err;

	ring->cur = 0;

	/* Allocate RX descriptors (256-byte aligned). */
	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210)
		size = sizeof(struct iwx_rx_transfer_desc);
	else
		size = sizeof(uint64_t);
	err = iwx_dma_contig_alloc(sc->sc_dmat, &ring->free_desc_dma,
	    size * IWX_RX_MQ_RING_COUNT, 256);
	if (err) {
		printf("%s: could not allocate RX ring DMA memory\n",
		    device_xname(sc->sc_dev));
		goto fail;
	}
	ring->desc = ring->free_desc_dma.vaddr;

	/* Allocate RX status area (16-byte aligned). */
	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210)
		size = sizeof(uint16_t);
	else
		size = sizeof(*ring->stat);
	err = iwx_dma_contig_alloc(sc->sc_dmat, &ring->stat_dma, size, 16);
	if (err) {
		printf("%s: could not allocate RX status DMA memory\n",
		    device_xname(sc->sc_dev));
		goto fail;
	}
	ring->stat = ring->stat_dma.vaddr;

	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_BZ)
		size = sizeof(struct iwx_rx_completion_desc_bz);
	else if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210)
		size = sizeof(struct iwx_rx_completion_desc);
	else
		size = sizeof(uint32_t);
	err = iwx_dma_contig_alloc(sc->sc_dmat, &ring->used_desc_dma,
	    size * IWX_RX_MQ_RING_COUNT, 256);
	if (err) {
		printf("%s: could not allocate RX ring DMA memory\n",
		    device_xname(sc->sc_dev));
		goto fail;
	}

	for (i = 0; i < IWX_RX_MQ_RING_COUNT; i++) {
		struct iwx_rx_data *data = &ring->data[i];

		memset(data, 0, sizeof(*data));
		err = bus_dmamap_create(sc->sc_dmat, IWX_RBUF_SIZE, 1,
		    IWX_RBUF_SIZE, 0,
		    BUS_DMA_NOWAIT | BUS_DMA_ALLOCNOW | BUS_DMA_64BIT,
		    &data->map);
		if (err) {
			printf("%s: could not create RX buf DMA map\n",
			    device_xname(sc->sc_dev));
			goto fail;
		}

		err = iwx_rx_addbuf(sc, IWX_RBUF_SIZE, i);
		if (err)
			goto fail;
	}
	return 0;

fail:	iwx_free_rx_ring(sc, ring);
	return err;
}

void
iwx_disable_rx_dma(struct iwx_softc *sc)
{
	int ntries;

	if (iwx_nic_lock(sc)) {
		if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210)
			iwx_write_umac_prph(sc, IWX_RFH_RXF_DMA_CFG_GEN3, 0);
		else
			iwx_write_prph(sc, IWX_RFH_RXF_DMA_CFG, 0);
		for (ntries = 0; ntries < 1000; ntries++) {
			if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210) {
				if (iwx_read_umac_prph(sc,
				    IWX_RFH_GEN_STATUS_GEN3) & IWX_RXF_DMA_IDLE)
					break;
			} else {
				if (iwx_read_prph(sc, IWX_RFH_GEN_STATUS) &
				    IWX_RXF_DMA_IDLE)
					break;
			}
			DELAY(10);
		}
		iwx_nic_unlock(sc);
	}
}

void
iwx_reset_rx_ring(struct iwx_softc *sc, struct iwx_rx_ring *ring)
{
	ring->cur = 0;
	bus_dmamap_sync(sc->sc_dmat, ring->stat_dma.map, 0,
	    ring->stat_dma.size, BUS_DMASYNC_PREWRITE);
	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210) {
		uint16_t *status = sc->rxq.stat_dma.vaddr;
		*status = 0;
	} else
		memset(ring->stat, 0, sizeof(*ring->stat));
	bus_dmamap_sync(sc->sc_dmat, ring->stat_dma.map, 0,
	    ring->stat_dma.size, BUS_DMASYNC_POSTWRITE);

}

void
iwx_free_rx_ring(struct iwx_softc *sc, struct iwx_rx_ring *ring)
{
	int i;

	iwx_dma_contig_free(&ring->free_desc_dma);
	iwx_dma_contig_free(&ring->stat_dma);
	iwx_dma_contig_free(&ring->used_desc_dma);

	for (i = 0; i < IWX_RX_MQ_RING_COUNT; i++) {
		struct iwx_rx_data *data = &ring->data[i];

		if (data->m != NULL) {
			bus_dmamap_sync(sc->sc_dmat, data->map, 0,
			    data->map->dm_mapsize, BUS_DMASYNC_POSTREAD);
			bus_dmamap_unload(sc->sc_dmat, data->map);
			m_freem(data->m);
			data->m = NULL;
		}
		if (data->map != NULL)
			bus_dmamap_destroy(sc->sc_dmat, data->map);
	}
}

int
iwx_alloc_tx_ring(struct iwx_softc *sc, struct iwx_tx_ring *ring, int qid)
{
	bus_addr_t paddr;
	bus_size_t size;
	int i, err;
	size_t bc_tbl_size;
	bus_size_t bc_align;

	ring->qid = qid;
	ring->queued = 0;
	ring->cur = 0;
	ring->cur_hw = 0;
	ring->tail = 0;
	ring->tail_hw = 0;

	/* Allocate TX descriptors (256-byte aligned). */
	size = IWX_TX_RING_COUNT * sizeof(struct iwx_tfh_tfd);
	err = iwx_dma_contig_alloc(sc->sc_dmat, &ring->desc_dma, size, 256);
	if (err) {
		printf("%s: could not allocate TX ring DMA memory\n",
		    device_xname(sc->sc_dev));
		goto fail;
	}
	ring->desc = ring->desc_dma.vaddr;

	/*
	 * The hardware supports up to 512 Tx rings which is more
	 * than we currently need.
	 *
	 * In DQA mode we use 1 command queue + 1 default queue for
	 * management, control, and non-QoS data frames.
	 * The command is queue sc->txq[0], our default queue is sc->txq[1].
	 *
	 * Tx aggregation requires additional queues, one queue per TID for
	 * which aggregation is enabled. We map TID 0-7 to sc->txq[2:9].
	 * Firmware may assign its own internal IDs for these queues
	 * depending on which TID gets aggregation enabled first.
	 * The driver maintains a table mapping driver-side queue IDs
	 * to firmware-side queue IDs.
	 */

	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210) {
		bc_tbl_size = sizeof(struct iwx_gen3_bc_tbl_entry) *
		    IWX_TFD_QUEUE_BC_SIZE_GEN3_AX210;
		bc_align = 128;
	} else {
		bc_tbl_size = sizeof(struct iwx_agn_scd_bc_tbl);
		bc_align = 64;
	}
	err = iwx_dma_contig_alloc(sc->sc_dmat, &ring->bc_tbl, bc_tbl_size,
	    bc_align);
	if (err) {
		printf("%s: could not allocate byte count table DMA memory\n",
		    device_xname(sc->sc_dev));
		goto fail;
	}

	size = IWX_TX_RING_COUNT * sizeof(struct iwx_device_cmd);
	err = iwx_dma_contig_alloc(sc->sc_dmat, &ring->cmd_dma, size,
	    IWX_FIRST_TB_SIZE_ALIGN);
	if (err) {
		printf("%s: could not allocate cmd DMA memory\n", device_xname(sc->sc_dev));
		goto fail;
	}
	ring->cmd = ring->cmd_dma.vaddr;

	paddr = ring->cmd_dma.paddr;
	for (i = 0; i < IWX_TX_RING_COUNT; i++) {
		struct iwx_tx_data *data = &ring->data[i];
		size_t mapsize;

		data->cmd_paddr = paddr;
		paddr += sizeof(struct iwx_device_cmd);

		/* FW commands may require more mapped space than packets. */
		if (qid == IWX_DQA_CMD_QUEUE)
			mapsize = (sizeof(struct iwx_cmd_header) +
			    IWX_MAX_CMD_PAYLOAD_SIZE);
		else
			mapsize = MCLBYTES;
		err = bus_dmamap_create(sc->sc_dmat, mapsize,
		    IWX_TFH_NUM_TBS - 2, mapsize, 0,
		    BUS_DMA_NOWAIT | BUS_DMA_64BIT, &data->map);
		if (err) {
			printf("%s: could not create TX buf DMA map\n",
			    device_xname(sc->sc_dev));
			goto fail;
		}
	}
	KASSERT(paddr == ring->cmd_dma.paddr + size);
	return 0;

fail:	iwx_free_tx_ring(sc, ring);
	return err;
}

void
iwx_reset_tx_ring(struct iwx_softc *sc, struct iwx_tx_ring *ring)
{
	int i;

	for (i = 0; i < IWX_TX_RING_COUNT; i++) {
		struct iwx_tx_data *data = &ring->data[i];

		if (data->m != NULL) {
			bus_dmamap_sync(sc->sc_dmat, data->map, 0,
			    data->map->dm_mapsize, BUS_DMASYNC_POSTWRITE);
			bus_dmamap_unload(sc->sc_dmat, data->map);
			m_freem(data->m);
			data->m = NULL;
		}
	}

	/* Clear byte count table. */
	memset(ring->bc_tbl.vaddr, 0, ring->bc_tbl.size);

	/* Clear TX descriptors. */
	memset(ring->desc, 0, ring->desc_dma.size);
	bus_dmamap_sync(sc->sc_dmat, ring->desc_dma.map, 0,
	    ring->desc_dma.size, BUS_DMASYNC_PREWRITE);
	sc->qfullmsk &= ~(1 << ring->qid);
	sc->qenablemsk &= ~(1 << ring->qid);
	for (i = 0; i < (int)nitems(sc->aggqid); i++) {
		if (sc->aggqid[i] == ring->qid) {
			sc->aggqid[i] = 0;
			break;
		}
	}
	ring->queued = 0;
	ring->cur = 0;
	ring->cur_hw = 0;
	ring->tail = 0;
	ring->tail_hw = 0;
	ring->tid = 0;
	sc->sc_tx_timer[ring->qid] = 0;
}

void
iwx_free_tx_ring(struct iwx_softc *sc, struct iwx_tx_ring *ring)
{
	int i;

	iwx_dma_contig_free(&ring->desc_dma);
	iwx_dma_contig_free(&ring->cmd_dma);
	iwx_dma_contig_free(&ring->bc_tbl);

	for (i = 0; i < IWX_TX_RING_COUNT; i++) {
		struct iwx_tx_data *data = &ring->data[i];

		if (data->m != NULL) {
			bus_dmamap_sync(sc->sc_dmat, data->map, 0,
			    data->map->dm_mapsize, BUS_DMASYNC_POSTWRITE);
			bus_dmamap_unload(sc->sc_dmat, data->map);
			m_freem(data->m);
			data->m = NULL;
		}
		if (data->map != NULL)
			bus_dmamap_destroy(sc->sc_dmat, data->map);
	}
}

void
iwx_enable_rfkill_int(struct iwx_softc *sc)
{
	if (!sc->sc_msix) {
		sc->sc_intmask = IWX_CSR_INT_BIT_RF_KILL;
		IWX_WRITE(sc, IWX_CSR_INT_MASK, sc->sc_intmask);
	} else {
		IWX_WRITE(sc, IWX_CSR_MSIX_FH_INT_MASK_AD,
		    sc->sc_fh_init_mask);
		IWX_WRITE(sc, IWX_CSR_MSIX_HW_INT_MASK_AD,
		    ~IWX_MSIX_HW_INT_CAUSES_REG_RF_KILL);
		sc->sc_hw_mask = IWX_MSIX_HW_INT_CAUSES_REG_RF_KILL;
	}

	IWX_SETBITS(sc, IWX_CSR_GP_CNTRL,
	    IWX_CSR_GP_CNTRL_REG_FLAG_RFKILL_WAKE_L1A_EN);
}

int
iwx_check_rfkill(struct iwx_softc *sc)
{
	uint32_t v;
	int rv;

	/*
	 * "documentation" is not really helpful here:
	 *  27:	HW_RF_KILL_SW
	 *	Indicates state of (platform's) hardware RF-Kill switch
	 *
	 * But apparently when it's off, it's on ...
	 */
	v = IWX_READ(sc, IWX_CSR_GP_CNTRL);
	rv = (v & IWX_CSR_GP_CNTRL_REG_FLAG_HW_RF_KILL_SW) == 0;
	if (rv) {
		ieee80211_sae_retire(&sc->sc_ic);
		sc->sc_flags |= IWX_FLAG_RFKILL;
	} else {
		sc->sc_flags &= ~IWX_FLAG_RFKILL;
	}

	return rv;
}

void
iwx_enable_interrupts(struct iwx_softc *sc)
{
	if (!sc->sc_msix) {
		sc->sc_intmask = IWX_CSR_INI_SET_MASK;
		IWX_WRITE(sc, IWX_CSR_INT_MASK, sc->sc_intmask);
	} else {
		/*
		 * fh/hw_mask keeps all the unmasked causes.
		 * Unlike msi, in msix cause is enabled when it is unset.
		 */
		sc->sc_hw_mask = sc->sc_hw_init_mask;
		sc->sc_fh_mask = sc->sc_fh_init_mask;
		IWX_WRITE(sc, IWX_CSR_MSIX_FH_INT_MASK_AD,
		    ~sc->sc_fh_mask);
		IWX_WRITE(sc, IWX_CSR_MSIX_HW_INT_MASK_AD,
		    ~sc->sc_hw_mask);
	}
}

void
iwx_enable_fwload_interrupt(struct iwx_softc *sc)
{
	if (!sc->sc_msix) {
		sc->sc_intmask = IWX_CSR_INT_BIT_ALIVE | IWX_CSR_INT_BIT_FH_RX;
		IWX_WRITE(sc, IWX_CSR_INT_MASK, sc->sc_intmask);
	} else {
		IWX_WRITE(sc, IWX_CSR_MSIX_HW_INT_MASK_AD,
		    ~IWX_MSIX_HW_INT_CAUSES_REG_ALIVE);
		sc->sc_hw_mask = IWX_MSIX_HW_INT_CAUSES_REG_ALIVE;
		/*
		 * Leave all the FH causes enabled to get the ALIVE
		 * notification.
		 */
		IWX_WRITE(sc, IWX_CSR_MSIX_FH_INT_MASK_AD,
		    ~sc->sc_fh_init_mask);
		sc->sc_fh_mask = sc->sc_fh_init_mask;
	}
}

void
iwx_restore_interrupts(struct iwx_softc *sc)
{
	IWX_WRITE(sc, IWX_CSR_INT_MASK, sc->sc_intmask);
}

void
iwx_disable_interrupts(struct iwx_softc *sc)
{
	if (!sc->sc_msix) {
		IWX_WRITE(sc, IWX_CSR_INT_MASK, 0);

		/* acknowledge all interrupts */
		IWX_WRITE(sc, IWX_CSR_INT, ~0);
		IWX_WRITE(sc, IWX_CSR_FH_INT_STATUS, ~0);
	} else {
		IWX_WRITE(sc, IWX_CSR_MSIX_FH_INT_MASK_AD,
		    sc->sc_fh_init_mask);
		IWX_WRITE(sc, IWX_CSR_MSIX_HW_INT_MASK_AD,
		    sc->sc_hw_init_mask);
	}
}

void
iwx_ict_reset(struct iwx_softc *sc)
{
	iwx_disable_interrupts(sc);

	memset(sc->ict_dma.vaddr, 0, IWX_ICT_SIZE);
	sc->ict_cur = 0;

	/* Set physical address of ICT (4KB aligned). */
	IWX_WRITE(sc, IWX_CSR_DRAM_INT_TBL_REG,
	    IWX_CSR_DRAM_INT_TBL_ENABLE
	    | IWX_CSR_DRAM_INIT_TBL_WRAP_CHECK
	    | IWX_CSR_DRAM_INIT_TBL_WRITE_POINTER
	    | sc->ict_dma.paddr >> IWX_ICT_PADDR_SHIFT);

	/* Switch to ICT interrupt mode in driver. */
	sc->sc_flags |= IWX_FLAG_USE_ICT;

	IWX_WRITE(sc, IWX_CSR_INT, ~0);
	iwx_enable_interrupts(sc);
}

#define IWX_HW_READY_TIMEOUT 50
int
iwx_set_hw_ready(struct iwx_softc *sc)
{
	int ready;

	IWX_SETBITS(sc, IWX_CSR_HW_IF_CONFIG_REG,
	    IWX_CSR_HW_IF_CONFIG_REG_BIT_NIC_READY);

	ready = iwx_poll_bit(sc, IWX_CSR_HW_IF_CONFIG_REG,
	    IWX_CSR_HW_IF_CONFIG_REG_BIT_NIC_READY,
	    IWX_CSR_HW_IF_CONFIG_REG_BIT_NIC_READY,
	    IWX_HW_READY_TIMEOUT);
	if (ready)
		IWX_SETBITS(sc, IWX_CSR_MBOX_SET_REG,
		    IWX_CSR_MBOX_SET_REG_OS_ALIVE);

	return ready;
}
#undef IWX_HW_READY_TIMEOUT

int
iwx_prepare_card_hw(struct iwx_softc *sc)
{
	int t = 0;
	int ntries;

	if (iwx_set_hw_ready(sc))
		return 0;

	IWX_SETBITS(sc, IWX_CSR_DBG_LINK_PWR_MGMT_REG,
	    IWX_CSR_RESET_LINK_PWR_MGMT_DISABLED);
	DELAY(1000);

	for (ntries = 0; ntries < 10; ntries++) {
		/* If HW is not ready, prepare the conditions to check again */
		IWX_SETBITS(sc, IWX_CSR_HW_IF_CONFIG_REG,
		    IWX_CSR_HW_IF_CONFIG_REG_PREPARE);

		do {
			if (iwx_set_hw_ready(sc))
				return 0;
			DELAY(200);
			t += 200;
		} while (t < 150000);
		DELAY(25000);
	}

	return ETIMEDOUT;
}

int
iwx_force_power_gating(struct iwx_softc *sc)
{
	int err;

	err = iwx_set_bits_prph(sc, IWX_HPM_HIPM_GEN_CFG,
	    IWX_HPM_HIPM_GEN_CFG_CR_FORCE_ACTIVE);
	if (err)
		return err;
	DELAY(20);
	err = iwx_set_bits_prph(sc, IWX_HPM_HIPM_GEN_CFG,
	    IWX_HPM_HIPM_GEN_CFG_CR_PG_EN |
	    IWX_HPM_HIPM_GEN_CFG_CR_SLP_EN);
	if (err)
		return err;
	DELAY(20);
	err = iwx_clear_bits_prph(sc, IWX_HPM_HIPM_GEN_CFG,
	    IWX_HPM_HIPM_GEN_CFG_CR_FORCE_ACTIVE);
	return err;
}

void
iwx_apm_config(struct iwx_softc *sc)
{
	pcireg_t lctl, cap;

	/*
	 * L0S states have been found to be unstable with our devices
	 * and in newer hardware they are not officially supported at
	 * all, so we must always set the L0S_DISABLED bit.
	 */
	IWX_SETBITS(sc, IWX_CSR_GIO_REG, IWX_CSR_GIO_REG_VAL_L0S_DISABLED);

	lctl = pci_conf_read(sc->sc_pct, sc->sc_pcitag,
	    sc->sc_cap_off + PCI_PCIE_LCSR);
	sc->sc_pm_support = !(lctl & PCI_PCIE_LCSR_ASPM_L0S);
	cap = pci_conf_read(sc->sc_pct, sc->sc_pcitag,
	    sc->sc_cap_off + PCI_PCIE_DCSR2);
	sc->sc_ltr_enabled = (cap & PCI_PCIE_DCSR2_LTREN) ? 1 : 0;
	DPRINTF(("%s: L1 %sabled - LTR %sabled\n",
	    device_xname(sc->sc_dev),
	    (lctl & PCI_PCIE_LCSR_ASPM_L1) ? "En" : "Dis",
	    sc->sc_ltr_enabled ? "En" : "Dis"));
}

/*
 * Start up NIC's basic functionality after it has been reset
 * e.g. after platform boot or shutdown.
 * NOTE:  This does not load uCode nor start the embedded processor
 */
int
iwx_apm_init(struct iwx_softc *sc)
{
	int err = 0;
	uint32_t ready;

	/*
	 * Disable L0s without affecting L1;
	 *  don't wait for ICH L0s (ICH bug W/A)
	 */
	IWX_SETBITS(sc, IWX_CSR_GIO_CHICKEN_BITS,
	    IWX_CSR_GIO_CHICKEN_BITS_REG_BIT_L1A_NO_L0S_RX);

	/* Set FH wait threshold to maximum (HW error during stress W/A) */
	IWX_SETBITS(sc, IWX_CSR_DBG_HPET_MEM_REG, IWX_CSR_DBG_HPET_MEM_REG_VAL);

	/*
	 * Enable HAP INTA (interrupt from management bus) to
	 * wake device's PCI Express link L1a -> L0s
	 */
	IWX_SETBITS(sc, IWX_CSR_HW_IF_CONFIG_REG,
	    IWX_CSR_HW_IF_CONFIG_REG_BIT_HAP_WAKE_L1A);

	iwx_apm_config(sc);

	/*
	 * Set "initialization complete" bit to move adapter from
	 * D0U* --> D0A* (powered-up active) state.
	 */
	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_BZ) {
		IWX_SETBITS(sc, IWX_CSR_GP_CNTRL,
		    IWX_CSR_GP_CNTRL_REG_FLAG_MAC_CLOCK_READY |
		    IWX_CSR_GP_CNTRL_REG_FLAG_MAC_INIT);
		ready = IWX_CSR_GP_CNTRL_REG_FLAG_MAC_STATUS;
	} else {
		IWX_SETBITS(sc, IWX_CSR_GP_CNTRL,
		    IWX_CSR_GP_CNTRL_REG_FLAG_INIT_DONE);
		ready = IWX_CSR_GP_CNTRL_REG_FLAG_MAC_CLOCK_READY;
	}

	/*
	 * Wait for clock stabilization; once stabilized, access to
	 * device-internal resources is supported, e.g. iwx_write_prph()
	 * and accesses to uCode SRAM.
	 */
	if (!iwx_poll_bit(sc, IWX_CSR_GP_CNTRL, ready, ready, 25000)) {
		printf("%s: timeout waiting for clock stabilization\n",
		    device_xname(sc->sc_dev));
		err = ETIMEDOUT;
		goto out;
	}
 out:
	if (err)
		printf("%s: apm init error %d\n", device_xname(sc->sc_dev), err);
	return err;
}

void
iwx_apm_stop(struct iwx_softc *sc)
{
	IWX_SETBITS(sc, IWX_CSR_DBG_LINK_PWR_MGMT_REG,
	    IWX_CSR_RESET_LINK_PWR_MGMT_DISABLED);
	IWX_SETBITS(sc, IWX_CSR_HW_IF_CONFIG_REG,
	    IWX_CSR_HW_IF_CONFIG_REG_PREPARE |
	    IWX_CSR_HW_IF_CONFIG_REG_ENABLE_PME);
	DELAY(1000);
	IWX_CLRBITS(sc, IWX_CSR_DBG_LINK_PWR_MGMT_REG,
	    IWX_CSR_RESET_LINK_PWR_MGMT_DISABLED);
	DELAY(5000);

	/* stop device's busmaster DMA activity */
	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_BZ) {
		IWX_SETBITS(sc, IWX_CSR_GP_CNTRL,
		    IWX_CSR_GP_CNTRL_REG_FLAG_BUS_MASTER_DISABLE_REQ);

		if (!iwx_poll_bit(sc, IWX_CSR_GP_CNTRL,
		    IWX_CSR_GP_CNTRL_REG_FLAG_BUS_MASTER_DISABLE_STATUS,
		    IWX_CSR_GP_CNTRL_REG_FLAG_BUS_MASTER_DISABLE_STATUS, 5000))
			printf("%s: timeout waiting for master\n", device_xname(sc->sc_dev));

		DELAY(20000);
	} else {
		IWX_SETBITS(sc, IWX_CSR_RESET,
		    IWX_CSR_RESET_REG_FLAG_STOP_MASTER);

		if (!iwx_poll_bit(sc, IWX_CSR_RESET,
		    IWX_CSR_RESET_REG_FLAG_MASTER_DISABLED,
		    IWX_CSR_RESET_REG_FLAG_MASTER_DISABLED, 100))
			printf("%s: timeout waiting for master\n", device_xname(sc->sc_dev));
	}

	/*
	 * Clear "initialization complete" bit to move adapter from
	 * D0A* (powered-up Active) --> D0U* (Uninitialized) state.
	 */
	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_BZ) {
		IWX_CLRBITS(sc, IWX_CSR_GP_CNTRL,
		    IWX_CSR_GP_CNTRL_REG_FLAG_MAC_INIT);
	} else {
		IWX_CLRBITS(sc, IWX_CSR_GP_CNTRL,
		    IWX_CSR_GP_CNTRL_REG_FLAG_INIT_DONE);
	}
}

void
iwx_init_msix_hw(struct iwx_softc *sc)
{
	iwx_conf_msix_hw(sc, 0);

	if (!sc->sc_msix)
		return;

	sc->sc_fh_init_mask = ~IWX_READ(sc, IWX_CSR_MSIX_FH_INT_MASK_AD);
	sc->sc_fh_mask = sc->sc_fh_init_mask;
	sc->sc_hw_init_mask = ~IWX_READ(sc, IWX_CSR_MSIX_HW_INT_MASK_AD);
	sc->sc_hw_mask = sc->sc_hw_init_mask;
}

void
iwx_conf_msix_hw(struct iwx_softc *sc, int stopped)
{
	int vector = 0;

	if (!sc->sc_msix) {
		/* Newer chips default to MSIX. */
		if (!stopped && iwx_nic_lock(sc)) {
			iwx_write_umac_prph(sc, IWX_UREG_CHICK,
			    IWX_UREG_CHICK_MSI_ENABLE);
			iwx_nic_unlock(sc);
		}
		return;
	}

	if (!stopped && iwx_nic_lock(sc)) {
		iwx_write_umac_prph(sc, IWX_UREG_CHICK,
		    IWX_UREG_CHICK_MSIX_ENABLE);
		iwx_nic_unlock(sc);
	}

	/* Disable all interrupts */
	IWX_WRITE(sc, IWX_CSR_MSIX_FH_INT_MASK_AD, ~0);
	IWX_WRITE(sc, IWX_CSR_MSIX_HW_INT_MASK_AD, ~0);

	/* Map fallback-queue (command/mgmt) to a single vector */
	IWX_WRITE_1(sc, IWX_CSR_MSIX_RX_IVAR(0),
	    vector | IWX_MSIX_NON_AUTO_CLEAR_CAUSE);
	/* Map RSS queue (data) to the same vector */
	IWX_WRITE_1(sc, IWX_CSR_MSIX_RX_IVAR(1),
	    vector | IWX_MSIX_NON_AUTO_CLEAR_CAUSE);

	/* Enable the RX queues cause interrupts */
	IWX_CLRBITS(sc, IWX_CSR_MSIX_FH_INT_MASK_AD,
	    IWX_MSIX_FH_INT_CAUSES_Q0 | IWX_MSIX_FH_INT_CAUSES_Q1);

	/* Map non-RX causes to the same vector */
	IWX_WRITE_1(sc, IWX_CSR_MSIX_IVAR(IWX_MSIX_IVAR_CAUSE_D2S_CH0_NUM),
	    vector | IWX_MSIX_NON_AUTO_CLEAR_CAUSE);
	IWX_WRITE_1(sc, IWX_CSR_MSIX_IVAR(IWX_MSIX_IVAR_CAUSE_D2S_CH1_NUM),
	    vector | IWX_MSIX_NON_AUTO_CLEAR_CAUSE);
	IWX_WRITE_1(sc, IWX_CSR_MSIX_IVAR(IWX_MSIX_IVAR_CAUSE_S2D),
	    vector | IWX_MSIX_NON_AUTO_CLEAR_CAUSE);
	IWX_WRITE_1(sc, IWX_CSR_MSIX_IVAR(IWX_MSIX_IVAR_CAUSE_FH_ERR),
	    vector | IWX_MSIX_NON_AUTO_CLEAR_CAUSE);
	IWX_WRITE_1(sc, IWX_CSR_MSIX_IVAR(IWX_MSIX_IVAR_CAUSE_REG_ALIVE),
	    vector | IWX_MSIX_NON_AUTO_CLEAR_CAUSE);
	IWX_WRITE_1(sc, IWX_CSR_MSIX_IVAR(IWX_MSIX_IVAR_CAUSE_REG_WAKEUP),
	    vector | IWX_MSIX_NON_AUTO_CLEAR_CAUSE);
	IWX_WRITE_1(sc, IWX_CSR_MSIX_IVAR(IWX_MSIX_IVAR_CAUSE_REG_RESET_DONE),
	    vector | IWX_MSIX_NON_AUTO_CLEAR_CAUSE);
	IWX_WRITE_1(sc, IWX_CSR_MSIX_IVAR(IWX_MSIX_IVAR_CAUSE_REG_CT_KILL),
	    vector | IWX_MSIX_NON_AUTO_CLEAR_CAUSE);
	IWX_WRITE_1(sc, IWX_CSR_MSIX_IVAR(IWX_MSIX_IVAR_CAUSE_REG_RF_KILL),
	    vector | IWX_MSIX_NON_AUTO_CLEAR_CAUSE);
	IWX_WRITE_1(sc, IWX_CSR_MSIX_IVAR(IWX_MSIX_IVAR_CAUSE_REG_PERIODIC),
	    vector | IWX_MSIX_NON_AUTO_CLEAR_CAUSE);
	IWX_WRITE_1(sc, IWX_CSR_MSIX_IVAR(IWX_MSIX_IVAR_CAUSE_REG_SW_ERR),
	    vector | IWX_MSIX_NON_AUTO_CLEAR_CAUSE);
	IWX_WRITE_1(sc, IWX_CSR_MSIX_IVAR(IWX_MSIX_IVAR_CAUSE_REG_SW_ERR_V2),
	    vector | IWX_MSIX_NON_AUTO_CLEAR_CAUSE);
	IWX_WRITE_1(sc, IWX_CSR_MSIX_IVAR(IWX_MSIX_IVAR_CAUSE_REG_SCD),
	    vector | IWX_MSIX_NON_AUTO_CLEAR_CAUSE);
	IWX_WRITE_1(sc, IWX_CSR_MSIX_IVAR(IWX_MSIX_IVAR_CAUSE_REG_FH_TX),
	    vector | IWX_MSIX_NON_AUTO_CLEAR_CAUSE);
	IWX_WRITE_1(sc, IWX_CSR_MSIX_IVAR(IWX_MSIX_IVAR_CAUSE_REG_HW_ERR),
	    vector | IWX_MSIX_NON_AUTO_CLEAR_CAUSE);
	IWX_WRITE_1(sc, IWX_CSR_MSIX_IVAR(IWX_MSIX_IVAR_CAUSE_REG_HAP),
	    vector | IWX_MSIX_NON_AUTO_CLEAR_CAUSE);

	/* Enable non-RX causes interrupts */
	IWX_CLRBITS(sc, IWX_CSR_MSIX_FH_INT_MASK_AD,
	    IWX_MSIX_FH_INT_CAUSES_D2S_CH0_NUM |
	    IWX_MSIX_FH_INT_CAUSES_D2S_CH1_NUM |
	    IWX_MSIX_FH_INT_CAUSES_S2D |
	    IWX_MSIX_FH_INT_CAUSES_FH_ERR);
	IWX_CLRBITS(sc, IWX_CSR_MSIX_HW_INT_MASK_AD,
	    IWX_MSIX_HW_INT_CAUSES_REG_ALIVE |
	    IWX_MSIX_HW_INT_CAUSES_REG_WAKEUP |
	    IWX_MSIX_HW_INT_CAUSES_REG_RESET_DONE |
	    IWX_MSIX_HW_INT_CAUSES_REG_CT_KILL |
	    IWX_MSIX_HW_INT_CAUSES_REG_RF_KILL |
	    IWX_MSIX_HW_INT_CAUSES_REG_PERIODIC |
	    IWX_MSIX_HW_INT_CAUSES_REG_SW_ERR |
	    IWX_MSIX_HW_INT_CAUSES_REG_SW_ERR_V2 |
	    IWX_MSIX_HW_INT_CAUSES_REG_SCD |
	    IWX_MSIX_HW_INT_CAUSES_REG_FH_TX |
	    IWX_MSIX_HW_INT_CAUSES_REG_HW_ERR |
	    IWX_MSIX_HW_INT_CAUSES_REG_HAP);
}

int
iwx_clear_persistence_bit(struct iwx_softc *sc)
{
	uint32_t hpm, wprot;

	hpm = iwx_read_prph_unlocked(sc, IWX_HPM_DEBUG);
	if (hpm != 0xa5a5a5a0 && (hpm & IWX_PERSISTENCE_BIT)) {
		wprot = iwx_read_prph_unlocked(sc, IWX_PREG_PRPH_WPROT_22000);
		if (wprot & IWX_PREG_WFPM_ACCESS) {
			printf("%s: cannot clear persistence bit\n",
			    device_xname(sc->sc_dev));
			return EPERM;
		}
		iwx_write_prph_unlocked(sc, IWX_HPM_DEBUG,
		    hpm & ~IWX_PERSISTENCE_BIT);
	}

	return 0;
}

void
iwx_sw_reset(struct iwx_softc *sc)
{
	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_BZ) {
		IWX_SETBITS(sc, IWX_CSR_GP_CNTRL,
		    IWX_CSR_GP_CNTRL_REG_FLAG_SW_RESET);
		DELAY(20000);
	} else {
		IWX_SETBITS(sc, IWX_CSR_RESET, IWX_CSR_RESET_REG_FLAG_SW_RESET);
		DELAY(5000);
	}
}

int
iwx_start_hw(struct iwx_softc *sc)
{
	int err;

	err = iwx_prepare_card_hw(sc);
	if (err)
		return err;

	if (sc->sc_device_family == IWX_DEVICE_FAMILY_22000) {
		err = iwx_clear_persistence_bit(sc);
		if (err)
			return err;
	}

	/* Reset the entire device */
	iwx_sw_reset(sc);

	if (sc->sc_device_family == IWX_DEVICE_FAMILY_22000 &&
	    sc->sc_integrated) {
		IWX_SETBITS(sc, IWX_CSR_GP_CNTRL,
		    IWX_CSR_GP_CNTRL_REG_FLAG_INIT_DONE);
		DELAY(20);
		if (!iwx_poll_bit(sc, IWX_CSR_GP_CNTRL,
		    IWX_CSR_GP_CNTRL_REG_FLAG_MAC_CLOCK_READY,
		    IWX_CSR_GP_CNTRL_REG_FLAG_MAC_CLOCK_READY, 25000)) {
			printf("%s: timeout waiting for clock stabilization\n",
			    device_xname(sc->sc_dev));
			return ETIMEDOUT;
		}

		err = iwx_force_power_gating(sc);
		if (err)
			return err;

		/* Reset the entire device */
		iwx_sw_reset(sc);
	}

	err = iwx_apm_init(sc);
	if (err)
		return err;

	iwx_init_msix_hw(sc);

	iwx_enable_rfkill_int(sc);
	iwx_check_rfkill(sc);

	return 0;
}

void
iwx_stop_device(struct iwx_softc *sc)
{
	int i;

	iwx_disable_interrupts(sc);
	sc->sc_flags &= ~IWX_FLAG_USE_ICT;

	iwx_disable_rx_dma(sc);
	iwx_reset_rx_ring(sc, &sc->rxq);
	for (i = 0; i < (int)nitems(sc->txq); i++)
		iwx_reset_tx_ring(sc, &sc->txq[i]);

	/* Make sure (redundant) we've released our request to stay awake */
	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_BZ) {
		IWX_CLRBITS(sc, IWX_CSR_GP_CNTRL,
		    IWX_CSR_GP_CNTRL_REG_FLAG_BZ_MAC_ACCESS_REQ);
	} else {
		IWX_CLRBITS(sc, IWX_CSR_GP_CNTRL,
		    IWX_CSR_GP_CNTRL_REG_FLAG_MAC_ACCESS_REQ);
	}
	if (sc->sc_nic_locks > 0)
		printf("%s: %d active NIC locks forcefully cleared\n",
		    device_xname(sc->sc_dev), sc->sc_nic_locks);
	sc->sc_nic_locks = 0;

	/* Stop the device, and put it in low power state */
	iwx_apm_stop(sc);

	/* Reset the on-board processor. */
	iwx_sw_reset(sc);

	/*
	 * Upon stop, the IVAR table gets erased, so msi-x won't
	 * work. This causes a bug in RF-KILL flows, since the interrupt
	 * that enables radio won't fire on the correct irq, and the
	 * driver won't be able to handle the interrupt.
	 * Configure the IVAR table again after reset.
	 */
	iwx_conf_msix_hw(sc, 1);

	/*
	 * Upon stop, the APM issues an interrupt if HW RF kill is set.
	 * Clear the interrupt again.
	 */
	iwx_disable_interrupts(sc);

	/* Even though we stop the HW we still want the RF kill interrupt. */
	iwx_enable_rfkill_int(sc);
	iwx_check_rfkill(sc);

	iwx_prepare_card_hw(sc);

	/* Paging and PNVM memory stays: iwx_dma_contig_keep(). */
}

void
iwx_nic_config(struct iwx_softc *sc)
{
	uint8_t radio_cfg_type, radio_cfg_step, radio_cfg_dash;
	uint32_t mask, val, reg_val = 0;

	radio_cfg_type = (sc->sc_fw_phy_config & IWX_FW_PHY_CFG_RADIO_TYPE) >>
	    IWX_FW_PHY_CFG_RADIO_TYPE_POS;
	radio_cfg_step = (sc->sc_fw_phy_config & IWX_FW_PHY_CFG_RADIO_STEP) >>
	    IWX_FW_PHY_CFG_RADIO_STEP_POS;
	radio_cfg_dash = (sc->sc_fw_phy_config & IWX_FW_PHY_CFG_RADIO_DASH) >>
	    IWX_FW_PHY_CFG_RADIO_DASH_POS;

	reg_val |= IWX_CSR_HW_REV_STEP(sc->sc_hw_rev) <<
	    IWX_CSR_HW_IF_CONFIG_REG_POS_MAC_STEP;
	reg_val |= IWX_CSR_HW_REV_DASH(sc->sc_hw_rev) <<
	    IWX_CSR_HW_IF_CONFIG_REG_POS_MAC_DASH;

	/* radio configuration */
	reg_val |= radio_cfg_type << IWX_CSR_HW_IF_CONFIG_REG_POS_PHY_TYPE;
	reg_val |= radio_cfg_step << IWX_CSR_HW_IF_CONFIG_REG_POS_PHY_STEP;
	reg_val |= radio_cfg_dash << IWX_CSR_HW_IF_CONFIG_REG_POS_PHY_DASH;

	mask = IWX_CSR_HW_IF_CONFIG_REG_MSK_MAC_DASH |
	    IWX_CSR_HW_IF_CONFIG_REG_MSK_MAC_STEP |
	    IWX_CSR_HW_IF_CONFIG_REG_MSK_PHY_STEP |
	    IWX_CSR_HW_IF_CONFIG_REG_MSK_PHY_DASH |
	    IWX_CSR_HW_IF_CONFIG_REG_MSK_PHY_TYPE |
	    IWX_CSR_HW_IF_CONFIG_REG_BIT_RADIO_SI |
	    IWX_CSR_HW_IF_CONFIG_REG_BIT_MAC_SI;

	val = IWX_READ(sc, IWX_CSR_HW_IF_CONFIG_REG);
	val &= ~mask;
	val |= reg_val;
	IWX_WRITE(sc, IWX_CSR_HW_IF_CONFIG_REG, val);
}

int
iwx_nic_rx_init(struct iwx_softc *sc)
{
	IWX_WRITE_1(sc, IWX_CSR_INT_COALESCING, IWX_HOST_INT_TIMEOUT_DEF);

	/*
	 * We don't configure the RFH; the firmware will do that.
	 * Rx descriptors are set when firmware sends an ALIVE interrupt.
	 */
	return 0;
}

int
iwx_nic_init(struct iwx_softc *sc)
{
	int err;

	iwx_apm_init(sc);
	if (sc->sc_device_family < IWX_DEVICE_FAMILY_AX210)
		iwx_nic_config(sc);

	err = iwx_nic_rx_init(sc);
	if (err)
		return err;

	IWX_SETBITS(sc, IWX_CSR_MAC_SHADOW_REG_CTRL, 0x800fffff);

	return 0;
}

/* Map a TID to an ieee80211_edca_ac category. */
const uint8_t iwx_tid_to_ac[IWX_MAX_TID_COUNT] = {
	EDCA_AC_BE,
	EDCA_AC_BK,
	EDCA_AC_BK,
	EDCA_AC_BE,
	EDCA_AC_VI,
	EDCA_AC_VI,
	EDCA_AC_VO,
	EDCA_AC_VO,
};

/* Map ieee80211_edca_ac categories to firmware Tx FIFO. */
const uint8_t iwx_ac_to_tx_fifo[] = {
	IWX_GEN2_EDCA_TX_FIFO_BE,
	IWX_GEN2_EDCA_TX_FIFO_BK,
	IWX_GEN2_EDCA_TX_FIFO_VI,
	IWX_GEN2_EDCA_TX_FIFO_VO,
};

const uint8_t iwx_ac_to_bz_tx_fifo[] = {
	IWX_BZ_EDCA_TX_FIFO_BE,
	IWX_BZ_EDCA_TX_FIFO_BK,
	IWX_BZ_EDCA_TX_FIFO_VI,
	IWX_BZ_EDCA_TX_FIFO_VO,
};

int
iwx_enable_txq(struct iwx_softc *sc, int sta_id, int qid, int tid,
    int num_slots)
{
	struct iwx_rx_packet *pkt;
	struct iwx_tx_queue_cfg_rsp *resp;
	struct iwx_tx_queue_cfg_cmd cmd_v0;
	struct iwx_scd_queue_cfg_cmd cmd_v3;
	struct iwx_host_cmd hcmd = {
		.flags = IWX_CMD_WANT_RESP,
		.resp_pkt_len = sizeof(*pkt) + sizeof(*resp),
	};
	struct iwx_tx_ring *ring = &sc->txq[qid];
	int err, fwqid, cmd_ver;
	uint32_t wr_idx;
	size_t resp_len;

	iwx_reset_tx_ring(sc, ring);

	cmd_ver = iwx_lookup_cmd_ver(sc, IWX_DATA_PATH_GROUP,
	    IWX_SCD_QUEUE_CONFIG_CMD);
	if (cmd_ver == 0 || cmd_ver == IWX_FW_CMD_VER_UNKNOWN) {
		memset(&cmd_v0, 0, sizeof(cmd_v0));
		cmd_v0.sta_id = sta_id;
		cmd_v0.tid = tid;
		cmd_v0.flags = htole16(IWX_TX_QUEUE_CFG_ENABLE_QUEUE);
		cmd_v0.cb_size = htole32(IWX_TFD_QUEUE_CB_SIZE(num_slots));
		cmd_v0.byte_cnt_addr = htole64(ring->bc_tbl.paddr);
		cmd_v0.tfdq_addr = htole64(ring->desc_dma.paddr);
		hcmd.id = IWX_SCD_QUEUE_CFG;
		hcmd.data[0] = &cmd_v0;
		hcmd.len[0] = sizeof(cmd_v0);
	} else if (cmd_ver == 3) {
		memset(&cmd_v3, 0, sizeof(cmd_v3));
		cmd_v3.operation = htole32(IWX_SCD_QUEUE_ADD);
		cmd_v3.u.add.tfdq_dram_addr = htole64(ring->desc_dma.paddr);
		cmd_v3.u.add.bc_dram_addr = htole64(ring->bc_tbl.paddr);
		cmd_v3.u.add.cb_size = htole32(IWX_TFD_QUEUE_CB_SIZE(num_slots));
		cmd_v3.u.add.flags = htole32(0);
		cmd_v3.u.add.sta_mask = htole32(1 << sta_id);
		cmd_v3.u.add.tid = tid;
		hcmd.id = IWX_WIDE_ID(IWX_DATA_PATH_GROUP,
		    IWX_SCD_QUEUE_CONFIG_CMD);
		hcmd.data[0] = &cmd_v3;
		hcmd.len[0] = sizeof(cmd_v3);
	} else {
		printf("%s: unsupported SCD_QUEUE_CFG command version %d\n",
		    device_xname(sc->sc_dev), cmd_ver);
		return ENOTSUP;
	}

	err = iwx_send_cmd(sc, &hcmd);
	if (err)
		return err;

	pkt = hcmd.resp_pkt;
	if (!pkt || (pkt->hdr.flags & IWX_CMD_FAILED_MSK)) {
		err = EIO;
		goto out;
	}

	resp_len = iwx_rx_packet_payload_len(pkt);
	if (resp_len != sizeof(*resp)) {
		err = EIO;
		goto out;
	}

	resp = (void *)pkt->data;
	fwqid = le16toh(resp->queue_number);
	wr_idx = le16toh(resp->write_pointer);

	/* Unlike iwlwifi, we do not support dynamic queue ID assignment. */
	if (fwqid != qid) {
		err = EIO;
		goto out;
	}

	if (wr_idx != (uint32_t)ring->cur_hw) {
		err = EIO;
		goto out;
	}

	sc->qenablemsk |= (1 << qid);
	ring->tid = tid;
out:
	iwx_free_resp(sc, &hcmd);
	return err;
}

int
iwx_disable_txq(struct iwx_softc *sc, int sta_id, int qid, uint8_t tid)
{
	struct iwx_rx_packet *pkt;
	struct iwx_tx_queue_cfg_rsp *resp;
	struct iwx_tx_queue_cfg_cmd cmd_v0;
	struct iwx_scd_queue_cfg_cmd cmd_v3;
	struct iwx_host_cmd hcmd = {
		.flags = IWX_CMD_WANT_RESP,
		.resp_pkt_len = sizeof(*pkt) + sizeof(*resp),
	};
	struct iwx_tx_ring *ring = &sc->txq[qid];
	int err, cmd_ver;

	cmd_ver = iwx_lookup_cmd_ver(sc, IWX_DATA_PATH_GROUP,
	    IWX_SCD_QUEUE_CONFIG_CMD);
	if (cmd_ver == 0 || cmd_ver == IWX_FW_CMD_VER_UNKNOWN) {
		memset(&cmd_v0, 0, sizeof(cmd_v0));
		cmd_v0.sta_id = sta_id;
		cmd_v0.tid = tid;
		cmd_v0.flags = htole16(0); /* clear "queue enabled" flag */
		cmd_v0.cb_size = htole32(0);
		cmd_v0.byte_cnt_addr = htole64(0);
		cmd_v0.tfdq_addr = htole64(0);
		hcmd.id = IWX_SCD_QUEUE_CFG;
		hcmd.data[0] = &cmd_v0;
		hcmd.len[0] = sizeof(cmd_v0);
	} else if (cmd_ver == 3) {
		memset(&cmd_v3, 0, sizeof(cmd_v3));
		cmd_v3.operation = htole32(IWX_SCD_QUEUE_REMOVE);
		cmd_v3.u.remove.sta_mask = htole32(1 << sta_id);
		cmd_v3.u.remove.tid = tid;
		hcmd.id = IWX_WIDE_ID(IWX_DATA_PATH_GROUP,
		    IWX_SCD_QUEUE_CONFIG_CMD);
		hcmd.data[0] = &cmd_v3;
		hcmd.len[0] = sizeof(cmd_v3);
	} else {
		printf("%s: unsupported SCD_QUEUE_CFG command version %d\n",
		    device_xname(sc->sc_dev), cmd_ver);
		return ENOTSUP;
	}

	err = iwx_send_cmd(sc, &hcmd);
	if (err)
		return err;

	pkt = hcmd.resp_pkt;
	if (!pkt || (pkt->hdr.flags & IWX_CMD_FAILED_MSK)) {
		err = EIO;
		goto out;
	}

	sc->qenablemsk &= ~(1 << qid);
	iwx_reset_tx_ring(sc, ring);
	iwx_clear_oactive(sc, ring);
out:
	iwx_free_resp(sc, &hcmd);
	return err;
}

void
iwx_post_alive(struct iwx_softc *sc)
{
	int txcmd_ver;

	iwx_ict_reset(sc);

	txcmd_ver = iwx_lookup_notif_ver(sc, IWX_LONG_GROUP, IWX_TX_CMD) ;
	if (txcmd_ver != IWX_FW_CMD_VER_UNKNOWN && txcmd_ver > 6)
		sc->sc_rate_n_flags_version = 2;
	else
		sc->sc_rate_n_flags_version = 1;

}

int
iwx_schedule_session_protection(struct iwx_softc *sc, struct iwx_node *in,
    uint32_t duration_tu)
{
	struct iwx_session_prot_cmd cmd = {
		.id_and_color = htole32(IWX_FW_CMD_ID_AND_COLOR(in->in_id,
		    in->in_color)),
		.action = htole32(IWX_FW_CTXT_ACTION_ADD),
		.conf_id = htole32(IWX_SESSION_PROTECT_CONF_ASSOC),
		.duration_tu = htole32(duration_tu),
	};
	uint32_t cmd_id;
	int err;

	cmd_id = iwx_cmd_id(IWX_SESSION_PROTECTION_CMD, IWX_MAC_CONF_GROUP, 0);
	err = iwx_send_cmd_pdu(sc, cmd_id, 0, sizeof(cmd), &cmd);
	if (!err)
		sc->sc_flags |= IWX_FLAG_TE_ACTIVE;
	return err;
}

void
iwx_unprotect_session(struct iwx_softc *sc, struct iwx_node *in)
{
	struct iwx_session_prot_cmd cmd = {
		.id_and_color = htole32(IWX_FW_CMD_ID_AND_COLOR(in->in_id,
		    in->in_color)),
		.action = htole32(IWX_FW_CTXT_ACTION_REMOVE),
		.conf_id = htole32(IWX_SESSION_PROTECT_CONF_ASSOC),
		.duration_tu = 0,
	};
	uint32_t cmd_id;

	/* Do nothing if the time event has already ended. */
	if ((sc->sc_flags & IWX_FLAG_TE_ACTIVE) == 0)
		return;

	cmd_id = iwx_cmd_id(IWX_SESSION_PROTECTION_CMD, IWX_MAC_CONF_GROUP, 0);
	if (iwx_send_cmd_pdu(sc, cmd_id, 0, sizeof(cmd), &cmd) == 0)
		sc->sc_flags &= ~IWX_FLAG_TE_ACTIVE;
}

/*
 * NVM read access and content parsing.  We do not support
 * external NVM or writing NVM.
 */

uint8_t
iwx_fw_valid_tx_ant(struct iwx_softc *sc)
{
	uint8_t tx_ant;

	tx_ant = ((sc->sc_fw_phy_config & IWX_FW_PHY_CFG_TX_CHAIN)
	    >> IWX_FW_PHY_CFG_TX_CHAIN_POS);

	if (sc->sc_nvm.valid_tx_ant)
		tx_ant &= sc->sc_nvm.valid_tx_ant;

	return tx_ant;
}

uint8_t
iwx_fw_valid_rx_ant(struct iwx_softc *sc)
{
	uint8_t rx_ant;

	rx_ant = ((sc->sc_fw_phy_config & IWX_FW_PHY_CFG_RX_CHAIN)
	    >> IWX_FW_PHY_CFG_RX_CHAIN_POS);

	if (sc->sc_nvm.valid_rx_ant)
		rx_ant &= sc->sc_nvm.valid_rx_ant;

	return rx_ant;
}

int
iwx_fw_num_ant(uint8_t ant)
{
	return !!(ant & IWX_ANT_A) + !!(ant & IWX_ANT_B) +
	    !!(ant & IWX_ANT_C);
}

void
iwx_init_channel_map(struct iwx_softc *sc, uint16_t *channel_profile_v3,
    uint32_t *channel_profile_v4, int nchan_profile)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_nvm_data *data = &sc->sc_nvm;
	int ch_idx;
	struct ieee80211_channel *channel;
	uint32_t ch_flags;
	int is_5ghz;
	int flags, hw_value;
	int nchan;
	const uint8_t *nvm_channels;

	if (sc->sc_uhb_supported) {
		nchan = nitems(iwx_nvm_channels_uhb);
		nvm_channels = iwx_nvm_channels_uhb;
	} else {
		nchan = nitems(iwx_nvm_channels_8000);
		nvm_channels = iwx_nvm_channels_8000;
	}

	for (ch_idx = 0; ch_idx < nchan && ch_idx < nchan_profile; ch_idx++) {
		if (channel_profile_v4)
			ch_flags = le32_to_cpup(channel_profile_v4 + ch_idx);
		else
			ch_flags = le16_to_cpup(channel_profile_v3 + ch_idx);

		/* net80211 cannot handle 6 GHz channel numbers yet */
		if (ch_idx >= IWX_NUM_2GHZ_CHANNELS + IWX_NUM_5GHZ_CHANNELS)
			break;

		is_5ghz = ch_idx >= IWX_NUM_2GHZ_CHANNELS;
		if (is_5ghz && !data->sku_cap_band_52GHz_enable)
			ch_flags &= ~IWX_NVM_CHANNEL_VALID;

		hw_value = nvm_channels[ch_idx];
		channel = &ic->ic_channels[hw_value];

		if (!(ch_flags & IWX_NVM_CHANNEL_VALID)) {
			channel->ic_freq = 0;
			channel->ic_flags = 0;
			sc->sc_chflags[hw_value] = 0;
			continue;
		}

		if (!is_5ghz) {
			flags = IEEE80211_CHAN_2GHZ;
			channel->ic_flags
			    = IEEE80211_CHAN_CCK
			    | IEEE80211_CHAN_OFDM
			    | IEEE80211_CHAN_DYN
			    | IEEE80211_CHAN_2GHZ;
		} else {
			flags = IEEE80211_CHAN_5GHZ;
			channel->ic_flags =
			    IEEE80211_CHAN_A;
		}
		channel->ic_freq = ieee80211_ieee2mhz(hw_value, flags);
		sc->sc_chflags[hw_value] = ch_flags;

		if (!(ch_flags & IWX_NVM_CHANNEL_ACTIVE))
			channel->ic_flags |= IEEE80211_CHAN_PASSIVE;
	}
}

int
iwx_mimo_enabled(struct iwx_softc *sc)
{
	/* OpenBSD also honours IEEE80211_F_NOMIMO; NetBSD has no such flag. */
	return !sc->sc_nvm.sku_cap_mimo_disable;
}

/*
 * Whether the firmware's MAC and rate scaling commands are versions whose
 * EHT fields this driver knows: MAC_CONFIG 2 to 4, TLC_MNG_CONFIG 4.
 */
int
iwx_eht_cmds_known(struct iwx_softc *sc)
{
	int mac = iwx_lookup_cmd_ver(sc, IWX_MAC_CONF_GROUP,
	    IWX_MAC_CONFIG_CMD);

	return mac >= 2 && mac <= 4 &&
	    iwx_lookup_cmd_ver(sc, IWX_DATA_PATH_GROUP,
	    IWX_TLC_MNG_CONFIG_CMD) == 4;
}
#if defined(IWX_HT) /* iwx_setup_ht_rates */

void
iwx_setup_ht_rates(struct iwx_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	uint8_t rx_ant;

	/* TX is supported with the same MCS as RX. */
	ic->ic_tx_mcs_set = IEEE80211_TX_MCS_SET_DEFINED;

	memset(ic->ic_sup_mcs, 0, sizeof(ic->ic_sup_mcs));
	ic->ic_sup_mcs[0] = 0xff;		/* MCS 0-7 */

	ic->ic_htcaps &= ~(IEEE80211_HTCAP_TXSTBC |
	    IEEE80211_HTCAP_RXSTBC_MASK);
	ic->ic_htcaps |= (1 << IEEE80211_HTCAP_RXSTBC_SHIFT);

	if (iwx_fw_num_ant(iwx_fw_valid_tx_ant(sc)) > 1)
		ic->ic_htcaps |= IEEE80211_HTCAP_TXSTBC;

	if (!iwx_mimo_enabled(sc))
		return;

	rx_ant = iwx_fw_valid_rx_ant(sc);
	if ((rx_ant & IWX_ANT_AB) == IWX_ANT_AB ||
	    (rx_ant & IWX_ANT_BC) == IWX_ANT_BC)
		ic->ic_sup_mcs[1] = 0xff;	/* MCS 8-15 */
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_setup_vht_rates */

void
iwx_setup_vht_rates(struct iwx_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	uint8_t rx_ant = iwx_fw_valid_rx_ant(sc);
	uint8_t tx_ant = iwx_fw_valid_tx_ant(sc);
	int num_rx_ant = iwx_fw_num_ant(rx_ant);
	int num_tx_ant = iwx_fw_num_ant(tx_ant);
	int n;

	if (!iwx_mimo_enabled(sc)) {
		num_rx_ant = 1;
		num_tx_ant = 1;
	}

	ic->ic_vhtcaps &= ~(IEEE80211_VHTCAP_RX_ANT_PATTERN |
	    IEEE80211_VHTCAP_TX_ANT_PATTERN |
	    IEEE80211_VHTCAP_TX_STBC |
	    IEEE80211_VHTCAP_RX_STBC_SS_MASK);
	ic->ic_vhtcaps |= (1 << IEEE80211_VHTCAP_RX_STBC_SS_SHIFT);

	if (num_rx_ant == 1)
		ic->ic_vhtcaps |= IEEE80211_VHTCAP_RX_ANT_PATTERN;
	if (num_tx_ant > 1)
		ic->ic_vhtcaps |= IEEE80211_VHTCAP_TX_STBC;
	else
		ic->ic_vhtcaps |= IEEE80211_VHTCAP_TX_ANT_PATTERN;

	ic->ic_vht_rxmcs = (IEEE80211_VHT_MCS_0_9 <<
	    IEEE80211_VHT_MCS_FOR_SS_SHIFT(1));

	if (iwx_mimo_enabled(sc) &&
	    ((rx_ant & IWX_ANT_AB) == IWX_ANT_AB ||
	    (rx_ant & IWX_ANT_BC) == IWX_ANT_BC)) {
		ic->ic_vht_rxmcs |= (IEEE80211_VHT_MCS_0_9 <<
		    IEEE80211_VHT_MCS_FOR_SS_SHIFT(2));
	} else {
		ic->ic_vht_rxmcs |= (IEEE80211_VHT_MCS_SS_NOT_SUPP <<
		    IEEE80211_VHT_MCS_FOR_SS_SHIFT(2));
	}

	for (n = 3; n <= IEEE80211_VHT_NUM_SS; n++) {
		ic->ic_vht_rxmcs |= (IEEE80211_VHT_MCS_SS_NOT_SUPP <<
		    IEEE80211_VHT_MCS_FOR_SS_SHIFT(n));
	}

	ic->ic_vht_txmcs = ic->ic_vht_rxmcs;
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_init_reorder_buffer */

void
iwx_init_reorder_buffer(struct iwx_reorder_buffer *reorder_buf,
    uint16_t ssn, uint16_t buf_size)
{
	reorder_buf->head_sn = ssn;
	reorder_buf->num_stored = 0;
	reorder_buf->buf_size = buf_size;
	reorder_buf->valid = 0;
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_clear_reorder_buffer */

void
iwx_clear_reorder_buffer(struct iwx_softc *sc, struct iwx_rxba_data *rxba)
{
	int i;
	struct iwx_reorder_buffer *reorder_buf = &rxba->reorder_buf;
	struct iwx_reorder_buf_entry *entry;

	for (i = 0; i < reorder_buf->buf_size; i++) {
		entry = &rxba->entries[i];
		ml_purge(&entry->frames);
	}

	timerclear(&rxba->last_rx);
	timeout_del(&rxba->session_timer);
	rxba->baid = IWX_RX_REORDER_DATA_INVALID_BAID;
}
#endif /* IWX_HT */

#define RX_REORDER_BUF_TIMEOUT_MQ_USEC (100000ULL)
#if defined(IWX_HT) /* iwx_rx_ba_session_expired */

void
iwx_rx_ba_session_expired(void *arg)
{
	struct iwx_rxba_data *rxba = arg;
	struct iwx_softc *sc = rxba->sc;
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_node *ni = ic->ic_bss;
	struct timeval now, timeout, expiry;
	int s;

	s = splnet();
	if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) == 0 &&
	    ic->ic_state == IEEE80211_S_RUN &&
	    rxba->baid != IWX_RX_REORDER_DATA_INVALID_BAID) {
		getmicrouptime(&now);
		USEC_TO_TIMEVAL(RX_REORDER_BUF_TIMEOUT_MQ_USEC, &timeout);
		timeradd(&rxba->last_rx, &timeout, &expiry);
		if (timercmp(&now, &expiry, <)) {
			timeout_add_usec(&rxba->session_timer, rxba->timeout);
		} else {
			ic->ic_stats.is_ht_rx_ba_timeout++;
			ieee80211_delba_request(ic, ni,
			    IEEE80211_REASON_TIMEOUT, 0, rxba->tid);
		}
	}
	splx(s);
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_rx_bar_frame_release */

void
iwx_rx_bar_frame_release(struct iwx_softc *sc, struct iwx_rx_packet *pkt,
    struct mbuf_list *ml)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_node *ni = ic->ic_bss;
	struct iwx_bar_frame_release *release = (void *)pkt->data;
	struct iwx_reorder_buffer *buf;
	struct iwx_rxba_data *rxba;
	unsigned int baid, nssn, sta_id, tid;

	if (iwx_rx_packet_payload_len(pkt) < sizeof(*release))
		return;

	baid = (le32toh(release->ba_info) & IWX_BAR_FRAME_RELEASE_BAID_MASK) >>
	    IWX_BAR_FRAME_RELEASE_BAID_SHIFT;
	if (baid == IWX_RX_REORDER_DATA_INVALID_BAID ||
	    baid >= nitems(sc->sc_rxba_data))
		return;

	rxba = &sc->sc_rxba_data[baid];
	if (rxba->baid == IWX_RX_REORDER_DATA_INVALID_BAID)
		return;

	tid = le32toh(release->sta_tid) & IWX_BAR_FRAME_RELEASE_TID_MASK;
	sta_id = (le32toh(release->sta_tid) &
	    IWX_BAR_FRAME_RELEASE_STA_MASK) >> IWX_BAR_FRAME_RELEASE_STA_SHIFT;
	if (tid != rxba->tid || rxba->sta_id != IWX_STATION_ID)
		return;

	nssn = le32toh(release->ba_info) & IWX_BAR_FRAME_RELEASE_NSSN_MASK;
	buf = &rxba->reorder_buf;
	iwx_release_frames(sc, ni, rxba, buf, nssn, ml);
}
#endif /* IWX_HT */

#define IWX_MAX_RX_BA_SESSIONS 16
#if defined(IWX_HT) /* iwx_find_rxba_data */

struct iwx_rxba_data *
iwx_find_rxba_data(struct iwx_softc *sc, uint8_t tid)
{
	int i;

	for (i = 0; i < nitems(sc->sc_rxba_data); i++) {
		if (sc->sc_rxba_data[i].baid ==
		    IWX_RX_REORDER_DATA_INVALID_BAID)
			continue;
		if (sc->sc_rxba_data[i].tid == tid)
			return &sc->sc_rxba_data[i];
	}

	return NULL;
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_sta_rx_agg_baid_cfg_cmd */

int
iwx_sta_rx_agg_baid_cfg_cmd(struct iwx_softc *sc, struct ieee80211_node *ni,
    uint8_t tid, uint16_t ssn, uint16_t winsize, int timeout_val, int start,
    uint8_t *baid)
{
	struct iwx_rx_baid_cfg_cmd cmd;
	uint32_t new_baid = 0;
	int err;

	splassert(IPL_NET);

	memset(&cmd, 0, sizeof(cmd));

	if (start) {
		cmd.action = IWX_RX_BAID_ACTION_ADD;
		cmd.alloc.sta_id_mask = htole32(1 << IWX_STATION_ID);
		cmd.alloc.tid = tid;
		cmd.alloc.ssn = htole16(ssn);
		cmd.alloc.win_size = htole16(winsize);
	} else {
		struct iwx_rxba_data *rxba;

		rxba = iwx_find_rxba_data(sc, tid);
		if (rxba == NULL)
			return ENOENT;
		*baid = rxba->baid;

		cmd.action = IWX_RX_BAID_ACTION_REMOVE;
		if (iwx_lookup_cmd_ver(sc, IWX_DATA_PATH_GROUP,
		    IWX_RX_BAID_ALLOCATION_CONFIG_CMD) == 1) {
			cmd.remove_v1.baid = rxba->baid;
		} else {
			cmd.remove.sta_id_mask = htole32(1 << IWX_STATION_ID);
			cmd.remove.tid = tid;
		}
	}

	err = iwx_send_cmd_pdu_status(sc, IWX_WIDE_ID(IWX_DATA_PATH_GROUP,
	    IWX_RX_BAID_ALLOCATION_CONFIG_CMD), sizeof(cmd), &cmd, &new_baid);
	if (err)
		return err;

	if (start) {
		if (new_baid >= nitems(sc->sc_rxba_data))
			return ERANGE;
		*baid = new_baid;
	}

	return 0;
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_sta_rx_agg_sta_cmd */

int
iwx_sta_rx_agg_sta_cmd(struct iwx_softc *sc, struct ieee80211_node *ni,
    uint8_t tid, uint16_t ssn, uint16_t winsize, int timeout_val, int start,
    uint8_t *baid)
{
	struct iwx_add_sta_cmd cmd;
	struct iwx_node *in = (void *)ni;
	int err;
	uint32_t status;

	splassert(IPL_NET);

	memset(&cmd, 0, sizeof(cmd));

	cmd.sta_id = IWX_STATION_ID;
	cmd.mac_id_n_color
	    = htole32(IWX_FW_CMD_ID_AND_COLOR(in->in_id, in->in_color));
	cmd.add_modify = IWX_STA_MODE_MODIFY;

	if (start) {
		cmd.add_immediate_ba_tid = (uint8_t)tid;
		cmd.add_immediate_ba_ssn = htole16(ssn);
		cmd.rx_ba_window = htole16(winsize);
	} else {
		struct iwx_rxba_data *rxba;

		rxba = iwx_find_rxba_data(sc, tid);
		if (rxba == NULL)
			return ENOENT;
		*baid = rxba->baid;

		cmd.remove_immediate_ba_tid = (uint8_t)tid;
	}
	cmd.modify_mask = start ? IWX_STA_MODIFY_ADD_BA_TID :
	    IWX_STA_MODIFY_REMOVE_BA_TID;

	status = IWX_ADD_STA_SUCCESS;
	err = iwx_send_cmd_pdu_status(sc, IWX_ADD_STA, sizeof(cmd), &cmd,
	    &status);
	if (err)
		return err;

	if ((status & IWX_ADD_STA_STATUS_MASK) != IWX_ADD_STA_SUCCESS)
		return EIO;

	if (!(status & IWX_ADD_STA_BAID_VALID_MASK))
		return EINVAL;

	if (start) {
		*baid = (status & IWX_ADD_STA_BAID_MASK) >>
		    IWX_ADD_STA_BAID_SHIFT;
		if (*baid == IWX_RX_REORDER_DATA_INVALID_BAID ||
		    *baid >= nitems(sc->sc_rxba_data))
			return ERANGE;
	}

	return 0;
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_sta_rx_agg */

void
iwx_sta_rx_agg(struct iwx_softc *sc, struct ieee80211_node *ni, uint8_t tid,
    uint16_t ssn, uint16_t winsize, int timeout_val, int start)
{
	struct ieee80211com *ic = &sc->sc_ic;
	int err, s;
	struct iwx_rxba_data *rxba = NULL;
	uint8_t baid = 0;

	s = splnet();

	if (start && sc->sc_rx_ba_sessions >= IWX_MAX_RX_BA_SESSIONS) {
		ieee80211_addba_req_refuse(ic, ni, tid);
		splx(s);
		return;
	}

	if (isset(sc->sc_enabled_capa, IWX_UCODE_TLV_CAPA_BAID_ML_SUPPORT)) {
		err = iwx_sta_rx_agg_baid_cfg_cmd(sc, ni, tid, ssn, winsize,
		    timeout_val, start, &baid);
	} else {
		err = iwx_sta_rx_agg_sta_cmd(sc, ni, tid, ssn, winsize,
		    timeout_val, start, &baid);
	}
	if (err) {
		ieee80211_addba_req_refuse(ic, ni, tid);
		splx(s);
		return;
	}

	rxba = &sc->sc_rxba_data[baid];

	/* Deaggregation is done in hardware. */
	if (start) {
		if (rxba->baid != IWX_RX_REORDER_DATA_INVALID_BAID) {
			ieee80211_addba_req_refuse(ic, ni, tid);
			splx(s);
			return;
		}
		rxba->sta_id = IWX_STATION_ID;
		rxba->tid = tid;
		rxba->baid = baid;
		rxba->timeout = timeout_val;
		getmicrouptime(&rxba->last_rx);
		iwx_init_reorder_buffer(&rxba->reorder_buf, ssn,
		    winsize);
		if (timeout_val != 0) {
			struct ieee80211_rx_ba *ba;
			timeout_add_usec(&rxba->session_timer,
			    timeout_val);
			/* XXX disable net80211's BA timeout handler */
			ba = &ni->ni_rx_ba[tid];
			ba->ba_timeout_val = 0;
		}
	} else
		iwx_clear_reorder_buffer(sc, rxba);

	if (start) {
		sc->sc_rx_ba_sessions++;
		ieee80211_addba_req_accept(ic, ni, tid);
	} else if (sc->sc_rx_ba_sessions > 0)
		sc->sc_rx_ba_sessions--;

	splx(s);
}
#endif /* IWX_HT */

void
iwx_mac_ctxt_task(void *arg)
{
	struct iwx_softc *sc = arg;
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_node *in = (void *)ic->ic_bss;
	int err, s = splnet();

	/* ns_nstate changes as soon as a new state is requested. */
	if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) ||
	    ic->ic_state != IEEE80211_S_RUN ||
	    sc->ns_nstate != IEEE80211_S_RUN) {
		refcnt_rele_wake(&sc->task_refs);
		splx(s);
		return;
	}

	err = iwx_mac_ctxt_cmd(sc, in, IWX_FW_CTXT_ACTION_MODIFY, 1);
	if (err)
		printf("%s: failed to update MAC\n", device_xname(sc->sc_dev));

	iwx_unprotect_session(sc, in);

	refcnt_rele_wake(&sc->task_refs);
	splx(s);
}

void
iwx_phy_ctxt_task(void *arg)
{
	struct iwx_softc *sc = arg;
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_node *in = (void *)ic->ic_bss;
	uint8_t chains, sco, vht_chan_width;
	int err, s = splnet();

	if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) ||
	    ic->ic_state != IEEE80211_S_RUN ||
	    in->in_phyctxt == NULL) {
		refcnt_rele_wake(&sc->task_refs);
		splx(s);
		return;
	}

	chains = iwx_mimo_enabled(sc) ? 2 : 1;
	sco = in->in_ht ? in->in_htc.sco : IEEE80211_HTOP0_SCO_SCN;
	vht_chan_width = (in->in_ht && in->in_htc.vht80) ?
	    IEEE80211_VHTOP0_CHAN_WIDTH_80 : IEEE80211_VHTOP0_CHAN_WIDTH_HT;
	if (in->in_phyctxt->sco != sco ||
	    in->in_phyctxt->vht_chan_width != vht_chan_width) {
		int going_narrow = 0;

		if ((sco == IEEE80211_HTOP0_SCO_SCN &&
		    in->in_phyctxt->sco != IEEE80211_HTOP0_SCO_SCN) ||
		    in->in_phyctxt->vht_chan_width > vht_chan_width)
			going_narrow = 1;

		if (going_narrow) {
			/*
			 * When channel bandwidth becomes narrower adjust
			 * firmware Tx rates before setting new PHY context.
			 */
			err = iwx_rs_init(sc, in);
			if (err) {
				printf("%s: failed to update rate scaling "
				    "(error %d)\n", device_xname(sc->sc_dev), err);
			}
		}

		err = iwx_phy_ctxt_update(sc, in->in_phyctxt,
		    in->in_phyctxt->channel, chains, chains, 0, sco,
		    vht_chan_width);
		if (err)
			printf("%s: failed to update PHY\n", device_xname(sc->sc_dev));

		if (!going_narrow) {
			/*
			 * When channel bandwidth becomes wider adjust
			 * firmware Tx rates after setting the new PHY context.
			 */
			err = iwx_rs_init(sc, in);
			if (err) {
				printf("%s: failed to update rate scaling "
				    "(error %d)\n", device_xname(sc->sc_dev), err);
			}
		}
	}

	refcnt_rele_wake(&sc->task_refs);
	splx(s);
}
#if defined(IWX_HT) /* iwx_updatechan */

void
iwx_updatechan(struct ieee80211com *ic)
{
	struct iwx_softc *sc = ic->ic_softc;

	if (ic->ic_state == IEEE80211_S_RUN &&
	    !task_pending(&sc->newstate_task))
		iwx_add_task(sc, sc->sc_systq, &sc->phy_ctxt_task);
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_updateprot */

void
iwx_updateprot(struct ieee80211com *ic)
{
	struct iwx_softc *sc = ic->ic_softc;

	if (ic->ic_state == IEEE80211_S_RUN &&
	    !task_pending(&sc->newstate_task))
		iwx_add_task(sc, sc->sc_systq, &sc->mac_ctxt_task);
}
#endif /* IWX_HT */

void
iwx_updateslot(struct ifnet *ifp)
{
	struct iwx_softc *sc = ifp->if_softc;
	struct ieee80211com *ic = &sc->sc_ic;

	if (ic->ic_state == IEEE80211_S_RUN &&
	    !task_pending(&sc->newstate_task))
		iwx_add_task(sc, sc->sc_systq, &sc->mac_ctxt_task);
}
#if defined(IWX_HT) /* iwx_updateedca */

void
iwx_updateedca(struct ieee80211com *ic)
{
	struct iwx_softc *sc = ic->ic_softc;

	if (ic->ic_state == IEEE80211_S_RUN &&
	    !task_pending(&sc->newstate_task))
		iwx_add_task(sc, sc->sc_systq, &sc->mac_ctxt_task);
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_updatedtim */

void
iwx_updatedtim(struct ieee80211com *ic)
{
	struct iwx_softc *sc = ic->ic_softc;

	if (ic->ic_state == IEEE80211_S_RUN &&
	    !task_pending(&sc->newstate_task))
		iwx_add_task(sc, sc->sc_systq, &sc->mac_ctxt_task);
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_sta_tx_agg_start */

void
iwx_sta_tx_agg_start(struct iwx_softc *sc, struct ieee80211_node *ni,
    uint8_t tid)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_tx_ba *ba;
	int err, qid;
	struct iwx_tx_ring *ring;

	/* Ensure we can map this TID to an aggregation queue. */
	if (tid >= IWX_MAX_TID_COUNT)
		return;

	ba = &ni->ni_tx_ba[tid];
	if (ba->ba_state != IEEE80211_BA_REQUESTED)
		return;

	qid = sc->aggqid[tid];
	if (qid == 0) {
		/* Firmware should pick the next unused Tx queue. */
		qid = fls(sc->qenablemsk);
	}

	/*
	 * Simply enable the queue.
	 * Firmware handles Tx Ba session setup and teardown.
	 */
	if ((sc->qenablemsk & (1 << qid)) == 0) {
		if (!iwx_nic_lock(sc)) {
			ieee80211_addba_resp_refuse(ic, ni, tid,
			    IEEE80211_STATUS_UNSPECIFIED);
			return;
		}
		err = iwx_enable_txq(sc, IWX_STATION_ID, qid, tid,
		    IWX_TX_RING_COUNT);
		iwx_nic_unlock(sc);
		if (err) {
			printf("%s: could not enable Tx queue %d "
			    "(error %d)\n", device_xname(sc->sc_dev), qid, err);
			ieee80211_addba_resp_refuse(ic, ni, tid,
			    IEEE80211_STATUS_UNSPECIFIED);
			return;
		}

		ba->ba_winstart = 0;
	} else
		ba->ba_winstart = ni->ni_qos_txseqs[tid];

	ba->ba_winend = (ba->ba_winstart + ba->ba_winsize - 1) & 0xfff;

	ring = &sc->txq[qid];
	ba->ba_timeout_val = 0;
	ieee80211_addba_resp_accept(ic, ni, tid);
	sc->aggqid[tid] = qid;
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_ba_task */

void
iwx_ba_task(void *arg)
{
	struct iwx_softc *sc = arg;
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_node *ni = ic->ic_bss;
	int s = splnet();
	int tid;

	for (tid = 0; tid < IWX_MAX_TID_COUNT; tid++) {
		if (sc->sc_flags & IWX_FLAG_SHUTDOWN)
			break;
		if (sc->ba_rx.start_tidmask & (1 << tid)) {
			struct ieee80211_rx_ba *ba = &ni->ni_rx_ba[tid];
			iwx_sta_rx_agg(sc, ni, tid, ba->ba_winstart,
			    ba->ba_winsize, ba->ba_timeout_val, 1);
			sc->ba_rx.start_tidmask &= ~(1 << tid);
		} else if (sc->ba_rx.stop_tidmask & (1 << tid)) {
			iwx_sta_rx_agg(sc, ni, tid, 0, 0, 0, 0);
			sc->ba_rx.stop_tidmask &= ~(1 << tid);
		}
	}

	for (tid = 0; tid < IWX_MAX_TID_COUNT; tid++) {
		if (sc->sc_flags & IWX_FLAG_SHUTDOWN)
			break;
		if (sc->ba_tx.start_tidmask & (1 << tid)) {
			iwx_sta_tx_agg_start(sc, ni, tid);
			sc->ba_tx.start_tidmask &= ~(1 << tid);
		}
	}

	refcnt_rele_wake(&sc->task_refs);
	splx(s);
}
#endif /* IWX_HT */

/*
 * This function is called by upper layer when an ADDBA request is received
 * from another STA and before the ADDBA response is sent.
 */
#if defined(IWX_HT) /* iwx_ampdu_rx_start */
int
iwx_ampdu_rx_start(struct ieee80211com *ic, struct ieee80211_node *ni,
    uint8_t tid)
{
	struct iwx_softc *sc = IC2IFP(ic)->if_softc;

	if (sc->sc_rx_ba_sessions >= IWX_MAX_RX_BA_SESSIONS ||
	    tid >= IWX_MAX_TID_COUNT)
		return ENOSPC;

	if (sc->ba_rx.start_tidmask & (1 << tid))
		return EBUSY;

	sc->ba_rx.start_tidmask |= (1 << tid);
	iwx_add_task(sc, sc->sc_systq, &sc->ba_task);

	return EBUSY;
}
#endif /* IWX_HT */

/*
 * This function is called by upper layer on teardown of an HT-immediate
 * Block Ack agreement (eg. upon receipt of a DELBA frame).
 */
#if defined(IWX_HT) /* iwx_ampdu_rx_stop */
void
iwx_ampdu_rx_stop(struct ieee80211com *ic, struct ieee80211_node *ni,
    uint8_t tid)
{
	struct iwx_softc *sc = IC2IFP(ic)->if_softc;

	if (tid >= IWX_MAX_TID_COUNT || sc->ba_rx.stop_tidmask & (1 << tid))
		return;

	sc->ba_rx.stop_tidmask |= (1 << tid);
	iwx_add_task(sc, sc->sc_systq, &sc->ba_task);
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_ampdu_tx_start */

int
iwx_ampdu_tx_start(struct ieee80211com *ic, struct ieee80211_node *ni,
    uint8_t tid)
{
	struct iwx_softc *sc = IC2IFP(ic)->if_softc;
	struct ieee80211_tx_ba *ba = &ni->ni_tx_ba[tid];

	/*
	 * Require a firmware version which uses an internal AUX queue.
	 * The value of IWX_FIRST_AGG_TX_QUEUE would be incorrect otherwise.
	 */
	if (sc->first_data_qid != IWX_DQA_CMD_QUEUE + 1)
		return ENOTSUP;

	/* Ensure we can map this TID to an aggregation queue. */
	if (tid >= IWX_MAX_TID_COUNT)
		return EINVAL;

	/* We only support a fixed Tx aggregation window size, for now. */
	if (ba->ba_winsize != IWX_FRAME_LIMIT)
		return ENOTSUP;

	/* Is firmware already using an agg queue with this TID? */
	if (sc->aggqid[tid] != 0)
		return ENOSPC;

	/* Are we already processing an ADDBA request? */
	if (sc->ba_tx.start_tidmask & (1 << tid))
		return EBUSY;

	sc->ba_tx.start_tidmask |= (1 << tid);
	iwx_add_task(sc, sc->sc_systq, &sc->ba_task);

	return EBUSY;
}
#endif /* IWX_HT */

void
iwx_set_mac_addr_from_csr(struct iwx_softc *sc, struct iwx_nvm_data *data)
{
	uint32_t mac_addr0, mac_addr1;

	memset(data->hw_addr, 0, sizeof(data->hw_addr));

	if (!iwx_nic_lock(sc))
		return;

	mac_addr0 = htole32(IWX_READ(sc, IWX_CSR_MAC_ADDR0_STRAP(sc)));
	mac_addr1 = htole32(IWX_READ(sc, IWX_CSR_MAC_ADDR1_STRAP(sc)));

	iwx_flip_hw_address(mac_addr0, mac_addr1, data->hw_addr);

	/* If OEM fused a valid address, use it instead of the one in OTP. */
	if (iwx_is_valid_mac_addr(data->hw_addr)) {
		iwx_nic_unlock(sc);
		return;
	}

	mac_addr0 = htole32(IWX_READ(sc, IWX_CSR_MAC_ADDR0_OTP(sc)));
	mac_addr1 = htole32(IWX_READ(sc, IWX_CSR_MAC_ADDR1_OTP(sc)));

	iwx_flip_hw_address(mac_addr0, mac_addr1, data->hw_addr);

	iwx_nic_unlock(sc);
}

int
iwx_is_valid_mac_addr(const uint8_t *addr)
{
	static const uint8_t reserved_mac[] = {
		0x02, 0xcc, 0xaa, 0xff, 0xee, 0x00
	};

	return (memcmp(reserved_mac, addr, ETHER_ADDR_LEN) != 0 &&
	    memcmp(etherbroadcastaddr, addr, sizeof(etherbroadcastaddr)) != 0 &&
	    memcmp(etheranyaddr, addr, sizeof(etheranyaddr)) != 0 &&
	    !ETHER_IS_MULTICAST(addr));
}

void
iwx_flip_hw_address(uint32_t mac_addr0, uint32_t mac_addr1, uint8_t *dest)
{
	const uint8_t *hw_addr;

	hw_addr = (const uint8_t *)&mac_addr0;
	dest[0] = hw_addr[3];
	dest[1] = hw_addr[2];
	dest[2] = hw_addr[1];
	dest[3] = hw_addr[0];

	hw_addr = (const uint8_t *)&mac_addr1;
	dest[4] = hw_addr[1];
	dest[5] = hw_addr[0];
}

int
iwx_nvm_get(struct iwx_softc *sc)
{
	struct iwx_nvm_get_info cmd = {};
	struct iwx_nvm_data *nvm = &sc->sc_nvm;
	struct iwx_host_cmd hcmd = {
		.flags = IWX_CMD_WANT_RESP | IWX_CMD_SEND_IN_RFKILL,
		.data = { &cmd, },
		.len = { sizeof(cmd) },
		.id = IWX_WIDE_ID(IWX_REGULATORY_AND_NVM_GROUP,
		    IWX_NVM_GET_INFO)
	};
	int err;
	uint32_t mac_flags;
	/*
	 * All the values in iwx_nvm_get_info_rsp v4 are the same as
	 * in v3, except for the channel profile part of the
	 * regulatory.  So we can just access the new struct, with the
	 * exception of the latter.
	 */
	struct iwx_nvm_get_info_rsp *rsp;
	struct iwx_nvm_get_info_rsp_v3 *rsp_v3;
	int v4 = isset(sc->sc_ucode_api, IWX_UCODE_TLV_API_REGULATORY_NVM_INFO);
	size_t resp_len = v4 ? sizeof(*rsp) : sizeof(*rsp_v3);

	hcmd.resp_pkt_len = sizeof(struct iwx_rx_packet) + resp_len;
	err = iwx_send_cmd(sc, &hcmd);
	if (err)
		return err;

	if (iwx_rx_packet_payload_len(hcmd.resp_pkt) != resp_len) {
		err = EIO;
		goto out;
	}

	memset(nvm, 0, sizeof(*nvm));

	iwx_set_mac_addr_from_csr(sc, nvm);
	if (!iwx_is_valid_mac_addr(nvm->hw_addr)) {
		printf("%s: no valid mac address was found\n", device_xname(sc->sc_dev));
		err = EINVAL;
		goto out;
	}

	rsp = (void *)hcmd.resp_pkt->data;

	/* Initialize general data */
	nvm->nvm_version = le16toh(rsp->general.nvm_version);
	nvm->n_hw_addrs = rsp->general.n_hw_addrs;

	/* Initialize MAC sku data */
	mac_flags = le32toh(rsp->mac_sku.mac_sku_flags);
	nvm->sku_cap_11ac_enable =
		!!(mac_flags & IWX_NVM_MAC_SKU_FLAGS_802_11AC_ENABLED);
	nvm->sku_cap_11n_enable =
		!!(mac_flags & IWX_NVM_MAC_SKU_FLAGS_802_11N_ENABLED);
	nvm->sku_cap_11ax_enable =
		!!(mac_flags & IWX_NVM_MAC_SKU_FLAGS_802_11AX_ENABLED);
	nvm->sku_cap_band_24GHz_enable =
		!!(mac_flags & IWX_NVM_MAC_SKU_FLAGS_BAND_2_4_ENABLED);
	nvm->sku_cap_band_52GHz_enable =
		!!(mac_flags & IWX_NVM_MAC_SKU_FLAGS_BAND_5_2_ENABLED);
	nvm->sku_cap_mimo_disable =
		!!(mac_flags & IWX_NVM_MAC_SKU_FLAGS_MIMO_DISABLED);

	/* Initialize PHY sku data */
	nvm->valid_tx_ant = (uint8_t)le32toh(rsp->phy_sku.tx_chains);
	nvm->valid_rx_ant = (uint8_t)le32toh(rsp->phy_sku.rx_chains);

	if (le32toh(rsp->regulatory.lar_enabled) &&
	    isset(sc->sc_enabled_capa, IWX_UCODE_TLV_CAPA_LAR_SUPPORT)) {
		nvm->lar_enabled = 1;
	}

	if (v4) {
		iwx_init_channel_map(sc, NULL,
		    rsp->regulatory.channel_profile, IWX_NUM_CHANNELS);
	} else {
		rsp_v3 = (void *)rsp;
		iwx_init_channel_map(sc, rsp_v3->regulatory.channel_profile,
		    NULL, IWX_NUM_CHANNELS_V1);
	}
out:
	iwx_free_resp(sc, &hcmd);
	return err;
}

/* EmberBSD stage-1 bring-up: report why the firmware did not come alive. */
static void
iwx_dump_fwload_state(struct iwx_softc *sc)
{
	printf("%s: fw %s hw_rev 0x%08x raw 0x%08x rf_id 0x%08x family %d intr %d\n",
	    device_xname(sc->sc_dev), sc->sc_fwname, sc->sc_hw_rev,
	    IWX_READ(sc, IWX_CSR_HW_REV),
	    sc->sc_hw_rf_id, sc->sc_device_family, sc->sc_uc.uc_intr);
	printf("%s: GP_CNTRL 0x%08x INT 0x%08x INT_MASK 0x%08x FH_INT 0x%08x\n",
	    device_xname(sc->sc_dev), IWX_READ(sc, IWX_CSR_GP_CNTRL),
	    IWX_READ(sc, IWX_CSR_INT), IWX_READ(sc, IWX_CSR_INT_MASK),
	    IWX_READ(sc, IWX_CSR_FH_INT_STATUS));
	{
		struct iwx_self_init_dram *dram = &sc->init_dram;
		struct iwx_prph_scratch *ps = sc->prph_scratch_dma.vaddr;
		struct iwx_context_info_gen3 *ci = sc->ctxt_info_dma.vaddr;

		printf("%s: dma ctxt 0x%llx scratch 0x%llx info 0x%llx iml 0x%llx/%zu\n",
		    device_xname(sc->sc_dev),
		    (unsigned long long)sc->ctxt_info_dma.paddr,
		    (unsigned long long)sc->prph_scratch_dma.paddr,
		    (unsigned long long)sc->prph_info_dma.paddr,
		    (unsigned long long)sc->iml_dma.paddr, sc->sc_fw.iml_len);
		printf("%s: csr ctxt 0x%08x%08x iml 0x%08x%08x iml_size %u\n",
		    device_xname(sc->sc_dev),
		    IWX_READ(sc, IWX_CSR_CTXT_INFO_ADDR + 4),
		    IWX_READ(sc, IWX_CSR_CTXT_INFO_ADDR),
		    IWX_READ(sc, IWX_CSR_IML_DATA_ADDR + 4),
		    IWX_READ(sc, IWX_CSR_IML_DATA_ADDR),
		    IWX_READ(sc, IWX_CSR_IML_SIZE_ADDR));
		printf("%s: sects lmac %d umac %d paging %d; umac0 0x%llx lmac0 0x%llx\n",
		    device_xname(sc->sc_dev), dram->lmac_cnt, dram->umac_cnt,
		    dram->paging_cnt,
		    (unsigned long long)le64toh(ps->dram.umac_img[0]),
		    (unsigned long long)le64toh(ps->dram.lmac_img[0]));
		printf("%s: ci scratch 0x%llx/%u mtr 0x%llx mcr 0x%llx sizes %u/%u\n",
		    device_xname(sc->sc_dev),
		    (unsigned long long)le64toh(ci->prph_scratch_base_addr),
		    le32toh(ci->prph_scratch_size),
		    (unsigned long long)le64toh(ci->mtr_base_addr),
		    (unsigned long long)le64toh(ci->mcr_base_addr),
		    le16toh(ci->mtr_size), le16toh(ci->mcr_size));
	}
	printf("%s: BOOT_CTRL 0x%08x FUNC_SCRATCH 0x%08x\n",
	    device_xname(sc->sc_dev), IWX_READ(sc, IWX_CSR_CTXT_INFO_BOOT_CTRL),
	    IWX_READ(sc, IWX_CSR_FUNC_SCRATCH));
	if (iwx_nic_lock(sc)) {
		printf("%s: UMAC_PC 0x%08x LMAC1_PC 0x%08x CPU1 0x%08x CPU2 0x%08x\n",
		    device_xname(sc->sc_dev),
		    iwx_read_umac_prph(sc, 0xa05c18), iwx_read_umac_prph(sc, 0xa05c1c),
		    iwx_read_prph(sc, 0xa01e30), iwx_read_prph(sc, 0xa01e34));
		iwx_nic_unlock(sc);
	} else
		printf("%s: NIC lock failed\n", device_xname(sc->sc_dev));
}

int
iwx_load_firmware(struct iwx_softc *sc)
{
	struct iwx_fw_sects *fws;
	int err;

	splassert(IPL_NET);

	sc->sc_uc.uc_intr = 0;
	sc->sc_uc.uc_ok = 0;

	fws = &sc->sc_fw.fw_sects[IWX_UCODE_TYPE_REGULAR];
	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210)
		err = iwx_ctxt_info_gen3_init(sc, fws);
	else
		err = iwx_ctxt_info_init(sc, fws);
	if (err) {
		printf("%s: could not init context info\n", device_xname(sc->sc_dev));
		return err;
	}

	/* wait for the firmware to load */
	err = tsleep_nsec(&sc->sc_uc, 0, "iwxuc", SEC_TO_NSEC(1));
	if (err || !sc->sc_uc.uc_ok) {
		printf("%s: could not load firmware, %d\n", device_xname(sc->sc_dev), err);
		iwx_dump_fwload_state(sc);
	}

	if (!sc->sc_uc.uc_ok)
		return EINVAL;

	return err;
}

int
iwx_start_fw(struct iwx_softc *sc)
{
	int err;

	IWX_WRITE(sc, IWX_CSR_INT, ~0);

	iwx_disable_interrupts(sc);

	/* make sure rfkill handshake bits are cleared */
	IWX_WRITE(sc, IWX_CSR_UCODE_DRV_GP1_CLR, IWX_CSR_UCODE_SW_BIT_RFKILL);
	IWX_WRITE(sc, IWX_CSR_UCODE_DRV_GP1_CLR,
	    IWX_CSR_UCODE_DRV_GP1_BIT_CMD_BLOCKED);

	/* clear (again), then enable firmware load interrupt */
	IWX_WRITE(sc, IWX_CSR_INT, ~0);

	err = iwx_nic_init(sc);
	if (err) {
		printf("%s: unable to init nic\n", device_xname(sc->sc_dev));
		return err;
	}

	iwx_enable_fwload_interrupt(sc);

	return iwx_load_firmware(sc);
}

int
iwx_pnvm_setup_fragmented(struct iwx_softc *sc, uint8_t **pnvm_data,
    size_t *pnvm_size, int pnvm_segs)
{
	struct iwx_pnvm_info_dram *pnvm_info;
	int i, err;

	err = iwx_dma_contig_alloc(sc->sc_dmat, &sc->pnvm_dma,
	    sizeof(struct iwx_pnvm_info_dram), 0);
	if (err)
		return err;
	pnvm_info = (struct iwx_pnvm_info_dram *)sc->pnvm_dma.vaddr;

	for (i = 0; i < pnvm_segs; i++) {
		err = iwx_dma_contig_alloc(sc->sc_dmat, &sc->pnvm_seg_dma[i],
		    pnvm_size[i], 0);
		if (err)
			goto fail;
		memcpy(sc->pnvm_seg_dma[i].vaddr, pnvm_data[i], pnvm_size[i]);
		pnvm_info->pnvm_img[i] = htole64(sc->pnvm_seg_dma[i].paddr);
		sc->pnvm_size += pnvm_size[i];
		sc->pnvm_segs++;
	}

	return 0;

fail:
	for (i = 0; i < pnvm_segs; i++)
		iwx_dma_contig_free(&sc->pnvm_seg_dma[i]);
	sc->pnvm_size = 0;
	sc->pnvm_segs = 0;
	iwx_dma_contig_free(&sc->pnvm_dma);

	return err;
}

int
iwx_pnvm_setup(struct iwx_softc *sc, uint8_t **pnvm_data,
    size_t *pnvm_size, int pnvm_segs)
{
	uint8_t *data;
	size_t size = 0;
	int i, err;

	if (isset(sc->sc_enabled_capa, IWX_UCODE_TLV_CAPA_FRAGMENTED_PNVM_IMG))
		return iwx_pnvm_setup_fragmented(sc, pnvm_data, pnvm_size, pnvm_segs);

	for (i = 0; i < pnvm_segs; i++)
		size += pnvm_size[i];

	err = iwx_dma_contig_alloc(sc->sc_dmat, &sc->pnvm_dma, size, 0);
	if (err)
		return err;

	data = sc->pnvm_dma.vaddr;
	for (i = 0; i < pnvm_segs; i++) {
		memcpy(data, pnvm_data[i], pnvm_size[i]);
		data += pnvm_size[i];
	}
	sc->pnvm_size = size;

	return 0;
}

int
iwx_pnvm_handle_section(struct iwx_softc *sc, const uint8_t *data,
    size_t len)
{
	const struct iwx_ucode_tlv *tlv;
	uint32_t sha1 = 0;
	uint16_t mac_type = 0, rf_id = 0;
	uint8_t *pnvm_data[IWX_MAX_DRAM_ENTRY];
	size_t pnvm_size[IWX_MAX_DRAM_ENTRY];
	int pnvm_segs = 0;
	int hw_match = 0;
	uint32_t size = 0;
	int err;
	int i;

	while (len >= sizeof(*tlv)) {
		uint32_t tlv_len, tlv_type;

		len -= sizeof(*tlv);
		tlv = (const void *)data;

		tlv_len = le32toh(tlv->length);
		tlv_type = le32toh(tlv->type);

		if (len < tlv_len) {
			printf("%s: invalid TLV len: %zu/%u\n",
			    device_xname(sc->sc_dev), len, tlv_len);
			err = EINVAL;
			goto out;
		}

		data += sizeof(*tlv);

		switch (tlv_type) {
		case IWX_UCODE_TLV_PNVM_VERSION:
			if (tlv_len < sizeof(uint32_t))
				break;

			sha1 = le32_to_cpup((const uint32_t *)data);
			break;
		case IWX_UCODE_TLV_HW_TYPE:
			if (tlv_len < 2 * sizeof(uint16_t))
				break;

			if (hw_match)
				break;

			mac_type = le16_to_cpup((const uint16_t *)data);
			rf_id = le16_to_cpup((const uint16_t *)(data +
			    sizeof(uint16_t)));

			if (mac_type == IWX_CSR_HW_REV_TYPE(sc->sc_hw_rev) &&
			    rf_id == IWX_CSR_HW_RFID_TYPE(sc->sc_hw_rf_id))
				hw_match = 1;
			break;
		case IWX_UCODE_TLV_SEC_RT: {
			const struct iwx_pnvm_section *section;
			uint32_t data_len;

			section = (const void *)data;
			data_len = tlv_len - sizeof(*section);

			/* TODO: remove, this is a deprecated separator */
			if (le32_to_cpup((const uint32_t *)data) == 0xddddeeee)
				break;

			if (pnvm_segs >= (int)nitems(pnvm_data)) {
				err = ERANGE;
				goto out;
			}

			pnvm_data[pnvm_segs] = malloc(data_len, M_DEVBUF,
			    M_WAITOK | M_CANFAIL | M_ZERO);
			if (pnvm_data[pnvm_segs] == NULL) {
				err = ENOMEM;
				goto out;
			}
			memcpy(pnvm_data[pnvm_segs], section->data, data_len);
			pnvm_size[pnvm_segs++] = data_len;
			size += data_len;
			break;
		}
		case IWX_UCODE_TLV_PNVM_SKU:
			/* New PNVM section started, stop parsing. */
			goto done;
		default:
			break;
		}

		if (roundup(tlv_len, 4) > len)
			break;
		len -= roundup(tlv_len, 4);
		data += roundup(tlv_len, 4);
	}
done:
	if (!hw_match || size == 0) {
		err = ENOENT;
		goto out;
	}

	err = iwx_pnvm_setup(sc, pnvm_data, pnvm_size, pnvm_segs);
	if (err) {
		printf("%s: could not allocate DMA memory for PNVM\n",
		    device_xname(sc->sc_dev));
		err = ENOMEM;
		goto out;
	}

	iwx_ctxt_info_gen3_set_pnvm(sc);
	sc->sc_pnvm_ver = sha1;
out:
	for (i = 0; i < pnvm_segs; i++)
		iwx_free(pnvm_data[i], M_DEVBUF, pnvm_size[i]);
	return err;
}

int
iwx_pnvm_parse(struct iwx_softc *sc, const uint8_t *data, size_t len)
{
	const struct iwx_ucode_tlv *tlv;

	while (len >= sizeof(*tlv)) {
		uint32_t tlv_len, tlv_type;

		len -= sizeof(*tlv);
		tlv = (const void *)data;

		tlv_len = le32toh(tlv->length);
		tlv_type = le32toh(tlv->type);

		if (len < tlv_len || roundup(tlv_len, 4) > len)
			return EINVAL;

		if (tlv_type == IWX_UCODE_TLV_PNVM_SKU) {
			const struct iwx_sku_id *sku_id =
				(const void *)(data + sizeof(*tlv));

			data += sizeof(*tlv) + roundup(tlv_len, 4);
			len -= roundup(tlv_len, 4);

			if (sc->sc_sku_id[0] == le32toh(sku_id->data[0]) &&
			    sc->sc_sku_id[1] == le32toh(sku_id->data[1]) &&
			    sc->sc_sku_id[2] == le32toh(sku_id->data[2]) &&
			    iwx_pnvm_handle_section(sc, data, len) == 0)
				return 0;
		} else {
			data += sizeof(*tlv) + roundup(tlv_len, 4);
			len -= roundup(tlv_len, 4);
		}
	}

	return ENOENT;
}

/* Make AX210 firmware loading context point at PNVM image in DMA memory. */
void
iwx_ctxt_info_gen3_set_pnvm(struct iwx_softc *sc)
{
	struct iwx_prph_scratch *prph_scratch;
	struct iwx_prph_scratch_ctrl_cfg *prph_sc_ctrl;
	int i;

	prph_scratch = sc->prph_scratch_dma.vaddr;
	prph_sc_ctrl = &prph_scratch->ctrl_cfg;

	prph_sc_ctrl->pnvm_cfg.pnvm_base_addr = htole64(sc->pnvm_dma.paddr);
	prph_sc_ctrl->pnvm_cfg.pnvm_size = htole32(sc->pnvm_size);

	bus_dmamap_sync(sc->sc_dmat, sc->pnvm_dma.map, 0,
	    sc->pnvm_dma.size, BUS_DMASYNC_PREWRITE);
	for (i = 0; i < sc->pnvm_segs; i++)
		bus_dmamap_sync(sc->sc_dmat, sc->pnvm_seg_dma[i].map, 0,
		    sc->pnvm_seg_dma[i].size, BUS_DMASYNC_PREWRITE);
}

/*
 * Load platform-NVM (non-volatile-memory) data from the filesystem.
 * This data apparently contains regulatory information and affects device
 * channel configuration.
 * The SKU of AX210 devices tells us which PNVM file section is needed.
 * Pre-AX210 devices store NVM data onboard.
 */
int
iwx_load_pnvm(struct iwx_softc *sc)
{
	const int wait_flags = IWX_PNVM_COMPLETE;
	int s, err = 0;
	u_char *pnvm_data = NULL;
	size_t pnvm_size = 0;
	struct iwx_fw_info *fw = &sc->sc_fw;

	if (sc->sc_sku_id[0] == 0 &&
	    sc->sc_sku_id[1] == 0 &&
	    sc->sc_sku_id[2] == 0)
		return 0;

	if (sc->sc_pnvm_name) {
		if (sc->pnvm_dma.vaddr == NULL) {
			/* Prefer PNVM data embedded in firmware image. */
			if (fw->pnvm) {
				err = iwx_pnvm_parse(sc, fw->pnvm,
				    fw->pnvm_len);
				if (err && err != ENOENT)
					return err;
			} else {
				err = loadfirmware(sc->sc_pnvm_name,
				    &pnvm_data, &pnvm_size);
				if (err) {
					printf("%s: could not read %s "
					    "(error %d)\n",
					    device_xname(sc->sc_dev), sc->sc_pnvm_name,
					    err);
					return err;
				}

				err = iwx_pnvm_parse(sc, pnvm_data, pnvm_size);
				if (err && err != ENOENT) {
					iwx_firmware_free(pnvm_data, pnvm_size);
					return err;
				}
			}
		} else
			iwx_ctxt_info_gen3_set_pnvm(sc);
	}

	s = splnet();

	if (!iwx_nic_lock(sc)) {
		splx(s);
		iwx_firmware_free(pnvm_data, pnvm_size);
		return EBUSY;
	}

	/*
	 * If we don't have a platform NVM file simply ask firmware
	 * to proceed without it.
	 */

	iwx_write_umac_prph(sc, IWX_UREG_DOORBELL_TO_ISR6,
	    IWX_UREG_DOORBELL_TO_ISR6_PNVM);

	/* Wait for the pnvm complete notification from firmware. */
	while ((sc->sc_init_complete & wait_flags) != wait_flags) {
		err = tsleep_nsec(&sc->sc_init_complete, 0, "iwxinit",
		    SEC_TO_NSEC(2));
		if (err)
			break;
	}

	splx(s);
	iwx_nic_unlock(sc);
	iwx_firmware_free(pnvm_data, pnvm_size);
	return err;
}

int
iwx_send_tx_ant_cfg(struct iwx_softc *sc, uint8_t valid_tx_ant)
{
	struct iwx_tx_ant_cfg_cmd tx_ant_cmd = {
		.valid = htole32(valid_tx_ant),
	};

	return iwx_send_cmd_pdu(sc, IWX_TX_ANT_CONFIGURATION_CMD,
	    0, sizeof(tx_ant_cmd), &tx_ant_cmd);
}

int
iwx_send_phy_cfg_cmd(struct iwx_softc *sc)
{
	struct iwx_phy_cfg_cmd phy_cfg_cmd;

	phy_cfg_cmd.phy_cfg = htole32(sc->sc_fw_phy_config);
	phy_cfg_cmd.calib_control.event_trigger =
	    sc->sc_default_calib[IWX_UCODE_TYPE_REGULAR].event_trigger;
	phy_cfg_cmd.calib_control.flow_trigger =
	    sc->sc_default_calib[IWX_UCODE_TYPE_REGULAR].flow_trigger;

	return iwx_send_cmd_pdu(sc, IWX_PHY_CONFIGURATION_CMD, 0,
	    sizeof(phy_cfg_cmd), &phy_cfg_cmd);
}

int
iwx_send_dqa_cmd(struct iwx_softc *sc)
{
	struct iwx_dqa_enable_cmd dqa_cmd = {
		.cmd_queue = htole32(IWX_DQA_CMD_QUEUE),
	};
	uint32_t cmd_id;

	cmd_id = iwx_cmd_id(IWX_DQA_ENABLE_CMD, IWX_DATA_PATH_GROUP, 0);
	return iwx_send_cmd_pdu(sc, cmd_id, 0, sizeof(dqa_cmd), &dqa_cmd);
}

int
iwx_load_ucode_wait_alive(struct iwx_softc *sc)
{
	int err;

	err = iwx_read_firmware(sc);
	if (err)
		return err;

	err = iwx_start_fw(sc);
	if (err)
		return err;

	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210) {
		err = iwx_load_pnvm(sc);
		if (err)
			return err;
	}

	iwx_post_alive(sc);

	return 0;
}

int
iwx_run_init_mvm_ucode(struct iwx_softc *sc, int readnvm)
{
	const int wait_flags = IWX_INIT_COMPLETE;
	struct iwx_nvm_access_complete_cmd nvm_complete = {};
	struct iwx_init_extended_cfg_cmd init_cfg = {
		.init_flags = htole32(IWX_INIT_NVM),
	};
	int err, s;

	if ((sc->sc_flags & IWX_FLAG_RFKILL) && !readnvm) {
		printf("%s: radio is disabled by hardware switch\n",
		    device_xname(sc->sc_dev));
		return EPERM;
	}

	s = splnet();
	sc->sc_init_complete = 0;
	err = iwx_load_ucode_wait_alive(sc);
	if (err) {
		printf("%s: failed to load init firmware\n", device_xname(sc->sc_dev));
		splx(s);
		return err;
	}

	/*
	 * Send init config command to mark that we are sending NVM
	 * access commands
	 */
	err = iwx_send_cmd_pdu(sc, IWX_WIDE_ID(IWX_SYSTEM_GROUP,
	    IWX_INIT_EXTENDED_CFG_CMD), 0, sizeof(init_cfg), &init_cfg);
	if (err) {
		splx(s);
		return err;
	}

	err = iwx_send_cmd_pdu(sc, IWX_WIDE_ID(IWX_REGULATORY_AND_NVM_GROUP,
	    IWX_NVM_ACCESS_COMPLETE), 0, sizeof(nvm_complete), &nvm_complete);
	if (err) {
		splx(s);
		return err;
	}

	/* Wait for the init complete notification from the firmware. */
	while ((sc->sc_init_complete & wait_flags) != wait_flags) {
		err = tsleep_nsec(&sc->sc_init_complete, 0, "iwxinit",
		    SEC_TO_NSEC(2));
		if (err) {
			splx(s);
			return err;
		}
	}
	splx(s);
	if (readnvm) {
		err = iwx_nvm_get(sc);
		if (err) {
			printf("%s: failed to read nvm\n", device_xname(sc->sc_dev));
			return err;
		}
		if (IEEE80211_ADDR_EQ(etheranyaddr, sc->sc_ic.ic_myaddr))
			IEEE80211_ADDR_COPY(sc->sc_ic.ic_myaddr,
			    sc->sc_nvm.hw_addr);

	}

	/*
	 * Only enable the MLD API on MA/BZ devices for now as the API 77
	 * firmware on some of the older firmware devices also claims
	 * support, but doesn't actually work.
	 */
	if (isset(sc->sc_enabled_capa, IWX_UCODE_TLV_CAPA_MLD_API_SUPPORT) &&
	    (IWX_CSR_HW_REV_TYPE(sc->sc_hw_rev) == IWX_CFG_MAC_TYPE_MA ||
	    sc->sc_device_family == IWX_DEVICE_FAMILY_BZ))
		sc->sc_use_mld_api = 1;

	return 0;
}

int
iwx_config_ltr(struct iwx_softc *sc)
{
	struct iwx_ltr_config_cmd cmd = {
		.flags = htole32(IWX_LTR_CFG_FLAG_FEATURE_ENABLE),
	};

	if (!sc->sc_ltr_enabled)
		return 0;

	return iwx_send_cmd_pdu(sc, IWX_LTR_CONFIG, 0, sizeof(cmd), &cmd);
}

void
iwx_update_rx_desc(struct iwx_softc *sc, struct iwx_rx_ring *ring, int idx)
{
	struct iwx_rx_data *data = &ring->data[idx];

	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210) {
		struct iwx_rx_transfer_desc *desc = ring->desc;
		desc[idx].rbid = htole16(idx & 0xffff);
		desc[idx].addr = htole64(data->map->dm_segs[0].ds_addr);
		bus_dmamap_sync(sc->sc_dmat, ring->free_desc_dma.map,
		    idx * sizeof(*desc), sizeof(*desc),
		    BUS_DMASYNC_PREWRITE);
	} else {
		((uint64_t *)ring->desc)[idx] =
		    htole64(data->map->dm_segs[0].ds_addr | (idx & 0x0fff));
		bus_dmamap_sync(sc->sc_dmat, ring->free_desc_dma.map,
		    idx * sizeof(uint64_t), sizeof(uint64_t),
		    BUS_DMASYNC_PREWRITE);
	}
}

int
iwx_rx_addbuf(struct iwx_softc *sc, int size, int idx)
{
	struct iwx_rx_ring *ring = &sc->rxq;
	struct iwx_rx_data *data = &ring->data[idx];
	struct mbuf *m;
	int err;
	int fatal = 0;

	m = m_gethdr(M_DONTWAIT, MT_DATA);
	if (m == NULL)
		return ENOBUFS;

	if (size <= MCLBYTES) {
		MCLGET(m, M_DONTWAIT);
	} else {
		MEXTMALLOC(m, size, M_DONTWAIT);
	}
	if ((m->m_flags & M_EXT) == 0) {
		m_freem(m);
		return ENOBUFS;
	}

	if (data->m != NULL) {
		bus_dmamap_unload(sc->sc_dmat, data->map);
		fatal = 1;
	}

	m->m_len = m->m_pkthdr.len = m->m_ext.ext_size;
	err = bus_dmamap_load_mbuf(sc->sc_dmat, data->map, m,
	    BUS_DMA_READ|BUS_DMA_NOWAIT);
	if (err) {
		/* XXX */
		if (fatal)
			panic("%s: could not load RX mbuf", device_xname(sc->sc_dev));
		m_freem(m);
		return err;
	}
	data->m = m;
	bus_dmamap_sync(sc->sc_dmat, data->map, 0, size, BUS_DMASYNC_PREREAD);

	/* Update RX descriptor. */
	iwx_update_rx_desc(sc, ring, idx);

	return 0;
}

int
iwx_rxmq_get_signal_strength(struct iwx_softc *sc,
    struct iwx_rx_mpdu_desc *desc)
{
	int energy_a, energy_b;

	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210) {
		energy_a = desc->v3.energy_a;
		energy_b = desc->v3.energy_b;
	} else {
		energy_a = desc->v1.energy_a;
		energy_b = desc->v1.energy_b;
	}
	energy_a = energy_a ? -energy_a : -256;
	energy_b = energy_b ? -energy_b : -256;
	return MAX(energy_a, energy_b);
}

void
iwx_rx_rx_phy_cmd(struct iwx_softc *sc, struct iwx_rx_packet *pkt,
    struct iwx_rx_data *data)
{
	struct iwx_rx_phy_info *phy_info = (void *)pkt->data;

	bus_dmamap_sync(sc->sc_dmat, data->map, sizeof(*pkt),
	    sizeof(*phy_info), BUS_DMASYNC_POSTREAD);

	memcpy(&sc->sc_last_phy_info, phy_info, sizeof(sc->sc_last_phy_info));
}

/*
 * Retrieve the average noise (in dBm) among receivers.
 */
int
iwx_get_noise(const struct iwx_statistics_rx_non_phy *stats)
{
	int i, total, nbant, noise;

	total = nbant = 0;
	for (i = 0; i < 3; i++) {
		noise = letoh32(stats->beacon_silence_rssi[i]) & 0xff;
		if (noise) {
			total += noise;
			nbant++;
		}
	}

	/* There should be at least one antenna but check anyway. */
	return (nbant == 0) ? -127 : (total / nbant) - 107;
}
#if defined(IWX_HT) /* iwx_ccmp_decap */

int
iwx_ccmp_decap(struct iwx_softc *sc, struct mbuf *m, struct ieee80211_node *ni,
    struct ieee80211_rxinfo *rxi)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_key *k;
	struct ieee80211_frame *wh;
	uint64_t pn, *prsc;
	uint8_t *ivp;
	uint8_t tid;
	int hdrlen, hasqos;

	wh = mtod(m, struct ieee80211_frame *);
	hdrlen = ieee80211_anyhdrsize(wh);
	ivp = (uint8_t *)wh + hdrlen;

	/* find key for decryption */
	k = ieee80211_get_rxkey(ic, m, ni);
	if (k == NULL || k->k_cipher != IEEE80211_CIPHER_CCMP)
		return 1;

	/* Check that ExtIV bit is be set. */
	if (!(ivp[3] & IEEE80211_WEP_EXTIV))
		return 1;

	hasqos = ieee80211_has_qos(wh);
	tid = hasqos ? ieee80211_get_qos(wh) & IEEE80211_QOS_TID : 0;
	prsc = &k->k_rsc[tid];

	/* Extract the 48-bit PN from the CCMP header. */
	pn = (uint64_t)ivp[0]       |
	     (uint64_t)ivp[1] <<  8 |
	     (uint64_t)ivp[4] << 16 |
	     (uint64_t)ivp[5] << 24 |
	     (uint64_t)ivp[6] << 32 |
	     (uint64_t)ivp[7] << 40;
	if (rxi->rxi_flags & IEEE80211_RXI_HWDEC_SAME_PN) {
		if (pn < *prsc) {
			ic->ic_stats.is_ccmp_replays++;
			return 1;
		}
	} else if (pn <= *prsc) {
		ic->ic_stats.is_ccmp_replays++;
		return 1;
	}
	/* Last seen packet number is updated in ieee80211_inputm(). */

	/*
	 * Some firmware versions strip the MIC, and some don't. It is not
	 * clear which of the capability flags could tell us what to expect.
	 * For now, keep things simple and just leave the MIC in place if
	 * it is present.
	 *
	 * The IV will be stripped by ieee80211_inputm().
	 */
	return 0;
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_rx_hwdecrypt */

int
iwx_rx_hwdecrypt(struct iwx_softc *sc, struct mbuf *m, uint32_t rx_pkt_status,
    struct ieee80211_rxinfo *rxi)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ifnet *ifp = IC2IFP(ic);
	struct ieee80211_frame *wh;
	struct ieee80211_node *ni;
	int ret = 0;
	uint8_t type, subtype;

	wh = mtod(m, struct ieee80211_frame *);

	type = wh->i_fc[0] & IEEE80211_FC0_TYPE_MASK;
	if (type == IEEE80211_FC0_TYPE_CTL)
		return 0;

	subtype = wh->i_fc[0] & IEEE80211_FC0_SUBTYPE_MASK;
	if (ieee80211_has_qos(wh) && (subtype & IEEE80211_FC0_SUBTYPE_NODATA))
		return 0;

	ni = ieee80211_find_rxnode(ic, (struct ieee80211_frame_min *)wh);
	/* Handle hardware decryption. */
	if (((wh->i_fc[0] & IEEE80211_FC0_TYPE_MASK) != IEEE80211_FC0_TYPE_CTL)
	    && (wh->i_fc[1] & IEEE80211_FC1_PROTECTED) &&
	    (ni->ni_flags & IEEE80211_NODE_RXPROT) &&
	    ((!IEEE80211_IS_MULTICAST(wh->i_addr1) &&
	    ni->ni_rsncipher == IEEE80211_CIPHER_CCMP) ||
	    (IEEE80211_IS_MULTICAST(wh->i_addr1) &&
	    ni->ni_rsngroupcipher == IEEE80211_CIPHER_CCMP))) {
		if ((rx_pkt_status & IWX_RX_MPDU_RES_STATUS_SEC_ENC_MSK) !=
		    IWX_RX_MPDU_RES_STATUS_SEC_CCM_ENC) {
			ic->ic_stats.is_ccmp_dec_errs++;
			ret = 1;
			goto out;
		}
		/* Check whether decryption was successful or not. */
		if ((rx_pkt_status &
		    (IWX_RX_MPDU_RES_STATUS_DEC_DONE |
		    IWX_RX_MPDU_RES_STATUS_MIC_OK)) !=
		    (IWX_RX_MPDU_RES_STATUS_DEC_DONE |
		    IWX_RX_MPDU_RES_STATUS_MIC_OK)) {
			ic->ic_stats.is_ccmp_dec_errs++;
			ret = 1;
			goto out;
		}
		rxi->rxi_flags |= IEEE80211_RXI_HWDEC;
	}
out:
	if (ret)
		if_statinc(ifp, if_ierrors);
	ieee80211_release_node(ic, ni);
	return ret;
}
#endif /* IWX_HT */

void
iwx_rx_frame(struct iwx_softc *sc, struct mbuf *m, int chanidx,
    uint32_t rx_pkt_status, int is_shortpre, int rate_n_flags,
    uint32_t device_timestamp, struct ieee80211_rxinfo *rxi)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_frame *wh;
	struct ieee80211_node *ni;
	int s;
	bool scan_result, bgscan, fgscan, home, home_channel, own;

	if (chanidx < 0 || chanidx >= (int)nitems(ic->ic_channels))
		chanidx = ieee80211_chan2ieee(ic, ic->ic_ibss_chan);

	wh = mtod(m, struct ieee80211_frame *);

#if NBPFILTER > 0
	if (sc->sc_drvbpf != NULL) {
		struct iwx_rx_radiotap_header *tap = &sc->sc_rxtap;
		uint16_t chan_flags;
		int have_legacy_rate = 1;
		uint8_t mcs, rate;

		tap->wr_flags = 0;
		if (is_shortpre)
			tap->wr_flags |= IEEE80211_RADIOTAP_F_SHORTPRE;
		tap->wr_chan_freq =
		    htole16(ic->ic_channels[chanidx].ic_freq);
		chan_flags = ic->ic_channels[chanidx].ic_flags;
		if (ic->ic_curmode != IEEE80211_MODE_11N &&
		    ic->ic_curmode != IEEE80211_MODE_11AC) {
			chan_flags &= ~IEEE80211_CHAN_HT;
			chan_flags &= ~IEEE80211_CHAN_40MHZ;
		}
		if (ic->ic_curmode != IEEE80211_MODE_11AC)
			chan_flags &= ~IEEE80211_CHAN_VHT;
		tap->wr_chan_flags = htole16(chan_flags);
		tap->wr_dbm_antsignal = (int8_t)rxi->rxi_rssi;
		tap->wr_dbm_antnoise = (int8_t)sc->sc_noise;
		tap->wr_tsft = device_timestamp;
		if (sc->sc_rate_n_flags_version >= 2) {
			uint32_t mod_type = (rate_n_flags &
			    IWX_RATE_MCS_MOD_TYPE_MSK);
			const struct ieee80211_rateset *rs = NULL;
			uint32_t ridx;
			have_legacy_rate = (mod_type == IWX_RATE_MCS_CCK_MSK ||
			    mod_type == IWX_RATE_MCS_LEGACY_OFDM_MSK);
			mcs = (rate_n_flags & IWX_RATE_HT_MCS_CODE_MSK);
			ridx = (rate_n_flags & IWX_RATE_LEGACY_RATE_MSK);
			if (mod_type == IWX_RATE_MCS_CCK_MSK)
				rs = &ieee80211_std_rateset_11b;
			else if (mod_type == IWX_RATE_MCS_LEGACY_OFDM_MSK)
				rs = &ieee80211_std_rateset_11a;
			if (rs && ridx < rs->rs_nrates) {
				rate = (rs->rs_rates[ridx] &
				    IEEE80211_RATE_VAL);
			} else
				rate = 0;
		} else {
			have_legacy_rate = ((rate_n_flags &
			    (IWX_RATE_MCS_HT_MSK_V1 |
			    IWX_RATE_MCS_VHT_MSK_V1)) == 0);
			mcs = (rate_n_flags &
			    (IWX_RATE_HT_MCS_RATE_CODE_MSK_V1 |
			    IWX_RATE_HT_MCS_NSS_MSK_V1));
			rate = (rate_n_flags & IWX_RATE_LEGACY_RATE_MSK_V1);
		}
		if (!have_legacy_rate) {
			tap->wr_rate = (0x80 | mcs);
		} else {
			switch (rate) {
			/* CCK rates. */
			case  10: tap->wr_rate =   2; break;
			case  20: tap->wr_rate =   4; break;
			case  55: tap->wr_rate =  11; break;
			case 110: tap->wr_rate =  22; break;
			/* OFDM rates. */
			case 0xd: tap->wr_rate =  12; break;
			case 0xf: tap->wr_rate =  18; break;
			case 0x5: tap->wr_rate =  24; break;
			case 0x7: tap->wr_rate =  36; break;
			case 0x9: tap->wr_rate =  48; break;
			case 0xb: tap->wr_rate =  72; break;
			case 0x1: tap->wr_rate =  96; break;
			case 0x3: tap->wr_rate = 108; break;
			/* Unknown rate: should not happen. */
			default:  tap->wr_rate =   0;
			}
		}

		bpf_mtap_hdr(sc->sc_drvbpf, tap, sc->sc_rxtap_len,
		    m, BPF_DIRECTION_IN);
	}
#endif
	scan_result = iwx_ht_scan_result(mtod(m, const uint8_t *), m->m_len);
	bgscan = (sc->sc_flags & IWX_FLAG_BGSCAN) &&
	    ic->ic_state == IEEE80211_S_RUN;
	fgscan = (ic->ic_flags & IEEE80211_F_SCAN) && !bgscan;
	home = scan_result && ic->ic_bss != NULL &&
	    IEEE80211_ADDR_EQ(wh->i_addr2, ic->ic_bss->ni_bssid) &&
	    IEEE80211_ADDR_EQ(wh->i_addr3, ic->ic_bss->ni_bssid);
	home_channel = home && ic->ic_bss->ni_chan != NULL &&
	    ic->ic_bss->ni_chan != IEEE80211_CHAN_ANYC &&
	    chanidx == (int)ieee80211_chan2ieee(ic, ic->ic_bss->ni_chan);

	/* In RUN, an exact home-BSS beacon still drives native CSA, ERP, and
	 * TIM processing. Other foreground results and background foreign BSSes
	 * go through the shared scan observer. */
	if (scan_result && ((fgscan &&
	    (ic->ic_state != IEEE80211_S_RUN || !home)) ||
	    (bgscan && !home))) {
		int8_t dbm = iwx_ht_dbm(rxi->rxi_rssi);

#if NBPFILTER > 0
		if (ic->ic_rawbpf != NULL)
			bpf_mtap3(ic->ic_rawbpf, m, BPF_D_IN);
#endif
		s = splnet();
		(void)ieee80211_scan_observe(ic, mtod(m, const void *),
		    m->m_len, chanidx, rxi->rxi_rssi, dbm,
		    rxi->rxi_tstamp);
		splx(s);
		m_freem(m);
		return;
	}
	if (scan_result && (bgscan || (fgscan &&
	    ic->ic_state == IEEE80211_S_RUN)) && home && !home_channel) {
		ic->ic_stats.is_rx_chanmismatch++;
		m_freem(m);
		return;
	}
	/* An explicit DS/HT primary mismatch is stale off-channel input. A
	 * malformed home beacon still reaches native management, whose CSA
	 * handling fails closed before the ordinary beacon parser. */
	if (scan_result && ieee80211_sta_beacon_offchannel(
	    (const uint8_t *)(wh + 1), m->m_len - sizeof(*wh), chanidx)) {
		ic->ic_stats.is_rx_chanmismatch++;
		m_freem(m);
		return;
	}

	ni = ieee80211_find_rxnode(ic, (struct ieee80211_frame_min *)wh);
	if (ni != ic->ic_bss || ic->ic_state <= IEEE80211_S_SCAN ||
	    ((sc->sc_flags & IWX_FLAG_BGSCAN) == 0 &&
	    (size_t)m->m_len >= sizeof(struct ieee80211_frame_min) &&
	    IEEE80211_ADDR_EQ(wh->i_addr2, ni->ni_bssid)))
		ni->ni_chan = &ic->ic_channels[chanidx];
	/* Native input owns management effects; retain dBm on the referenced
	 * home node after net80211 has processed its beacon. */
	own = scan_result && home && home_channel && ni == ic->ic_bss;
	s = splnet();

	m_set_rcvif(m, IC2IFP(ic));
	ieee80211_input(ic, m, ni, rxi->rxi_rssi, rxi->rxi_tstamp);
	if (own) {
		ni->ni_rssi_dbm = iwx_ht_dbm(rxi->rxi_rssi);
		ni->ni_rssi_dbm_valid = true;
	}
	ieee80211_free_node(ni);
	splx(s);
}

/* net80211 has admitted the frame and verified/decrypted native PMF. */
void
iwx_recv_mgmt(struct ieee80211com *ic, struct mbuf *m,
    struct ieee80211_node *ni, int subtype, int rssi, uint32_t rstamp)
{
	struct iwx_softc *sc = IC2IFP(ic)->if_softc;

	/* Association capabilities must be available before the RUN request. */
	iwx_ht_rx_assoc(sc, m);
	iwx_ht_rx_action(sc, m);
	iwx_csa_rx(sc, m);
	sc->sc_recv_mgmt(ic, m, ni, subtype, rssi, rstamp);
}

/*
 * Drop duplicate 802.11 retransmissions
 * (IEEE 802.11-2012: 9.3.2.10 "Duplicate detection and recovery")
 * and handle pseudo-duplicate frames which result from deaggregation
 * of A-MSDU frames in hardware.
 */
#if defined(IWX_HT) /* iwx_detect_duplicate */
int
iwx_detect_duplicate(struct iwx_softc *sc, struct mbuf *m,
    struct iwx_rx_mpdu_desc *desc, struct ieee80211_rxinfo *rxi)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_node *in = (void *)ic->ic_bss;
	struct iwx_rxq_dup_data *dup_data = &in->dup_data;
	uint8_t tid = IWX_MAX_TID_COUNT, subframe_idx;
	struct ieee80211_frame *wh = mtod(m, struct ieee80211_frame *);
	uint8_t type = wh->i_fc[0] & IEEE80211_FC0_TYPE_MASK;
	uint8_t subtype = wh->i_fc[0] & IEEE80211_FC0_SUBTYPE_MASK;
	int hasqos = ieee80211_has_qos(wh);
	uint16_t seq;

	if (type == IEEE80211_FC0_TYPE_CTL ||
	    (hasqos && (subtype & IEEE80211_FC0_SUBTYPE_NODATA)) ||
	    IEEE80211_IS_MULTICAST(wh->i_addr1))
		return 0;

	if (hasqos) {
		tid = (ieee80211_get_qos(wh) & IEEE80211_QOS_TID);
		if (tid > IWX_MAX_TID_COUNT)
			tid = IWX_MAX_TID_COUNT;
	}

	/* If this wasn't a part of an A-MSDU the sub-frame index will be 0 */
	subframe_idx = desc->amsdu_info &
		IWX_RX_MPDU_AMSDU_SUBFRAME_IDX_MASK;

	seq = letoh16(*(u_int16_t *)wh->i_seq) >> IEEE80211_SEQ_SEQ_SHIFT;
	if ((wh->i_fc[1] & IEEE80211_FC1_RETRY) &&
	    dup_data->last_seq[tid] == seq &&
	    dup_data->last_sub_frame[tid] >= subframe_idx)
		return 1;

	/*
	 * Allow the same frame sequence number for all A-MSDU subframes
	 * following the first subframe.
	 * Otherwise these subframes would be discarded as replays.
	 */
	if (dup_data->last_seq[tid] == seq &&
	    subframe_idx > dup_data->last_sub_frame[tid] &&
	    (desc->mac_flags2 & IWX_RX_MPDU_MFLG2_AMSDU)) {
		rxi->rxi_flags |= IEEE80211_RXI_SAME_SEQ;
	}

	dup_data->last_seq[tid] = seq;
	dup_data->last_sub_frame[tid] = subframe_idx;

	return 0;
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_release_frames */

void
iwx_release_frames(struct iwx_softc *sc, struct ieee80211_node *ni,
    struct iwx_rxba_data *rxba, struct iwx_reorder_buffer *reorder_buf,
    uint16_t nssn, struct mbuf_list *ml)
{
	struct iwx_reorder_buf_entry *entries = &rxba->entries[0];
	uint16_t ssn = reorder_buf->head_sn;

	while (SEQ_LT(ssn, nssn)) {
		int index = ssn % reorder_buf->buf_size;
		struct mbuf *m;
		int chanidx, is_shortpre;
		uint32_t rx_pkt_status, rate_n_flags, device_timestamp;
		struct ieee80211_rxinfo *rxi;

		/* This data is the same for all A-MSDU subframes. */
		chanidx = entries[index].chanidx;
		rx_pkt_status = entries[index].rx_pkt_status;
		is_shortpre = entries[index].is_shortpre;
		rate_n_flags = entries[index].rate_n_flags;
		device_timestamp = entries[index].device_timestamp;
		rxi = &entries[index].rxi;

		/*
		 * Empty the list. Will have more than one frame for A-MSDU.
		 * Empty list is valid as well since nssn indicates frames were
		 * received.
		 */
		while ((m = ml_dequeue(&entries[index].frames)) != NULL) {
			iwx_rx_frame(sc, m, chanidx, rx_pkt_status, is_shortpre,
			    rate_n_flags, device_timestamp, rxi);
			reorder_buf->num_stored--;

			/*
			 * Allow the same frame sequence number and CCMP PN for
			 * all A-MSDU subframes following the first subframe.
			 * Otherwise they would be discarded as replays.
			 */
			rxi->rxi_flags |= IEEE80211_RXI_SAME_SEQ;
			rxi->rxi_flags |= IEEE80211_RXI_HWDEC_SAME_PN;
		}

		ssn = (ssn + 1) & 0xfff;
	}
	reorder_buf->head_sn = nssn;
}
#endif /* IWX_HT */

/*
 * Handle re-ordering of frames which were de-aggregated in hardware.
 * Returns 1 if the MPDU was consumed (buffered or dropped).
 * Returns 0 if the MPDU should be passed to upper layer.
 */
#if defined(IWX_HT) /* iwx_rx_reorder */
int
iwx_rx_reorder(struct iwx_softc *sc, struct mbuf *m, int chanidx,
    struct iwx_rx_mpdu_desc *desc, int is_shortpre, int rate_n_flags,
    uint32_t device_timestamp, struct ieee80211_rxinfo *rxi,
    struct mbuf_list *ml)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_frame *wh;
	struct ieee80211_node *ni;
	struct iwx_rxba_data *rxba;
	struct iwx_reorder_buffer *buffer;
	uint32_t reorder_data = le32toh(desc->reorder_data);
	int is_amsdu = (desc->mac_flags2 & IWX_RX_MPDU_MFLG2_AMSDU);
	int last_subframe =
		(desc->amsdu_info & IWX_RX_MPDU_AMSDU_LAST_SUBFRAME);
	uint8_t tid;
	struct iwx_reorder_buf_entry *entries;
	int index;
	uint16_t nssn, sn;
	uint8_t baid, type, subtype;
	int hasqos;

	wh = mtod(m, struct ieee80211_frame *);
	hasqos = ieee80211_has_qos(wh);
	tid = hasqos ? ieee80211_get_qos(wh) & IEEE80211_QOS_TID : 0;

	type = wh->i_fc[0] & IEEE80211_FC0_TYPE_MASK;
	subtype = wh->i_fc[0] & IEEE80211_FC0_SUBTYPE_MASK;

	/*
	 * We are only interested in Block Ack requests and unicast QoS data.
	 */
	if (IEEE80211_IS_MULTICAST(wh->i_addr1))
		return 0;
	if (hasqos) {
		if (subtype & IEEE80211_FC0_SUBTYPE_NODATA)
			return 0;
	} else {
		if (type != IEEE80211_FC0_TYPE_CTL ||
		    subtype != IEEE80211_FC0_SUBTYPE_BAR)
			return 0;
	}

	baid = (reorder_data & IWX_RX_MPDU_REORDER_BAID_MASK) >>
		IWX_RX_MPDU_REORDER_BAID_SHIFT;
	if (baid == IWX_RX_REORDER_DATA_INVALID_BAID ||
	    baid >= nitems(sc->sc_rxba_data))
		return 0;

	rxba = &sc->sc_rxba_data[baid];
	if (rxba->baid == IWX_RX_REORDER_DATA_INVALID_BAID ||
	    tid != rxba->tid || rxba->sta_id != IWX_STATION_ID)
		return 0;

	if (rxba->timeout != 0)
		getmicrouptime(&rxba->last_rx);

	/* Bypass A-MPDU re-ordering in net80211. */
	rxi->rxi_flags |= IEEE80211_RXI_AMPDU_DONE;

	nssn = reorder_data & IWX_RX_MPDU_REORDER_NSSN_MASK;
	sn = (reorder_data & IWX_RX_MPDU_REORDER_SN_MASK) >>
		IWX_RX_MPDU_REORDER_SN_SHIFT;

	buffer = &rxba->reorder_buf;
	entries = &rxba->entries[0];

	if (!buffer->valid) {
		if (reorder_data & IWX_RX_MPDU_REORDER_BA_OLD_SN)
			return 0;
		buffer->valid = 1;
	}

	ni = ieee80211_find_rxnode(ic, (struct ieee80211_frame_min *)wh);
	if (type == IEEE80211_FC0_TYPE_CTL &&
	    subtype == IEEE80211_FC0_SUBTYPE_BAR) {
		iwx_release_frames(sc, ni, rxba, buffer, nssn, ml);
		goto drop;
	}

	/* drop any duplicate packets */
	if (desc->status & htole32(IWX_RX_MPDU_RES_STATUS_DUPLICATE))
		goto drop;

	/* drop any outdated packets */
	if (reorder_data & IWX_RX_MPDU_REORDER_BA_OLD_SN) {
		ic->ic_stats.is_ht_rx_frame_below_ba_winstart++;
		goto drop;
	}

	/* release immediately if allowed by nssn and no stored frames */
	if (!buffer->num_stored && SEQ_LT(sn, nssn)) {
		if (!is_amsdu || last_subframe)
			buffer->head_sn = nssn;
		ieee80211_release_node(ic, ni);
		return 0;
	}

	/*
	 * release immediately if there are no stored frames, and the sn is
	 * equal to the head.
	 * This can happen due to reorder timer, where NSSN is behind head_sn.
	 * When we released everything, and we got the next frame in the
	 * sequence, according to the NSSN we can't release immediately,
	 * while technically there is no hole and we can move forward.
	 */
	if (!buffer->num_stored && sn == buffer->head_sn) {
		if (!is_amsdu || last_subframe)
			buffer->head_sn = (buffer->head_sn + 1) & 0xfff;
		ieee80211_release_node(ic, ni);
		return 0;
	}

	index = sn % buffer->buf_size;

	if (ml_empty(&entries[index].frames)) {
		/* This data is the same for all A-MSDU subframes. */
		entries[index].chanidx = chanidx;
		entries[index].is_shortpre = is_shortpre;
		entries[index].rate_n_flags = rate_n_flags;
		entries[index].device_timestamp = device_timestamp;
		memcpy(&entries[index].rxi, rxi, sizeof(entries[index].rxi));
	}

	/* put in reorder buffer */
	ml_enqueue(&entries[index].frames, m);
	buffer->num_stored++;

	/*
	 * We cannot trust NSSN for AMSDU sub-frames that are not the last.
	 * The reason is that NSSN advances on the first sub-frame, and may
	 * cause the reorder buffer to advance before all the sub-frames arrive.
	 * Example: reorder buffer contains SN 0 & 2, and we receive AMSDU with
	 * SN 1. NSSN for first sub frame will be 3 with the result of driver
	 * releasing SN 0,1, 2. When sub-frame 1 arrives - reorder buffer is
	 * already ahead and it will be dropped.
	 * If the last sub-frame is not on this queue - we will get frame
	 * release notification with up to date NSSN.
	 */
	if (!is_amsdu || last_subframe)
		iwx_release_frames(sc, ni, rxba, buffer, nssn, ml);

	ieee80211_release_node(ic, ni);
	return 1;

drop:
	m_freem(m);
	ieee80211_release_node(ic, ni);
	return 1;
}
#endif /* IWX_HT */

/* Translate descriptor authentication into common per-frame provenance. */
int
iwx_sae_rx(struct iwx_softc *sc, struct mbuf *m,
    const struct iwx_rx_mpdu_desc *desc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	const struct ieee80211_frame *wh = mtod(m, const void *);
	const uint8_t *iv;
	uint32_t status = le32toh(desc->status);
	unsigned hdrlen, id, slot;
	const unsigned flags = IEEE80211_SAE_RX_AUTHENTICATED |
	    IEEE80211_SAE_RX_IV_PRESENT | IEEE80211_SAE_RX_MIC_STRIPPED;

	if (!ieee80211_sae_active(ic) || ic->ic_opmode == IEEE80211_M_MONITOR)
		return 0;
	if ((size_t)m->m_len < sizeof(*wh))
		return EINVAL;
	/* Group robust management retains its MMIE for software BIP. */
	if (!(wh->i_fc[1] & IEEE80211_FC1_WEP))
		return 0;
	if (sc->sc_sae_epoch == 0 || sc->sc_sae_replacing ||
	    (status & IWX_RX_MPDU_RES_STATUS_SEC_ENC_MSK) !=
	    IWX_RX_MPDU_RES_STATUS_SEC_CCM_ENC ||
	    !(status & IWX_RX_MPDU_RES_STATUS_MIC_OK))
		return EACCES;
	hdrlen = ieee80211_anyhdrsize(wh);
	if ((size_t)m->m_len < hdrlen + IEEE80211_CCMP_HDRLEN)
		return EINVAL;
	iv = mtod(m, const uint8_t *) + hdrlen;
	id = iv[3] >> 6;
	if (IEEE80211_IS_MULTICAST(wh->i_addr1))
		slot = id + 1;
	else {
		if (id != 0)
			return EACCES;
		slot = 0;
		id = IEEE80211_SAE_HW_PTK;
	}
	if (!(sc->sc_sae_keys & (1 << slot)))
		return EACCES;
	if (desc->mac_flags2 & IWX_RX_MPDU_MFLG2_AMSDU)
		return ieee80211_sae_tag_rx_amsdu(ic, m, sc->sc_sae_epoch, id,
		    IEEE80211_CIPHER_AES_CCM, flags,
		    desc->amsdu_info & IWX_RX_MPDU_AMSDU_SUBFRAME_IDX_MASK,
		    (desc->amsdu_info & IWX_RX_MPDU_AMSDU_LAST_SUBFRAME) != 0);
	return ieee80211_sae_tag_rx(ic, m, sc->sc_sae_epoch, id,
	    IEEE80211_CIPHER_AES_CCM, flags);
}

/* Normalize the documented station tail and optional pad; retain the IV.
 * This helper borrows m on both success and failure. */
int
iwx_rx_mpdu_prepare(struct ieee80211com *ic, struct mbuf *m, void *pktdata,
    size_t maxlen, size_t desc_size)
{
	const struct iwx_rx_mpdu_desc *desc = pktdata;
	struct ieee80211_frame *wh;
	uint32_t status, len, hdrlen, minimum, tail;

	if ((desc_size != sizeof(*desc) && desc_size != IWX_RX_DESC_SIZE_V1) ||
	    maxlen < desc_size)
		return EINVAL;
	status = le32toh(desc->status);
	if ((status & (IWX_RX_MPDU_RES_STATUS_CRC_OK |
	    IWX_RX_MPDU_RES_STATUS_OVERRUN_OK)) !=
	    (IWX_RX_MPDU_RES_STATUS_CRC_OK | IWX_RX_MPDU_RES_STATUS_OVERRUN_OK))
		return EIO;
	len = le16toh(desc->mpdu_len);
	minimum = ic->ic_opmode == IEEE80211_M_MONITOR ?
	    sizeof(struct ieee80211_frame_cts) : sizeof(*wh);
	if (len < minimum || len > maxlen - desc_size)
		return EINVAL;
	/* This combined field alone cannot distinguish MIC from FCS. */
	if (ic->ic_opmode != IEEE80211_M_MONITOR) {
		tail = (desc->mac_flags1 & IWX_RX_MPDU_MFLG1_MIC_CRC_LEN_MASK) >>
		    IWX_RX_MPDU_MFLG1_MIC_CRC_LEN_SHIFT;
		if (tail > len - minimum)
			return EINVAL;
		len -= tail;
	}
	m->m_data = (uint8_t *)pktdata + desc_size;
	m->m_pkthdr.len = m->m_len = len;
	if (!(desc->mac_flags2 & IWX_RX_MPDU_MFLG2_PAD))
		return 0;
	wh = mtod(m, struct ieee80211_frame *);
	if ((wh->i_fc[0] & IEEE80211_FC0_TYPE_MASK) == IEEE80211_FC0_TYPE_CTL) {
		switch (wh->i_fc[0] & IEEE80211_FC0_SUBTYPE_MASK) {
		case IEEE80211_FC0_SUBTYPE_CTS:
			hdrlen = sizeof(struct ieee80211_frame_cts);
			break;
		case IEEE80211_FC0_SUBTYPE_ACK:
			hdrlen = sizeof(struct ieee80211_frame_ack);
			break;
		default:
			hdrlen = sizeof(struct ieee80211_frame_min);
			break;
		}
	} else
		hdrlen = ieee80211_anyhdrsize(wh);
	if ((wh->i_fc[1] & IEEE80211_FC1_WEP) &&
	    (status & IWX_RX_MPDU_RES_STATUS_SEC_ENC_MSK) ==
	    IWX_RX_MPDU_RES_STATUS_SEC_CCM_ENC)
		hdrlen += IEEE80211_CCMP_HDRLEN;
	if (hdrlen > len || len - hdrlen < 2)
		return EINVAL;
	memmove(m->m_data + 2, m->m_data, hdrlen);
	m_adj(m, 2);
	return 0;
}

void
iwx_rx_mpdu_mq(struct iwx_softc *sc, struct mbuf *m, void *pktdata,
    size_t maxlen)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_rxinfo rxi;
	struct iwx_rx_mpdu_desc *desc = pktdata;
	uint32_t rate_n_flags, device_timestamp;
	int rssi;
	uint8_t chanidx;
	uint16_t phy_info;
	size_t desc_size = sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210 ?
	    sizeof(*desc) : IWX_RX_DESC_SIZE_V1;

	if (iwx_rx_mpdu_prepare(ic, m, pktdata, maxlen, desc_size) != 0) {
		if_statinc(IC2IFP(ic), if_ierrors);
		m_freem(m);
		return;
	}
	if (iwx_sae_rx(sc, m, desc) != 0) {
		if_statinc(IC2IFP(ic), if_ierrors);
		m_freem(m);
		return;
	}

	memset(&rxi, 0, sizeof(rxi));

	/*
	 * Hardware de-aggregates A-MSDUs and copies the same MAC header
	 * in place for each subframe. But it leaves the 'A-MSDU present'
	 * bit set in the frame header. We need to clear this bit ourselves.
	 * (XXX This workaround is not required on AX200/AX201 devices that
	 * have been tested by me, but it's unclear when this problem was
	 * fixed in the hardware. It definitely affects the 9k generation.
	 * Leaving this in place for now since some 9k/AX200 hybrids seem
	 * to exist that we may eventually add support for.)
	 *
	 * And we must allow the same CCMP PN for subframes following the
	 * first subframe. Otherwise they would be discarded as replays.
	 */
	if (!ieee80211_sae_active(ic) &&
	    (desc->mac_flags2 & IWX_RX_MPDU_MFLG2_AMSDU)) {
		struct ieee80211_frame *wh = mtod(m, struct ieee80211_frame *);
		uint8_t subframe_idx = (desc->amsdu_info &
		    IWX_RX_MPDU_AMSDU_SUBFRAME_IDX_MASK);
		if (subframe_idx > 0)
			rxi.rxi_flags |= IEEE80211_RXI_HWDEC_SAME_PN;
		if (ieee80211_has_qos(wh) && ieee80211_has_addr4(wh) &&
		    (size_t)m->m_len >= sizeof(struct ieee80211_qosframe_addr4)) {
			struct ieee80211_qosframe_addr4 *qwh4 = mtod(m,
			    struct ieee80211_qosframe_addr4 *);
			qwh4->i_qos[0] &= htole16(~IEEE80211_QOS_AMSDU);
		} else if (ieee80211_has_qos(wh) &&
		    (size_t)m->m_len >= sizeof(struct ieee80211_qosframe)) {
			struct ieee80211_qosframe *qwh = mtod(m,
			    struct ieee80211_qosframe *);
			qwh->i_qos[0] &= htole16(~IEEE80211_QOS_AMSDU);
		}
	}

	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210) {
		rate_n_flags = le32toh(desc->v3.rate_n_flags);
		chanidx = desc->v3.channel;
		device_timestamp = le32toh(desc->v3.gp2_on_air_rise);
	} else {
		rate_n_flags = le32toh(desc->v1.rate_n_flags);
		chanidx = desc->v1.channel;
		device_timestamp = le32toh(desc->v1.gp2_on_air_rise);
	}

	phy_info = le16toh(desc->phy_info);

	rssi = iwx_rxmq_get_signal_strength(sc, desc);
	rssi = (0 - IWX_MIN_DBM) + rssi;	/* normalize */

	rxi.rxi_rssi = rssi;
	rxi.rxi_tstamp = device_timestamp;
	rxi.rxi_chan = chanidx;

	{
		struct ieee80211_frame *dwh = mtod(m, struct ieee80211_frame *);

		if ((dwh->i_fc[0] & IEEE80211_FC0_TYPE_MASK) ==
		    IEEE80211_FC0_TYPE_DATA &&
		    !IEEE80211_IS_MULTICAST(dwh->i_addr1)) {
			sc->sc_dbg_rx_frames++;
			sc->sc_dbg_rx_mod[(rate_n_flags >> 8) & 7]++;
			sc->sc_dbg_rx_rate = rate_n_flags;
		}
	}
	if (!iwx_ba_rx_input(sc, m, desc, chanidx, le32toh(desc->status),
	    (phy_info & IWX_RX_MPDU_PHY_SHORT_PREAMBLE), rate_n_flags,
	    device_timestamp, &rxi))
		iwx_rx_frame(sc, m, chanidx, le32toh(desc->status),
		    (phy_info & IWX_RX_MPDU_PHY_SHORT_PREAMBLE),
		    rate_n_flags, device_timestamp, &rxi);
	iwx_dbg_report(sc);
}

void
iwx_clear_tx_desc(struct iwx_softc *sc, struct iwx_tx_ring *ring, int idx)
{
	struct iwx_tfh_tfd *desc = &ring->desc[idx];
	uint8_t num_tbs = le16toh(desc->num_tbs) & 0x1f;
	int i;

	/* First TB is never cleared - it is bidirectional DMA data. */
	for (i = 1; i < num_tbs; i++) {
		struct iwx_tfh_tb *tb = &desc->tbs[i];
		memset(tb, 0, sizeof(*tb));
	}
	desc->num_tbs = htole16(1);

	bus_dmamap_sync(sc->sc_dmat, ring->desc_dma.map,
	    (char *)(void *)desc - (char *)(void *)ring->desc_dma.vaddr,
	    sizeof(*desc), BUS_DMASYNC_PREWRITE);
}

void
iwx_txd_done(struct iwx_softc *sc, struct iwx_tx_data *txd)
{
	bus_dmamap_sync(sc->sc_dmat, txd->map, 0, txd->map->dm_mapsize,
	    BUS_DMASYNC_POSTWRITE);
	bus_dmamap_unload(sc->sc_dmat, txd->map);
	m_freem(txd->m);
	txd->m = NULL;

	KASSERT(txd->in);
	ieee80211_release_node(ic, &txd->in->in_ni);
	txd->in = NULL;
}

void
iwx_txq_advance(struct iwx_softc *sc, struct iwx_tx_ring *ring, uint16_t idx)
{
	static const struct timeval interval = { 1, 0 };
 	struct iwx_tx_data *txd;
	int queued = ring->queued;
	int mask = sc->max_tfd_queue_size - 1;

	/*
	 * The firmware can release only the slots from the tail to the
	 * next free slot, as Linux iwl_txq_used() checks.  Another index
	 * makes the loop go round the ring.  Then it frees frames that the
	 * firmware still sends.
	 */
	if (((idx - ring->tail_hw) & mask) >
	    ((ring->cur_hw - ring->tail_hw) & mask)) {
		sc->sc_txq_bad_idx++;
		if (ratecheck(&sc->sc_txq_bad_last, &interval))
			printf("%s: TX queue %d: release index %u is not in "
			    "%d..%d, ignored (%u so far)\n",
			    device_xname(sc->sc_dev), ring->qid, idx,
			    (int)ring->tail_hw, (int)ring->cur_hw,
			    sc->sc_txq_bad_idx);
		return;
	}

	while (ring->tail_hw != idx) {
		txd = &ring->data[ring->tail];
		if (txd->m != NULL) {
			iwx_clear_tx_desc(sc, ring, ring->tail);
			iwx_tx_update_byte_tbl(sc, ring, ring->tail, 0, 0);
			iwx_txd_done(sc, txd);
			ring->queued--;
		}
		ring->tail = (ring->tail + 1) % IWX_TX_RING_COUNT;
		ring->tail_hw = (ring->tail_hw + 1) % sc->max_tfd_queue_size;
	}

	/*
	 * As Linux iwl_txq_progress(): the watchdog stays while frames are
	 * on the queue.  Only a released frame restarts its count; an
	 * answer of the firmware by itself is no progress.
	 */
	if (ring->queued == 0)
		sc->sc_tx_timer[ring->qid] = 0;
	else if (ring->queued < queued) {
		sc->sc_tx_timer[ring->qid] = IWX_TX_WD_SECS;
		IC2IFP(&sc->sc_ic)->if_timer = 1;
	}
}

void
iwx_rx_tx_cmd(struct iwx_softc *sc, struct iwx_rx_packet *pkt,
    struct iwx_rx_data *data)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ifnet *ifp = IC2IFP(ic);
	struct iwx_cmd_header *cmd_hdr = &pkt->hdr;
	int qid = cmd_hdr->qid, status, txfail;
	struct iwx_tx_ring *ring = &sc->txq[qid];
	struct iwx_tx_resp *tx_resp = (void *)pkt->data;
	uint32_t ssn;
	uint32_t len = iwx_rx_packet_len(pkt);

	bus_dmamap_sync(sc->sc_dmat, data->map, 0, IWX_RBUF_SIZE,
	    BUS_DMASYNC_POSTREAD);

	/* Sanity checks. */
	if (sizeof(*tx_resp) > len)
		return;
	if (qid < IWX_FIRST_AGG_TX_QUEUE && tx_resp->frame_count > 1)
		return;
	if (qid >= IWX_FIRST_AGG_TX_QUEUE && sizeof(*tx_resp) + sizeof(ssn) +
	    tx_resp->frame_count * sizeof(tx_resp->status) > len)
		return;

	if (tx_resp->frame_count > 1) /* A-MPDU */
		return;

	status = le16toh(tx_resp->status.status) & IWX_TX_STATUS_MSK;
	txfail = (status != IWX_TX_STATUS_SUCCESS &&
	    status != IWX_TX_STATUS_DIRECT_DONE);

	if (txfail) {
		if_statinc(ifp, if_oerrors);
		sc->sc_dbg_tx_fail++;
		sc->sc_dbg_tx_status[sc->sc_dbg_tx_nstatus++ %
		    nitems(sc->sc_dbg_tx_status)] = le16toh(tx_resp->status.status);
	} else
		sc->sc_dbg_tx_ok++;
	sc->sc_dbg_tx_retries += tx_resp->failure_frame;
	if (qid >= sc->first_data_qid)
		sc->sc_dbg_tx_rate = le32toh(tx_resp->initial_rate);
	iwx_dbg_report(sc);

	/*
	 * On hardware supported by iwx(4) the SSN counter corresponds
	 * to a Tx ring index rather than a sequence number.
	 * Frames up to this index (non-inclusive) can now be freed.
	 */
	memcpy(&ssn, &tx_resp->status + tx_resp->frame_count, sizeof(ssn));
	ssn = le32toh(ssn);
	if (ssn < (uint32_t)sc->max_tfd_queue_size) {
		iwx_txq_advance(sc, ring, ssn);
		iwx_clear_oactive(sc, ring);
	}
}

/*
 * The stack calls if_start only for a frame that it could queue.  With a
 * full send queue, the driver must start again after each pause.
 */
void
iwx_tx_resume(struct iwx_softc *sc)
{
	struct ifnet *ifp = IC2IFP(&sc->sc_ic);

	if (!IFQ_IS_EMPTY(&ifp->if_snd))
		(*ifp->if_start)(ifp);
}

void
iwx_clear_oactive(struct iwx_softc *sc, struct iwx_tx_ring *ring)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ifnet *ifp = IC2IFP(ic);

	if (ring->queued < IWX_TX_RING_LOMARK) {
		sc->qfullmsk &= ~(1 << ring->qid);
		if (sc->qfullmsk == 0 && (ifp->if_flags & IFF_OACTIVE)) {
			ifp->if_flags &= ~IFF_OACTIVE;
			/*
			 * Well, we're in interrupt context, but then again
			 * I guess net80211 does all sorts of stunts in
			 * interrupt context, so maybe this is no biggie.
			 */
			(*ifp->if_start)(ifp);
		}
	}
}
#if defined(IWX_HT) /* iwx_rx_compressed_ba */

void
iwx_rx_compressed_ba(struct iwx_softc *sc, struct iwx_rx_packet *pkt)
{
	struct iwx_compressed_ba_notif *ba_res = (void *)pkt->data;
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_node *ni;
	struct ieee80211_tx_ba *ba;
	struct iwx_node *in;
	struct iwx_tx_ring *ring;
	uint16_t i, tfd_cnt, ra_tid_cnt, idx;
	int qid;

	if (ic->ic_state != IEEE80211_S_RUN)
		return;

	if (iwx_rx_packet_payload_len(pkt) < sizeof(*ba_res))
		return;

	if (ba_res->sta_id != IWX_STATION_ID)
		return;

	ni = ic->ic_bss;
	in = (void *)ni;

	tfd_cnt = le16toh(ba_res->tfd_cnt);
	ra_tid_cnt = le16toh(ba_res->ra_tid_cnt);
	if (!tfd_cnt || iwx_rx_packet_payload_len(pkt) < (sizeof(*ba_res) +
	    sizeof(ba_res->ra_tid[0]) * ra_tid_cnt +
	    sizeof(ba_res->tfd[0]) * tfd_cnt))
		return;

	for (i = 0; i < tfd_cnt; i++) {
		struct iwx_compressed_ba_tfd *ba_tfd = &ba_res->tfd[i];
		uint8_t tid;

		tid = ba_tfd->tid;
		if (tid >= nitems(sc->aggqid))
			continue;

		qid = sc->aggqid[tid];
		if (qid != htole16(ba_tfd->q_num))
			continue;

		ring = &sc->txq[qid];

		ba = &ni->ni_tx_ba[tid];
		if (ba->ba_state != IEEE80211_BA_AGREED)
			continue;

		idx = le16toh(ba_tfd->tfd_index);
		iwx_txq_advance(sc, ring, idx);
		iwx_clear_oactive(sc, ring);
	}
}
#endif /* IWX_HT */

void
iwx_rx_bmiss(struct iwx_softc *sc, struct iwx_rx_packet *pkt,
    struct iwx_rx_data *data)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_missed_beacons_notif *mbn = (void *)pkt->data;
	uint32_t missed, level;

	/* Only the first two words are used. */
	if ((ic->ic_opmode != IEEE80211_M_STA) ||
	    (ic->ic_state != IEEE80211_S_RUN) ||
	    iwx_rx_packet_payload_len(pkt) < 2 * sizeof(uint32_t))
		return;

	bus_dmamap_sync(sc->sc_dmat, data->map, sizeof(*pkt),
	    sizeof(struct iwx_missed_beacons_notif), BUS_DMASYNC_POSTREAD);

	/*
	 * The link ID or MAC ID comes first in every version of this
	 * notification, then the beacons missed since the last one heard.
	 */
	missed = le32toh(mbn->consec_missed_beacons_since_last_rx);
	level = sc->sc_bmiss_level;
	if (!iwx_ht_bmiss(missed, &sc->sc_bmiss_level))
		return;
	/* After a followed channel switch its own timer decides. */
	if (sc->sc_csa_wait)
		return;
	/* A count left over from an earlier run must not skip the probe. */
	if (level == 0)
		ic->ic_bmiss_count = 0;
	if (ic->ic_bmiss_count == 0) {
		if (ic->ic_ifp->if_flags & IFF_DEBUG)
			printf("%s: %u beacons missed from %s, probing\n",
			    device_xname(sc->sc_dev), missed,
			    ether_sprintf(ic->ic_bss->ni_macaddr));
		/*
		 * Counts once and sends a directed probe request; a beacon
		 * or probe response from the AP clears the count again.
		 * The legacy ieee80211_send_mgmt() used here before has no
		 * probe request and failed, so a lost AP went unnoticed.
		 */
		ieee80211_beacon_miss(ic);
		return;
	}
	/*
	 * The AP stayed silent after the probe.  Restart the interface,
	 * which scans and associates again; leaving RUN for SCAN directly
	 * is a path this driver has never run on hardware.
	 */
	printf("%s: lost the AP %s (%u beacons missed), restarting\n",
	    device_xname(sc->sc_dev), ether_sprintf(ic->ic_bss->ni_macaddr),
	    missed);
	ic->ic_bmiss_count = 0;
	if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) == 0)
		task_add(sc->sc_initq, &sc->init_task);

}

int
iwx_binding_cmd(struct iwx_softc *sc, struct iwx_node *in, uint32_t action)
{
	struct iwx_binding_cmd cmd;
	struct iwx_phy_ctxt *phyctxt = in->in_phyctxt;
	uint32_t mac_id = IWX_FW_CMD_ID_AND_COLOR(in->in_id, in->in_color);
	int i, err, active = (sc->sc_flags & IWX_FLAG_BINDING_ACTIVE);
	uint32_t status;

	/* No need to bind with MLD firmware. */
	if (sc->sc_use_mld_api)
		return 0;
	
	if (action == IWX_FW_CTXT_ACTION_ADD && active)
		panic("binding already added");
	if (action == IWX_FW_CTXT_ACTION_REMOVE && !active)
		panic("binding already removed");

	if (phyctxt == NULL) /* XXX race with iwx_stop() */
		return EINVAL;

	memset(&cmd, 0, sizeof(cmd));

	cmd.id_and_color
	    = htole32(IWX_FW_CMD_ID_AND_COLOR(phyctxt->id, phyctxt->color));
	cmd.action = htole32(action);
	cmd.phy = htole32(IWX_FW_CMD_ID_AND_COLOR(phyctxt->id, phyctxt->color));

	cmd.macs[0] = htole32(mac_id);
	for (i = 1; i < IWX_MAX_MACS_IN_BINDING; i++)
		cmd.macs[i] = htole32(IWX_FW_CTXT_INVALID);

	if (IEEE80211_IS_CHAN_2GHZ(phyctxt->channel) ||
	    !isset(sc->sc_enabled_capa, IWX_UCODE_TLV_CAPA_CDB_SUPPORT))
		cmd.lmac_id = htole32(IWX_LMAC_24G_INDEX);
	else
		cmd.lmac_id = htole32(IWX_LMAC_5G_INDEX);

	status = 0;
	err = iwx_send_cmd_pdu_status(sc, IWX_BINDING_CONTEXT_CMD, sizeof(cmd),
	    &cmd, &status);
	if (err == 0 && status != 0)
		err = EIO;

	return err;
}
#if defined(IWX_HT) /* iwx_get_vht_ctrl_pos */

uint8_t
iwx_get_vht_ctrl_pos(struct ieee80211com *ic, struct ieee80211_channel *chan)
{
	int center_idx = ic->ic_bss->ni_vht_chan_center_freq_idx0;
	int primary_idx = ic->ic_bss->ni_primary_chan;
	/*
	 * The FW is expected to check the control channel position only
	 * when in HT/VHT and the channel width is not 20MHz. Return
	 * this value as the default one:
	 */
	uint8_t pos = IWX_PHY_VHT_CTRL_POS_1_BELOW;

	switch (primary_idx - center_idx) {
	case -14:
		pos = IWX_PHY_VHT_CTRL_POS_4_BELOW;
		break;
	case -10:
		pos = IWX_PHY_VHT_CTRL_POS_3_BELOW;
		break;
	case -6:
		pos = IWX_PHY_VHT_CTRL_POS_2_BELOW;
		break;
	case -2:
		pos = IWX_PHY_VHT_CTRL_POS_1_BELOW;
		break;
	case 2:
		pos = IWX_PHY_VHT_CTRL_POS_1_ABOVE;
		break;
	case 6:
		pos = IWX_PHY_VHT_CTRL_POS_2_ABOVE;
		break;
	case 10:
		pos = IWX_PHY_VHT_CTRL_POS_3_ABOVE;
		break;
	case 14:
		pos = IWX_PHY_VHT_CTRL_POS_4_ABOVE;
		break;
	default:
		break;
	}

	return pos;
}
#endif /* IWX_HT */

/*
 * Linux sends rxchain_info in the PHY context only when RLC_CONFIG_CMD is
 * older than version 2; from version 3 RLC is offloaded and, in PHY context
 * v5/v6, the same word holds sbb_bandwidth/ctrl_loc/puncture_mask.
 */
static int
iwx_rlc_ver_below_2(struct iwx_softc *sc)
{
	int ver = iwx_lookup_cmd_ver(sc, IWX_DATA_PATH_GROUP,
	    IWX_RLC_CONFIG_CMD);

	return ver == IWX_FW_CMD_VER_UNKNOWN || ver < 2;
}

int
iwx_phy_ctxt_cmd_uhb_v3_v4(struct iwx_softc *sc, struct iwx_phy_ctxt *ctxt,
    uint8_t chains_static, uint8_t chains_dynamic, uint32_t action, uint8_t sco,
    uint8_t vht_chan_width, int cmdver)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_phy_context_cmd_uhb cmd;
	uint8_t active_cnt, idle_cnt;
	struct ieee80211_channel *chan = ctxt->channel;

	memset(&cmd, 0, sizeof(cmd));
	cmd.id_and_color = htole32(IWX_FW_CMD_ID_AND_COLOR(ctxt->id,
	    ctxt->color));
	cmd.action = htole32(action);

	if (IEEE80211_IS_CHAN_2GHZ(ctxt->channel) ||
	    !isset(sc->sc_enabled_capa, IWX_UCODE_TLV_CAPA_CDB_SUPPORT))
		cmd.lmac_id = htole32(IWX_LMAC_24G_INDEX);
	else
		cmd.lmac_id = htole32(IWX_LMAC_5G_INDEX);

	cmd.ci.band = IEEE80211_IS_CHAN_2GHZ(chan) ?
	    IWX_PHY_BAND_24 : IWX_PHY_BAND_5;
	cmd.ci.channel = htole32(ieee80211_chan2ieee(ic, chan));
	iwx_phy_ctxt_layout(sc, sco, vht_chan_width, &cmd.ci.width,
	    &cmd.ci.ctrl_pos);

	if (iwx_rlc_ver_below_2(sc)) {
		idle_cnt = chains_static;
		active_cnt = chains_dynamic;
		cmd.rxchain_info = htole32(iwx_fw_valid_rx_ant(sc) <<
		    IWX_PHY_RX_CHAIN_VALID_POS);
		cmd.rxchain_info |= htole32(idle_cnt <<
		    IWX_PHY_RX_CHAIN_CNT_POS);
		cmd.rxchain_info |= htole32(active_cnt <<
		    IWX_PHY_RX_CHAIN_MIMO_CNT_POS);
	}

	/* PHY_CONTEXT v5+: secondary control channel on the other side. */
	if (cmdver >= 5)
		cmd.reserved = htole32(cmd.ci.ctrl_pos ^ IWX_PHY_CTRL_POS_ABOVE);

	return iwx_send_cmd_pdu(sc, IWX_PHY_CONTEXT_CMD, 0, sizeof(cmd), &cmd);
}

int
iwx_phy_ctxt_cmd_v3_v4(struct iwx_softc *sc, struct iwx_phy_ctxt *ctxt,
    uint8_t chains_static, uint8_t chains_dynamic, uint32_t action, uint8_t sco,
    uint8_t vht_chan_width, int cmdver)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_phy_context_cmd cmd;
	uint8_t active_cnt, idle_cnt;
	struct ieee80211_channel *chan = ctxt->channel;

	memset(&cmd, 0, sizeof(cmd));
	cmd.id_and_color = htole32(IWX_FW_CMD_ID_AND_COLOR(ctxt->id,
	    ctxt->color));
	cmd.action = htole32(action);

	if (IEEE80211_IS_CHAN_2GHZ(ctxt->channel) ||
	    !isset(sc->sc_enabled_capa, IWX_UCODE_TLV_CAPA_CDB_SUPPORT))
		cmd.lmac_id = htole32(IWX_LMAC_24G_INDEX);
	else
		cmd.lmac_id = htole32(IWX_LMAC_5G_INDEX);

	cmd.ci.band = IEEE80211_IS_CHAN_2GHZ(chan) ?
	    IWX_PHY_BAND_24 : IWX_PHY_BAND_5;
	cmd.ci.channel = ieee80211_chan2ieee(ic, chan);
	iwx_phy_ctxt_layout(sc, sco, vht_chan_width, &cmd.ci.width,
	    &cmd.ci.ctrl_pos);

	if (iwx_rlc_ver_below_2(sc)) {
		idle_cnt = chains_static;
		active_cnt = chains_dynamic;
		cmd.rxchain_info = htole32(iwx_fw_valid_rx_ant(sc) <<
		    IWX_PHY_RX_CHAIN_VALID_POS);
		cmd.rxchain_info |= htole32(idle_cnt <<
		    IWX_PHY_RX_CHAIN_CNT_POS);
		cmd.rxchain_info |= htole32(active_cnt <<
		    IWX_PHY_RX_CHAIN_MIMO_CNT_POS);
	}

	/* PHY_CONTEXT v5+: secondary control channel on the other side. */
	if (cmdver >= 5)
		cmd.reserved = htole32(cmd.ci.ctrl_pos ^ IWX_PHY_CTRL_POS_ABOVE);

	return iwx_send_cmd_pdu(sc, IWX_PHY_CONTEXT_CMD, 0, sizeof(cmd), &cmd);
}

int
iwx_phy_ctxt_cmd(struct iwx_softc *sc, struct iwx_phy_ctxt *ctxt,
    uint8_t chains_static, uint8_t chains_dynamic, uint32_t action,
    uint32_t apply_time, uint8_t sco, uint8_t vht_chan_width)
{
	int cmdver;

	cmdver = iwx_lookup_cmd_ver(sc, IWX_LONG_GROUP, IWX_PHY_CONTEXT_CMD);
	if (cmdver < 3 || cmdver > 6) {
		printf("%s: firmware does not support phy-context-cmd v%d\n",
		    device_xname(sc->sc_dev), cmdver);
		return ENOTSUP;
	}

	/*
	 * Intel increased the size of the fw_channel_info struct and neglected
	 * to bump the phy_context_cmd struct, which contains an fw_channel_info
	 * member in the middle.
	 * To keep things simple we use a separate function to handle the larger
	 * variant of the phy context command.
	 */
	if (isset(sc->sc_enabled_capa, IWX_UCODE_TLV_CAPA_ULTRA_HB_CHANNELS)) {
		return iwx_phy_ctxt_cmd_uhb_v3_v4(sc, ctxt, chains_static,
		    chains_dynamic, action, sco, vht_chan_width, cmdver);
	}

	return iwx_phy_ctxt_cmd_v3_v4(sc, ctxt, chains_static, chains_dynamic,
	    action, sco, vht_chan_width, cmdver);
}

int
iwx_send_cmd(struct iwx_softc *sc, struct iwx_host_cmd *hcmd)
{
	struct iwx_tx_ring *ring = &sc->txq[IWX_DQA_CMD_QUEUE];
	struct iwx_tfh_tfd *desc;
	struct iwx_tx_data *txdata;
	struct iwx_device_cmd *cmd;
	struct mbuf *m;
	bus_addr_t paddr;
	uint64_t addr;
	int err = 0, i, paylen, off, s;
	int idx, code, async, group_id;
	size_t hdrlen, datasz;
	uint8_t *data;
	int generation = sc->sc_generation;

	code = hcmd->id;
	async = hcmd->flags & IWX_CMD_ASYNC;
	idx = ring->cur;

	for (i = 0, paylen = 0; i < (int)nitems(hcmd->len); i++) {
		paylen += hcmd->len[i];
	}

	/* If this command waits for a response, allocate response buffer. */
	hcmd->resp_pkt = NULL;
	if (hcmd->flags & IWX_CMD_WANT_RESP) {
		uint8_t *resp_buf;
		KASSERT(!async);
		KASSERT(hcmd->resp_pkt_len >= sizeof(struct iwx_rx_packet));
		KASSERT(hcmd->resp_pkt_len <= IWX_CMD_RESP_MAX);
		if (sc->sc_cmd_resp_pkt[idx] != NULL)
			return ENOSPC;
		resp_buf = malloc(hcmd->resp_pkt_len, M_DEVBUF,
		    M_NOWAIT | M_ZERO);
		if (resp_buf == NULL)
			return ENOMEM;
		sc->sc_cmd_resp_pkt[idx] = resp_buf;
		sc->sc_cmd_resp_len[idx] = hcmd->resp_pkt_len;
	} else {
		sc->sc_cmd_resp_pkt[idx] = NULL;
	}

	s = splnet();

	desc = &ring->desc[idx];
	txdata = &ring->data[idx];

	/*
	 * XXX Intel inside (tm)
	 * Firmware API versions >= 50 reject old-style commands in
	 * group 0 with a "BAD_COMMAND" firmware error. We must pretend
	 * that such commands were in the LONG_GROUP instead in order
	 * for firmware to accept them.
	 */
	if (iwx_cmd_groupid(code) == 0) {
		code = IWX_WIDE_ID(IWX_LONG_GROUP, code);
		txdata->flags |= IWX_TXDATA_FLAG_CMD_IS_NARROW;
	} else
		txdata->flags &= ~IWX_TXDATA_FLAG_CMD_IS_NARROW;

	group_id = iwx_cmd_groupid(code);

	hdrlen = sizeof(cmd->hdr_wide);
	datasz = sizeof(cmd->data_wide);

	if ((size_t)paylen > datasz) {
		/* Command is too large to fit in pre-allocated space. */
		size_t totlen = hdrlen + paylen;
		if ((size_t)paylen > IWX_MAX_CMD_PAYLOAD_SIZE) {
			printf("%s: firmware command too long (%llu bytes)\n",
			    device_xname(sc->sc_dev), (unsigned long long)totlen);
			err = EINVAL;
			goto out;
		}
		m = m_gethdr(M_DONTWAIT, MT_DATA);
		if (m != NULL)
			MEXTMALLOC(m, totlen, M_DONTWAIT);
		if (m != NULL && (m->m_flags & M_EXT) == 0) {
			m_freem(m);
			m = NULL;
		}
		if (m == NULL) {
			printf("%s: could not get fw cmd mbuf (%llu bytes)\n",
			    device_xname(sc->sc_dev), (unsigned long long)totlen);
			err = ENOMEM;
			goto out;
		}
		cmd = mtod(m, struct iwx_device_cmd *);
		err = bus_dmamap_load(sc->sc_dmat, txdata->map, cmd,
		    totlen, NULL, BUS_DMA_NOWAIT | BUS_DMA_WRITE);
		if (err) {
			printf("%s: could not load fw cmd mbuf (%llu bytes)\n",
			    device_xname(sc->sc_dev), (unsigned long long)totlen);
			m_freem(m);
			goto out;
		}
		txdata->m = m; /* mbuf will be freed in iwx_cmd_done() */
		paddr = txdata->map->dm_segs[0].ds_addr;
	} else {
		cmd = &ring->cmd[idx];
		paddr = txdata->cmd_paddr;
	}

	memset(cmd, 0, sizeof(*cmd));
	cmd->hdr_wide.opcode = iwx_cmd_opcode(code);
	cmd->hdr_wide.group_id = group_id;
	cmd->hdr_wide.qid = ring->qid;
	cmd->hdr_wide.idx = idx;
	cmd->hdr_wide.length = htole16(paylen);
	cmd->hdr_wide.version = iwx_cmd_version(code);
	data = cmd->data_wide;

	for (i = 0, off = 0; i < (int)nitems(hcmd->data); i++) {
		if (hcmd->len[i] == 0)
			continue;
		memcpy(data + off, hcmd->data[i], hcmd->len[i]);
		off += hcmd->len[i];
	}
	KASSERT(off == paylen);

	desc->tbs[0].tb_len = htole16(MIN(hdrlen + paylen, IWX_FIRST_TB_SIZE));
	addr = htole64(paddr);
	memcpy(&desc->tbs[0].addr, &addr, sizeof(addr));
	if (hdrlen + paylen > IWX_FIRST_TB_SIZE) {
		desc->tbs[1].tb_len = htole16(hdrlen + paylen -
		    IWX_FIRST_TB_SIZE);
		addr = htole64(paddr + IWX_FIRST_TB_SIZE);
		memcpy(&desc->tbs[1].addr, &addr, sizeof(addr));
		desc->num_tbs = htole16(2);
	} else
		desc->num_tbs = htole16(1);

	if ((size_t)paylen > datasz) {
		bus_dmamap_sync(sc->sc_dmat, txdata->map, 0,
		    hdrlen + paylen, BUS_DMASYNC_PREWRITE);
	} else {
		bus_dmamap_sync(sc->sc_dmat, ring->cmd_dma.map,
		    (char *)(void *)cmd - (char *)(void *)ring->cmd_dma.vaddr,
		    hdrlen + paylen, BUS_DMASYNC_PREWRITE);
	}
	bus_dmamap_sync(sc->sc_dmat, ring->desc_dma.map,
	    (char *)(void *)desc - (char *)(void *)ring->desc_dma.vaddr,
	    sizeof (*desc), BUS_DMASYNC_PREWRITE);
	/* Kick command ring. */
	DPRINTF(("%s: sending command 0x%x\n", __func__, code));
	ring->queued++;
	ring->cur = (ring->cur + 1) % IWX_TX_RING_COUNT;
	ring->cur_hw = (ring->cur_hw + 1) % sc->max_tfd_queue_size;
	IWX_WRITE(sc, IWX_HBUS_TARG_WRPTR, ring->qid << 16 | ring->cur_hw);

	if (!async) {
		err = tsleep_nsec(desc, PCATCH, "iwxcmd", SEC_TO_NSEC(1));
		if (err == 0) {
			/* if hardware is no longer up, return error */
			if (generation != sc->sc_generation) {
				err = ENXIO;
				goto out;
			}

			/* Response buffer will be freed in iwx_free_resp(). */
			hcmd->resp_pkt = (void *)sc->sc_cmd_resp_pkt[idx];
			sc->sc_cmd_resp_pkt[idx] = NULL;
		} else if (generation == sc->sc_generation) {
			iwx_free(sc->sc_cmd_resp_pkt[idx], M_DEVBUF,
			    sc->sc_cmd_resp_len[idx]);
			sc->sc_cmd_resp_pkt[idx] = NULL;
		}
	}
 out:
	splx(s);

	return err;
}

int
iwx_send_cmd_pdu(struct iwx_softc *sc, uint32_t id, uint32_t flags,
    uint16_t len, const void *data)
{
	struct iwx_host_cmd cmd = {
		.id = id,
		.len = { len, },
		.data = { data, },
		.flags = flags,
	};

	return iwx_send_cmd(sc, &cmd);
}

int
iwx_send_cmd_status(struct iwx_softc *sc, struct iwx_host_cmd *cmd,
    uint32_t *status)
{
	struct iwx_rx_packet *pkt;
	struct iwx_cmd_response *resp;
	int err, resp_len;

	KASSERT((cmd->flags & IWX_CMD_WANT_RESP) == 0);
	cmd->flags |= IWX_CMD_WANT_RESP;
	cmd->resp_pkt_len = sizeof(*pkt) + sizeof(*resp);

	err = iwx_send_cmd(sc, cmd);
	if (err)
		return err;

	pkt = cmd->resp_pkt;
	if (pkt == NULL || (pkt->hdr.flags & IWX_CMD_FAILED_MSK))
		return EIO;

	resp_len = iwx_rx_packet_payload_len(pkt);
	if (resp_len != sizeof(*resp)) {
		iwx_free_resp(sc, cmd);
		return EIO;
	}

	resp = (void *)pkt->data;
	*status = le32toh(resp->status);
	iwx_free_resp(sc, cmd);
	return 0;
}

int
iwx_send_cmd_pdu_status(struct iwx_softc *sc, uint32_t id, uint16_t len,
    const void *data, uint32_t *status)
{
	struct iwx_host_cmd cmd = {
		.id = id,
		.len = { len, },
		.data = { data, },
	};

	return iwx_send_cmd_status(sc, &cmd, status);
}

void
iwx_free_resp(struct iwx_softc *sc, struct iwx_host_cmd *hcmd)
{
	KASSERT((hcmd->flags & (IWX_CMD_WANT_RESP)) == IWX_CMD_WANT_RESP);
	iwx_free(hcmd->resp_pkt, M_DEVBUF, hcmd->resp_pkt_len);
	hcmd->resp_pkt = NULL;
}

void
iwx_cmd_done(struct iwx_softc *sc, int qid, int idx, int code)
{
	struct iwx_tx_ring *ring = &sc->txq[IWX_DQA_CMD_QUEUE];
	struct iwx_tx_data *data;

	if (qid != IWX_DQA_CMD_QUEUE) {
		return;	/* Not a command ack. */
	}

	data = &ring->data[idx];

	if (data->m != NULL) {
		bus_dmamap_sync(sc->sc_dmat, data->map, 0,
		    data->map->dm_mapsize, BUS_DMASYNC_POSTWRITE);
		bus_dmamap_unload(sc->sc_dmat, data->map);
		m_freem(data->m);
		data->m = NULL;
	}
	wakeup(&ring->desc[idx]);

	DPRINTF(("%s: command 0x%x done\n", __func__, code));
	if (ring->queued == 0) {
		DPRINTF(("%s: unexpected firmware response to command 0x%x\n",
			device_xname(sc->sc_dev), code));
	} else if (ring->queued > 0)
		ring->queued--;
}

uint32_t
iwx_fw_rateidx_ofdm(uint8_t rval)
{
	/* Firmware expects indices which match our 11a rate set. */
	const struct ieee80211_rateset *rs = &ieee80211_std_rateset_11a;
	int i;

	for (i = 0; i < rs->rs_nrates; i++) {
		if ((rs->rs_rates[i] & IEEE80211_RATE_VAL) == rval)
			return i;
	}

	return 0;
}

uint32_t
iwx_fw_rateidx_cck(uint8_t rval)
{
	/* Firmware expects indices which match our 11b rate set. */
	const struct ieee80211_rateset *rs = &ieee80211_std_rateset_11b;
	int i;

	for (i = 0; i < rs->rs_nrates; i++) {
		if ((rs->rs_rates[i] & IEEE80211_RATE_VAL) == rval)
			return i;
	}

	return 0;
}

/*
 * Determine the Tx command flags and Tx rate+flags to use.
 * Return the selected Tx rate.
 */
static int
iwx_min_basic_ridx(struct ieee80211com *ic)
{
	const struct ieee80211_rateset *rs = &ic->ic_bss->ni_rates;
	struct ieee80211_channel *c = ic->ic_bss->ni_chan;
	int i, ridx;
	/*
	 * CCK does not exist on 5 GHz.  After association net80211 may keep
	 * the rate set without basic-rate marks, and management frames
	 * (ADDBA responses, probes) then failed at 1 Mbps CCK.
	 */
	int band5 = c != IEEE80211_CHAN_ANYC && IEEE80211_IS_CHAN_5GHZ(c);

	for (i = 0; i < rs->rs_nrates; i++) {
		if ((rs->rs_rates[i] & IEEE80211_RATE_BASIC) == 0)
			continue;
		ridx = iwx_rval2ridx(rs->rs_rates[i] & IEEE80211_RATE_VAL);
		if (ridx >= 0 && (!band5 || IWX_RIDX_IS_OFDM(ridx)))
			return ridx;
	}
	return band5 ? iwx_rval2ridx(12) : iwx_rval2ridx(2); /* 6 / 1 Mbps */
}

const struct iwx_rate *
iwx_tx_fill_cmd(struct iwx_softc *sc, struct iwx_node *in,
    struct ieee80211_frame *wh, uint16_t *flags, uint32_t *rate_n_flags)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_node *ni = &in->in_ni;
	struct ieee80211_rateset *rs = &ni->ni_rates;
	const struct iwx_rate *rinfo;
	int type = wh->i_fc[0] & IEEE80211_FC0_TYPE_MASK;
	int min_ridx = iwx_min_basic_ridx(ic);
	int ridx, rate_flags;
	uint8_t rval;

	*flags = 0;

	if (IEEE80211_IS_MULTICAST(wh->i_addr1) ||
	    type != IEEE80211_FC0_TYPE_DATA) {
		/* for non-data, use the lowest supported rate */
		ridx = min_ridx;
		*flags |= IWX_TX_FLAGS_CMD_RATE;
	} else {
		rval = (rs->rs_rates[ni->ni_txrate] & IEEE80211_RATE_VAL);
		ridx = iwx_rval2ridx(rval);
		if (ridx < min_ridx)
			ridx = min_ridx;
	}

	/* OpenBSD raises priority for EAPOL during the RSNA handshake
	   (ni_rsn_supp_state); NetBSD runs the supplicant in userland. */

	rinfo = &iwx_rates[ridx];

	/*
	 * Do not fill rate_n_flags if firmware controls the Tx rate.
	 * For data frames we rely on Tx rate scaling in firmware by default.
	 */
	if ((*flags & IWX_TX_FLAGS_CMD_RATE) == 0) {
		*rate_n_flags = 0;
		return rinfo;
	}

	/*
	 * Forcing a CCK/OFDM legacy rate is important for management frames.
	 * Association will only succeed if we do this correctly.
	 */
	rate_flags = IWX_RATE_MCS_ANT_A_MSK;
	if (IWX_RIDX_IS_CCK(ridx)) {
		if (sc->sc_rate_n_flags_version >= 2)
			rate_flags |= IWX_RATE_MCS_CCK_MSK;
		else
			rate_flags |= IWX_RATE_MCS_CCK_MSK_V1;
	} else if (sc->sc_rate_n_flags_version >= 2)
		rate_flags |= IWX_RATE_MCS_LEGACY_OFDM_MSK;

	if (sc->sc_rate_n_flags_version >= 2) {
		if (rate_flags & IWX_RATE_MCS_LEGACY_OFDM_MSK) {
			rate_flags |= (iwx_fw_rateidx_ofdm(rinfo->rate) &
			    IWX_RATE_LEGACY_RATE_MSK);
		} else {
			rate_flags |= (iwx_fw_rateidx_cck(rinfo->rate) &
			    IWX_RATE_LEGACY_RATE_MSK);
		}
	} else
		rate_flags |= rinfo->plcp;

	*rate_n_flags = rate_flags;

	return rinfo;
}

void
iwx_tx_update_byte_tbl(struct iwx_softc *sc, struct iwx_tx_ring *txq,
    int idx, uint16_t byte_cnt, uint16_t num_tbs)
{
	uint8_t filled_tfd_size, num_fetch_chunks;
	uint16_t len = byte_cnt;
	uint16_t bc_ent;

	filled_tfd_size = offsetof(struct iwx_tfh_tfd, tbs) +
			  num_tbs * sizeof(struct iwx_tfh_tb);
	/*
	 * filled_tfd_size contains the number of filled bytes in the TFD.
	 * Dividing it by 64 will give the number of chunks to fetch
	 * to SRAM- 0 for one chunk, 1 for 2 and so on.
	 * If, for example, TFD contains only 3 TBs then 32 bytes
	 * of the TFD are used, and only one chunk of 64 bytes should
	 * be fetched
	 */
	num_fetch_chunks = howmany(filled_tfd_size, 64) - 1;

	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210) {
		struct iwx_gen3_bc_tbl_entry *scd_bc_tbl = txq->bc_tbl.vaddr;
		/* Starting from AX210, the HW expects bytes */
		bc_ent = htole16(len | (num_fetch_chunks << 14));
		scd_bc_tbl[idx].tfd_offset = bc_ent;
	} else {
		struct iwx_agn_scd_bc_tbl *scd_bc_tbl = txq->bc_tbl.vaddr;
		/* Before AX210, the HW expects DW */
		len = howmany(len, 4);
		bc_ent = htole16(len | (num_fetch_chunks << 12));
		scd_bc_tbl->tfd_offset[idx] = bc_ent;
	}

	bus_dmamap_sync(sc->sc_dmat, txq->bc_tbl.map, 0,
	    txq->bc_tbl.map->dm_mapsize, BUS_DMASYNC_PREWRITE);
}

int
iwx_tx(struct iwx_softc *sc, struct mbuf *m, struct ieee80211_node *ni)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_node *in = (void *)ni;
	struct iwx_tx_ring *ring;
	struct iwx_tx_data *data;
	struct iwx_tfh_tfd *desc;
	struct iwx_device_cmd *cmd;
	struct ieee80211_frame *wh;
	uint64_t paddr, sae_serial = ieee80211_sae_serial(ic);
	u_int hdrlen;
	bus_dma_segment_t *seg;
	uint32_t rate_n_flags;
	uint16_t num_tbs, flags, offload_assist = 0;
	uint8_t type;
	int i, totlen, err, pad, qid;
	size_t txcmd_size;

	wh = mtod(m, struct ieee80211_frame *);
	type = wh->i_fc[0] & IEEE80211_FC0_TYPE_MASK;
	if (type == IEEE80211_FC0_TYPE_CTL)
		hdrlen = sizeof(struct ieee80211_frame_min);
	else
		hdrlen = ieee80211_anyhdrsize(wh);

	qid = sc->first_data_qid;

	/*
	 * Unicast QoS data goes to the queue of its TID, where the firmware
	 * sets up the Block Ack session and aggregates by itself (as Linux
	 * iwlmld with TX_AMPDU_SETUP_IN_HW).  Until that queue exists, the
	 * frame uses the default data queue and the queue is requested.
	 * With native SAE the firmware needs the pairwise key first: its
	 * Block Ack action frames are protected management frames.
	 */
	if (type == IEEE80211_FC0_TYPE_DATA &&
	    iwx_agg_tx_allowed(sc) &&
	    (wh->i_fc[0] & (0x80 | 0x40)) == 0x80 &&	/* QoS, not null */
	    !IEEE80211_IS_MULTICAST(wh->i_addr1) &&
	    hdrlen >= sizeof(struct ieee80211_qosframe) &&
	    (wh->i_fc[1] & IEEE80211_FC1_DIR_MASK) != IEEE80211_FC1_DIR_DSTODS &&
	    in->in_ht && ic->ic_state == IEEE80211_S_RUN) {
		uint8_t tid = ((struct ieee80211_qosframe *)wh)->i_qos[0] & 0x7;

		if (sc->aggqid[tid] != 0)
			qid = sc->aggqid[tid];
		else if ((sc->sc_txq_want & (1 << tid)) == 0) {
			sc->sc_txq_want |= 1 << tid;
			iwx_add_task(sc, sc->sc_systq, &sc->sc_txq_task);
		}
	}

	ring = &sc->txq[qid];
	desc = &ring->desc[ring->cur];
	memset(desc, 0, sizeof(*desc));
	data = &ring->data[ring->cur];

	cmd = &ring->cmd[ring->cur];
	cmd->hdr.code = IWX_TX_CMD;
	cmd->hdr.flags = 0;
	cmd->hdr.qid = ring->qid;
	cmd->hdr.idx = ring->cur;

	(void)iwx_tx_fill_cmd(sc, in, wh, &flags, &rate_n_flags);

#if NBPFILTER > 0
	if (sc->sc_drvbpf != NULL) {
		struct iwx_tx_radiotap_header *tap = &sc->sc_txtap;
		uint16_t chan_flags;

		tap->wt_flags = 0;
		tap->wt_chan_freq = htole16(ni->ni_chan->ic_freq);
		chan_flags = ni->ni_chan->ic_flags;
		if (ic->ic_curmode != IEEE80211_MODE_11N &&
		    ic->ic_curmode != IEEE80211_MODE_11AC) {
			chan_flags &= ~IEEE80211_CHAN_HT;
			chan_flags &= ~IEEE80211_CHAN_40MHZ;
		}
		if (ic->ic_curmode != IEEE80211_MODE_11AC)
			chan_flags &= ~IEEE80211_CHAN_VHT;
		tap->wt_chan_flags = htole16(chan_flags);
		if ((ni->ni_flags & IEEE80211_NODE_HT) &&
		    !IEEE80211_IS_MULTICAST(wh->i_addr1) &&
		    type == IEEE80211_FC0_TYPE_DATA &&
		    rinfo->ht_plcp != IWX_RATE_HT_SISO_MCS_INV_PLCP) {
			tap->wt_rate = (0x80 | rinfo->ht_plcp);
		} else
			tap->wt_rate = rinfo->rate;
		if ((ic->ic_flags & IEEE80211_F_WEPON) &&
		    (wh->i_fc[1] & IEEE80211_FC1_PROTECTED))
			tap->wt_flags |= IEEE80211_RADIOTAP_F_WEP;

		bpf_mtap_hdr(sc->sc_drvbpf, tap, sc->sc_txtap_len,
		    m, BPF_DIRECTION_OUT);
	}
#endif

	err = iwx_tx_crypto(sc, ni, m, &flags);
	if (err) {
		m_freem(m);
		return err;
	}
	/* Software encryption may move the 802.11 header. */
	wh = mtod(m, struct ieee80211_frame *);
	if (type != IEEE80211_FC0_TYPE_CTL)
		hdrlen = ieee80211_anyhdrsize(wh);

	totlen = m->m_pkthdr.len;

	offload_assist |= IWX_TX_CMD_OFFLD_MH_SIZE((hdrlen / 2) &
	    IWX_TX_CMD_OFFLD_MH_MASK);
	if (hdrlen & 3) {
		/* First segment length must be a multiple of 4. */
		pad = 4 - (hdrlen & 3);
		offload_assist |= IWX_TX_CMD_OFFLD_PAD;
	} else
		pad = 0;

	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210) {
		struct iwx_tx_cmd_gen3 *tx = (void *)cmd->data;
		memset(tx, 0, sizeof(*tx));
		tx->len = htole16(totlen);
		tx->offload_assist = htole32(offload_assist);
		tx->flags = htole16(flags);
		tx->rate_n_flags = htole32(rate_n_flags);
		memcpy(tx->hdr, wh, hdrlen);
		txcmd_size = sizeof(*tx);
	} else {
		struct iwx_tx_cmd_gen2 *tx = (void *)cmd->data;
		memset(tx, 0, sizeof(*tx));
		tx->len = htole16(totlen);
		tx->offload_assist = htole16(offload_assist);
		tx->flags = htole32(flags);
		tx->rate_n_flags = htole32(rate_n_flags);
		memcpy(tx->hdr, wh, hdrlen);
		txcmd_size = sizeof(*tx);
	}

	/* Trim 802.11 header. */
	m_adj(m, hdrlen);

	err = bus_dmamap_load_mbuf(sc->sc_dmat, data->map, m,
	    BUS_DMA_NOWAIT | BUS_DMA_WRITE);
	if (err && err != EFBIG) {
		printf("%s: can't map mbuf (error %d)\n", device_xname(sc->sc_dev), err);
		m_freem(m);
		return err;
	}
	if (err) {
		/* Too many DMA segments, linearize mbuf. */
		if (m_defrag(m, M_DONTWAIT)) {
			m_freem(m);
			return ENOBUFS;
		}
		err = bus_dmamap_load_mbuf(sc->sc_dmat, data->map, m,
		    BUS_DMA_NOWAIT | BUS_DMA_WRITE);
		if (err) {
			printf("%s: can't map mbuf (error %d)\n", device_xname(sc->sc_dev),
			    err);
			m_freem(m);
			return err;
		}
	}
	data->m = m;
	data->in = in;

	/* Fill TX descriptor. */
	num_tbs = 2 + data->map->dm_nsegs;
	desc->num_tbs = htole16(num_tbs);

	desc->tbs[0].tb_len = htole16(IWX_FIRST_TB_SIZE);
	paddr = htole64(data->cmd_paddr);
	memcpy(&desc->tbs[0].addr, &paddr, sizeof(paddr));
	if ((uint64_t)data->cmd_paddr >> 32 != ((uint64_t)data->cmd_paddr +
	    le32toh(desc->tbs[0].tb_len)) >> 32)
		DPRINTF(("%s: TB0 crosses 32bit boundary\n", __func__));
	desc->tbs[1].tb_len = htole16(sizeof(struct iwx_cmd_header) +
	    txcmd_size + hdrlen + pad - IWX_FIRST_TB_SIZE);
	paddr = htole64(data->cmd_paddr + IWX_FIRST_TB_SIZE);
	memcpy(&desc->tbs[1].addr, &paddr, sizeof(paddr));

	if ((uint64_t)data->cmd_paddr >> 32 != ((uint64_t)data->cmd_paddr +
	    le32toh(desc->tbs[1].tb_len)) >> 32)
		DPRINTF(("%s: TB1 crosses 32bit boundary\n", __func__));

	/* Other DMA segments are for data payload. */
	seg = data->map->dm_segs;
	for (i = 0; i < data->map->dm_nsegs; i++, seg++) {
		desc->tbs[i + 2].tb_len = htole16(seg->ds_len);
		paddr = htole64(seg->ds_addr);
		memcpy(&desc->tbs[i + 2].addr, &paddr, sizeof(paddr));
		if ((uint64_t)data->cmd_paddr >> 32 !=
		    ((uint64_t)data->cmd_paddr +
		    le32toh(desc->tbs[i + 2].tb_len)) >> 32)
			DPRINTF(("%s: TB%d crosses 32bit boundary\n", __func__, i + 2));
	}

	bus_dmamap_sync(sc->sc_dmat, data->map, 0, data->map->dm_mapsize,
	    BUS_DMASYNC_PREWRITE);
	bus_dmamap_sync(sc->sc_dmat, ring->cmd_dma.map,
	    (char *)(void *)cmd - (char *)(void *)ring->cmd_dma.vaddr,
	    sizeof (*cmd), BUS_DMASYNC_PREWRITE);
	bus_dmamap_sync(sc->sc_dmat, ring->desc_dma.map,
	    (char *)(void *)desc - (char *)(void *)ring->desc_dma.vaddr,
	    sizeof (*desc), BUS_DMASYNC_PREWRITE);

	iwx_tx_update_byte_tbl(sc, ring, ring->cur, totlen, num_tbs);

	/* Kick TX ring. */
	/* Validate the epoch again after DMA preparation, before the doorbell. */
	if (sc->sc_sae_replacing || sae_serial != ieee80211_sae_serial(ic)) {
		bus_dmamap_unload(sc->sc_dmat, data->map);
		data->m = NULL;
		data->in = NULL;
		m_freem(m);
		return ESTALE;
	}
	ring->cur = (ring->cur + 1) % IWX_TX_RING_COUNT;
	ring->cur_hw = (ring->cur_hw + 1) % sc->max_tfd_queue_size;
	IWX_WRITE(sc, IWX_HBUS_TARG_WRPTR, ring->qid << 16 | ring->cur_hw);

	/* Mark TX ring as full if we reach a certain threshold. */
	if (++ring->queued > IWX_TX_RING_HIMARK) {
		sc->qfullmsk |= 1 << ring->qid;
	}

	/* The first frame starts the watchdog; released frames restart it. */
	if ((ic->ic_ifp->if_flags & IFF_UP) &&
	    sc->sc_tx_timer[ring->qid] == 0)
		sc->sc_tx_timer[ring->qid] = IWX_TX_WD_SECS;

	return 0;
}

int
iwx_flush_sta_tids(struct iwx_softc *sc, int sta_id, uint16_t tids)
{
	struct iwx_rx_packet *pkt;
	struct iwx_tx_path_flush_cmd_rsp *resp;
	struct iwx_tx_path_flush_cmd flush_cmd = {
		.sta_id = htole32(sta_id),
		.tid_mask = htole16(tids),
	};
	struct iwx_host_cmd hcmd = {
		.id = IWX_TXPATH_FLUSH,
		.len = { sizeof(flush_cmd), },
		.data = { &flush_cmd, },
		.flags = IWX_CMD_WANT_RESP,
		.resp_pkt_len = sizeof(*pkt) + sizeof(*resp),
	};
	int err, resp_len, i, num_flushed_queues;

	err = iwx_send_cmd(sc, &hcmd);
	if (err)
		return err;

	pkt = hcmd.resp_pkt;
	if (!pkt || (pkt->hdr.flags & IWX_CMD_FAILED_MSK)) {
		err = EIO;
		goto out;
	}

	resp_len = iwx_rx_packet_payload_len(pkt);
	if (resp_len != sizeof(*resp)) {
		err = EIO;
		goto out;
	}

	resp = (void *)pkt->data;

	if (le16toh(resp->sta_id) != sta_id) {
		err = EIO;
		goto out;
	}

	num_flushed_queues = le16toh(resp->num_flushed_queues);
	if (num_flushed_queues > IWX_TX_FLUSH_QUEUE_RSP) {
		err = EIO;
		goto out;
	}

	for (i = 0; i < num_flushed_queues; i++) {
		struct iwx_flush_queue_info *queue_info = &resp->queues[i];
		uint16_t tid = le16toh(queue_info->tid);
		uint16_t read_after = le16toh(queue_info->read_after_flush);
		uint16_t qid = le16toh(queue_info->queue_num);
		struct iwx_tx_ring *txq;

		if (qid >= nitems(sc->txq))
			continue;

		txq = &sc->txq[qid];
		if (tid != txq->tid)
			continue;

		iwx_txq_advance(sc, txq, read_after);
		iwx_clear_oactive(sc, txq);
	}
out:
	iwx_free_resp(sc, &hcmd);
	return err;
}

#define IWX_FLUSH_WAIT_MS	2000

int
iwx_drain_sta(struct iwx_softc *sc, struct iwx_node* in, int drain)
{
	struct iwx_add_sta_cmd cmd;
	int err;
	uint32_t status;

	/* No need to drain with MLD firmware. */
	if (sc->sc_use_mld_api)
		return 0;
	
	memset(&cmd, 0, sizeof(cmd));
	cmd.mac_id_n_color = htole32(IWX_FW_CMD_ID_AND_COLOR(in->in_id,
	    in->in_color));
	cmd.sta_id = IWX_STATION_ID;
	cmd.add_modify = IWX_STA_MODE_MODIFY;
	cmd.station_flags = drain ? htole32(IWX_STA_FLG_DRAIN_FLOW) : 0;
	cmd.station_flags_msk = htole32(IWX_STA_FLG_DRAIN_FLOW);

	status = IWX_ADD_STA_SUCCESS;
	err = iwx_send_cmd_pdu_status(sc, IWX_ADD_STA,
	    sizeof(cmd), &cmd, &status);
	if (err) {
		printf("%s: could not update sta (error %d)\n",
		    device_xname(sc->sc_dev), err);
		return err;
	}

	switch (status & IWX_ADD_STA_STATUS_MASK) {
	case IWX_ADD_STA_SUCCESS:
		break;
	default:
		err = EIO;
		printf("%s: Couldn't %s draining for station\n",
		    device_xname(sc->sc_dev), drain ? "enable" : "disable");
		break;
	}

	return err;
}

int
iwx_flush_sta(struct iwx_softc *sc, struct iwx_node *in)
{
	int err;

	splassert(IPL_NET);

	sc->sc_flags |= IWX_FLAG_TXFLUSH;

	err = iwx_drain_sta(sc, in, 1);
	if (err)
		goto done;

	err = iwx_flush_sta_tids(sc, IWX_STATION_ID, 0xffff);
	if (err) {
		printf("%s: could not flush Tx path (error %d)\n",
		    device_xname(sc->sc_dev), err);
		goto done;
	}

	err = iwx_drain_sta(sc, in, 0);
done:
	sc->sc_flags &= ~IWX_FLAG_TXFLUSH;
	iwx_tx_resume(sc);
	return err;
}

#define IWX_POWER_KEEP_ALIVE_PERIOD_SEC    25

int
iwx_beacon_filter_send_cmd(struct iwx_softc *sc,
    struct iwx_beacon_filter_cmd *cmd)
{
	return iwx_send_cmd_pdu(sc, IWX_REPLY_BEACON_FILTERING_CMD,
	    0, sizeof(struct iwx_beacon_filter_cmd), cmd);
}

int
iwx_update_beacon_abort(struct iwx_softc *sc, struct iwx_node *in, int enable)
{
	struct iwx_beacon_filter_cmd cmd = {
		IWX_BF_CMD_CONFIG_DEFAULTS,
		.bf_enable_beacon_filter = htole32(1),
		.ba_enable_beacon_abort = htole32(enable),
	};

	if (!sc->sc_bf.bf_enabled)
		return 0;

	sc->sc_bf.ba_enabled = enable;
	return iwx_beacon_filter_send_cmd(sc, &cmd);
}
#if defined(IWX_HT) /* iwx_uapsd_qndp_tid */

static uint8_t
iwx_uapsd_qndp_tid(struct ieee80211com *ic, uint8_t acs)
{
	if ((acs & IEEE80211_WMM_IE_STA_QOSINFO_AC_VO) &&
	    !ic->ic_edca_ac[EDCA_AC_VO].ac_acm)
		return 6;
	if ((acs & IEEE80211_WMM_IE_STA_QOSINFO_AC_VI) &&
	    !ic->ic_edca_ac[EDCA_AC_VI].ac_acm)
		return 5;
	if ((acs & IEEE80211_WMM_IE_STA_QOSINFO_AC_BE) &&
	    !ic->ic_edca_ac[EDCA_AC_BE].ac_acm)
		return 0;
	if ((acs & IEEE80211_WMM_IE_STA_QOSINFO_AC_BK) &&
	    !ic->ic_edca_ac[EDCA_AC_BK].ac_acm)
		return 1;
	return 0;
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_uapsd_acs */

static uint8_t
iwx_uapsd_acs(struct ieee80211_node *ni)
{
	uint8_t acs = 0;

	if (ni->ni_uapsd_ac & IEEE80211_WMM_IE_STA_QOSINFO_AC_VO)
		acs |= 1 << IWX_AC_VO;
	if (ni->ni_uapsd_ac & IEEE80211_WMM_IE_STA_QOSINFO_AC_VI)
		acs |= 1 << IWX_AC_VI;
	if (ni->ni_uapsd_ac & IEEE80211_WMM_IE_STA_QOSINFO_AC_BE)
		acs |= 1 << IWX_AC_BE;
	if (ni->ni_uapsd_ac & IEEE80211_WMM_IE_STA_QOSINFO_AC_BK)
		acs |= 1 << IWX_AC_BK;

	return acs | (acs << IWX_AC_NUM);
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_uapsd_ac_flags */

static uint8_t
iwx_uapsd_ac_flags(struct ieee80211_node *ni)
{
	uint8_t ac_flags = 0;

	if (ni->ni_uapsd_ac & IEEE80211_WMM_IE_STA_QOSINFO_AC_BE)
		ac_flags |= 1 << EDCA_AC_BE;
	if (ni->ni_uapsd_ac & IEEE80211_WMM_IE_STA_QOSINFO_AC_BK)
		ac_flags |= 1 << EDCA_AC_BK;
	if (ni->ni_uapsd_ac & IEEE80211_WMM_IE_STA_QOSINFO_AC_VI)
		ac_flags |= 1 << EDCA_AC_VI;
	if (ni->ni_uapsd_ac & IEEE80211_WMM_IE_STA_QOSINFO_AC_VO)
		ac_flags |= 1 << EDCA_AC_VO;

	return ac_flags;
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_uapsd_sp_length */

static uint8_t
iwx_uapsd_sp_length(struct ieee80211_node *ni)
{
	switch (ni->ni_uapsd_maxsp & IEEE80211_WMM_IE_STA_QOSINFO_SP_MASK) {
	case IEEE80211_WMM_IE_STA_QOSINFO_SP_2:
		return 2;
	case IEEE80211_WMM_IE_STA_QOSINFO_SP_4:
		return 4;
	case IEEE80211_WMM_IE_STA_QOSINFO_SP_6:
		return 6;
	default:
		return 128;
	}
}
#endif /* IWX_HT */

int
iwx_set_pslevel(struct iwx_softc *sc, int dtim, int level, int async)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_device_power_cmd dcmd = { };
	struct iwx_mac_power_cmd mcmd;
	struct iwx_node *in;
	struct ieee80211_node *ni;
	const struct iwx_pmgt *pmgt;
	int range, skip_dtim, cmd_flags, err;
	int dtim_period, dtim_msec, keep_alive;

	if (ic->ic_opmode == IEEE80211_M_MONITOR)
		return 0;

	if (dtim == 0) {
		dtim = 1;
		skip_dtim = 0;
	} else
		skip_dtim = -1;

	if (dtim <= 2)
		range = 0;
	else if (dtim <= 10)
		range = 1;
	else
		range = 2;

	pmgt = &iwx_pmgt[range][level];
	if (skip_dtim == -1)
		skip_dtim = pmgt->skip_dtim;

	if (level != 0)
		dcmd.flags = htole16(IWX_DEVICE_POWER_FLAGS_POWER_SAVE_ENA_MSK);

	cmd_flags = async ? IWX_CMD_ASYNC : 0;
	err = iwx_send_cmd_pdu(sc, IWX_POWER_TABLE_CMD, cmd_flags,
	    sizeof(dcmd), &dcmd);
	if (err)
		return err;

	if ((sc->sc_flags & IWX_FLAG_MAC_ACTIVE) == 0)
		return 0;

	in = (void *)ic->ic_bss;
	ni = &in->in_ni;

	memset(&mcmd, 0, sizeof(mcmd));
	mcmd.id_and_color = htole32(IWX_FW_CMD_ID_AND_COLOR(in->in_id,
	    in->in_color));
	dtim_period = ni->ni_dtim_period ? ni->ni_dtim_period : 1;
	dtim_msec = dtim_period * ni->ni_intval;
	keep_alive = MAX(3 * dtim_msec, 1000 * IWX_POWER_KEEP_ALIVE_PERIOD_SEC);
	keep_alive = roundup(keep_alive, 1000) / 1000;
	mcmd.keep_alive_seconds = htole16(keep_alive);

	if (level != 0) {
		mcmd.flags = htole16(IWX_POWER_FLAGS_POWER_SAVE_ENA_MSK |
		    IWX_POWER_FLAGS_POWER_MANAGEMENT_ENA_MSK);
		mcmd.rx_data_timeout = htole32(pmgt->rxtimeout * 1024);
		mcmd.tx_data_timeout = htole32(pmgt->txtimeout * 1024);
		if (skip_dtim != 0) {
			mcmd.flags |= htole16(IWX_POWER_FLAGS_SKIP_OVER_DTIM_MSK);
			mcmd.skip_dtim_periods = skip_dtim + 1;
		}
	}

	err = iwx_send_cmd_pdu(sc, IWX_MAC_PM_POWER_TABLE, cmd_flags,
	    sizeof(mcmd), &mcmd);
	if (err != 0)
		return err;

	return iwx_update_beacon_abort(sc, in, !!(mcmd.flags &
	    htole16(IWX_POWER_FLAGS_POWER_MANAGEMENT_ENA_MSK)));
}

int
iwx_enable_beacon_filter(struct iwx_softc *sc, struct iwx_node *in)
{
	struct iwx_beacon_filter_cmd cmd = {
		IWX_BF_CMD_CONFIG_DEFAULTS,
		.bf_enable_beacon_filter = htole32(1),
		.ba_enable_beacon_abort = htole32(sc->sc_bf.ba_enabled),
	};
	int err;

	err = iwx_beacon_filter_send_cmd(sc, &cmd);
	if (err == 0)
		sc->sc_bf.bf_enabled = 1;

	return err;
}

int
iwx_disable_beacon_filter(struct iwx_softc *sc)
{
	struct iwx_beacon_filter_cmd cmd;
	int err;

	memset(&cmd, 0, sizeof(cmd));

	err = iwx_beacon_filter_send_cmd(sc, &cmd);
	if (err == 0)
		sc->sc_bf.bf_enabled = 0;

	return err;
}

int
iwx_add_sta_cmd(struct iwx_softc *sc, struct iwx_node *in, int update)
{
	struct iwx_add_sta_cmd add_sta_cmd;
	int err;
	uint32_t status;
	struct ieee80211com *ic = &sc->sc_ic;

	if (!update && (sc->sc_flags & IWX_FLAG_STA_ACTIVE))
		panic("STA already added");

	if (sc->sc_use_mld_api)
		return iwx_mld_add_sta_cmd(sc, in, update);

	memset(&add_sta_cmd, 0, sizeof(add_sta_cmd));

	if (ic->ic_opmode == IEEE80211_M_MONITOR) {
		add_sta_cmd.sta_id = IWX_MONITOR_STA_ID;
		add_sta_cmd.station_type = IWX_STA_GENERAL_PURPOSE;
	} else {
		add_sta_cmd.sta_id = IWX_STATION_ID;
		add_sta_cmd.station_type = IWX_STA_LINK;
	}
	add_sta_cmd.mac_id_n_color
	    = htole32(IWX_FW_CMD_ID_AND_COLOR(in->in_id, in->in_color));
	if (!update) {
		if (ic->ic_opmode == IEEE80211_M_MONITOR)
			IEEE80211_ADDR_COPY(&add_sta_cmd.addr,
			    etheranyaddr);
		else
			IEEE80211_ADDR_COPY(&add_sta_cmd.addr,
			    in->in_macaddr);
	}
	add_sta_cmd.add_modify = update ? 1 : 0;
	add_sta_cmd.station_flags_msk
	    |= htole32(IWX_STA_FLG_FAT_EN_MSK | IWX_STA_FLG_MIMO_EN_MSK);
#if defined(IWX_HT)
	if (in->in_ni.ni_flags & IEEE80211_NODE_HT) {
		add_sta_cmd.station_flags_msk
		    |= htole32(IWX_STA_FLG_MAX_AGG_SIZE_MSK |
		    IWX_STA_FLG_AGG_MPDU_DENS_MSK);

		if (iwx_mimo_enabled(sc)) {
			if (in->in_ni.ni_flags & IEEE80211_NODE_VHT) {
				uint16_t rx_mcs = (in->in_ni.ni_vht_rxmcs &
				    IEEE80211_VHT_MCS_FOR_SS_MASK(2)) >>
				    IEEE80211_VHT_MCS_FOR_SS_SHIFT(2);
				if (rx_mcs != IEEE80211_VHT_MCS_SS_NOT_SUPP) {
					add_sta_cmd.station_flags |=
					    htole32(IWX_STA_FLG_MIMO_EN_MIMO2);
				}
			} else {
				if (in->in_ni.ni_rxmcs[1] != 0) {
					add_sta_cmd.station_flags |=
					    htole32(IWX_STA_FLG_MIMO_EN_MIMO2);
				}
				if (in->in_ni.ni_rxmcs[2] != 0) {
					add_sta_cmd.station_flags |=
					    htole32(IWX_STA_FLG_MIMO_EN_MIMO3);
				}
			}
		}

		if (IEEE80211_CHAN_40MHZ_ALLOWED(in->in_ni.ni_chan) &&
		    ieee80211_node_supports_ht_chan40(&in->in_ni)) {
			add_sta_cmd.station_flags |= htole32(
			    IWX_STA_FLG_FAT_EN_40MHZ);
		}

		if (in->in_ni.ni_flags & IEEE80211_NODE_VHT) {
			if (IEEE80211_CHAN_160MHZ_ALLOWED(in->in_ni.ni_chan) &&
			    ieee80211_node_supports_vht_chan160(&in->in_ni)) {
				add_sta_cmd.station_flags |= htole32(
				    IWX_STA_FLG_FAT_EN_160MHZ);
			} else if (IEEE80211_CHAN_80MHZ_ALLOWED(in->in_ni.ni_chan) &&
			    ieee80211_node_supports_vht_chan80(&in->in_ni)) {
				add_sta_cmd.station_flags |= htole32(
				    IWX_STA_FLG_FAT_EN_80MHZ);
			}
			aggsize = (in->in_ni.ni_vhtcaps &
			    IEEE80211_VHTCAP_MAX_AMPDU_LEN_MASK) >>
			    IEEE80211_VHTCAP_MAX_AMPDU_LEN_SHIFT;
		} else {
			aggsize = (in->in_ni.ni_ampdu_param &
			    IEEE80211_AMPDU_PARAM_LE);
		}
		if (aggsize > max_aggsize)
			aggsize = max_aggsize;
		add_sta_cmd.station_flags |= htole32((aggsize <<
		    IWX_STA_FLG_MAX_AGG_SIZE_SHIFT) &
		    IWX_STA_FLG_MAX_AGG_SIZE_MSK);

		switch (in->in_ni.ni_ampdu_param & IEEE80211_AMPDU_PARAM_SS) {
		case IEEE80211_AMPDU_PARAM_SS_2:
			add_sta_cmd.station_flags
			    |= htole32(IWX_STA_FLG_AGG_MPDU_DENS_2US);
			break;
		case IEEE80211_AMPDU_PARAM_SS_4:
			add_sta_cmd.station_flags
			    |= htole32(IWX_STA_FLG_AGG_MPDU_DENS_4US);
			break;
		case IEEE80211_AMPDU_PARAM_SS_8:
			add_sta_cmd.station_flags
			    |= htole32(IWX_STA_FLG_AGG_MPDU_DENS_8US);
			break;
		case IEEE80211_AMPDU_PARAM_SS_16:
			add_sta_cmd.station_flags
			    |= htole32(IWX_STA_FLG_AGG_MPDU_DENS_16US);
			break;
		default:
			break;
		}
	}
	if ((in->in_ni.ni_flags & IEEE80211_NODE_UAPSD) &&
	    (sc->sc_capaflags & IWX_UCODE_TLV_FLAGS_UAPSD_SUPPORT)) {
		add_sta_cmd.modify_mask |= IWX_STA_MODIFY_UAPSD_ACS;
		add_sta_cmd.uapsd_acs = iwx_uapsd_acs(&in->in_ni);
		add_sta_cmd.sp_length = iwx_uapsd_sp_length(&in->in_ni);
	}
#endif /* IWX_HT */

	status = IWX_ADD_STA_SUCCESS;
	err = iwx_send_cmd_pdu_status(sc, IWX_ADD_STA, sizeof(add_sta_cmd),
	    &add_sta_cmd, &status);
	if (!err && (status & IWX_ADD_STA_STATUS_MASK) != IWX_ADD_STA_SUCCESS)
		err = EIO;

	return err;
}

void
iwx_mld_modify_link_fill(struct iwx_softc *sc, struct iwx_node *in,
    struct iwx_link_config_cmd *cmd, int changes, int active)
{
#define IWX_EXP2(x)	((1 << (x)) - 1)	/* CWmin = 2^ECWmin - 1 */
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_node *ni = &in->in_ni;
	int cck_ack_rates, ofdm_ack_rates;
	int i;

	cmd->link_id = htole32(0);
	cmd->mac_id = htole32(in->in_id);
	KASSERT(in->in_phyctxt);
	cmd->phy_id = htole32(in->in_phyctxt->id);
	IEEE80211_ADDR_COPY(cmd->local_link_addr, ic->ic_myaddr);
	cmd->active = htole32(active);

	iwx_ack_rates(sc, in, &cck_ack_rates, &ofdm_ack_rates);
	cmd->cck_rates = htole32(cck_ack_rates);
	cmd->ofdm_rates = htole32(ofdm_ack_rates);
	cmd->cck_short_preamble
	    = htole32((ic->ic_flags & IEEE80211_F_SHPREAMBLE) ? 1 : 0);
	cmd->short_slot
	    = htole32((ic->ic_flags & IEEE80211_F_SHSLOT) ? 1 : 0);

	/* ACTIVE-only teardown does not carry QoS parameters. */
	if (changes & IWX_LINK_CONTEXT_MODIFY_QOS_PARAMS) {
		for (i = 0; i < WME_NUM_AC; i++) {
			const struct wmeParams *ac =
			    &ic->ic_wme.wme_chanParams.cap_wmeParams[i];
			int txf;

			if (sc->sc_device_family >= IWX_DEVICE_FAMILY_BZ)
				txf = iwx_ac_to_bz_tx_fifo[i];
			else
				txf = iwx_ac_to_tx_fifo[i];

			cmd->ac[txf].cw_min = htole16(IWX_EXP2(ac->wmep_logcwmin));
			cmd->ac[txf].cw_max = htole16(IWX_EXP2(ac->wmep_logcwmax));
			cmd->ac[txf].aifsn = ac->wmep_aifsn;
			cmd->ac[txf].fifos_mask = (1 << txf);
			cmd->ac[txf].edca_txop = htole16(ac->wmep_txopLimit * 32);
		}
		if (ni->ni_flags & IEEE80211_NODE_QOS)
			cmd->qos_flags |= htole32(IWX_MAC_QOS_FLG_UPDATE_EDCA);
	}

#if defined(IWX_HT)
	if (ni->ni_flags & IEEE80211_NODE_HT) {
		enum ieee80211_htprot htprot =
		    (ni->ni_htop1 & IEEE80211_HTOP1_PROT_MASK);
		switch (htprot) {
		case IEEE80211_HTPROT_NONE:
			break;
		case IEEE80211_HTPROT_NONMEMBER:
		case IEEE80211_HTPROT_NONHT_MIXED:
			cmd->protection_flags |=
			    htole32(IWX_LINK_PROT_FLG_HT_PROT |
			        IWX_LINK_PROT_FLG_FAT_PROT);
			break;
		case IEEE80211_HTPROT_20MHZ:
			if (in->in_phyctxt &&
			    (in->in_phyctxt->sco == IEEE80211_HTOP0_SCO_SCA ||
			    in->in_phyctxt->sco == IEEE80211_HTOP0_SCO_SCB)) {
				cmd->protection_flags |=
				    htole32(IWX_LINK_PROT_FLG_HT_PROT |
				        IWX_LINK_PROT_FLG_FAT_PROT);
			}
			break;
		default:
			break;
		}

		cmd->qos_flags |= htole32(IWX_MAC_QOS_FLG_TGN);
	}
#endif /* IWX_HT */
	if (in->in_ht) {
		switch (sc->sc_bss_ht.htop1 & IEEE80211_HTOP1_PROT_MASK) {
		case 1:	/* non-member protection */
		case 3:	/* non-HT mixed */
			cmd->protection_flags |=
			    htole32(IWX_LINK_PROT_FLG_HT_PROT |
			        IWX_LINK_PROT_FLG_FAT_PROT);
			break;
		case 2:	/* 20 MHz protection */
			if (in->in_htc.width >= IWX_HT_WIDTH_40) {
				cmd->protection_flags |=
				    htole32(IWX_LINK_PROT_FLG_HT_PROT |
				        IWX_LINK_PROT_FLG_FAT_PROT);
			}
			break;
		default:
			break;
		}
		cmd->qos_flags |= htole32(IWX_MAC_QOS_FLG_TGN);
	}
	if (ic->ic_flags & IEEE80211_F_USEPROT)
		cmd->protection_flags |= htole32(IWX_LINK_PROT_FLG_TGG_PROTECT);

	cmd->bi = htole32(ni->ni_intval);
	cmd->dtim_interval = htole32(ni->ni_intval * ni->ni_dtim_period);

	cmd->modify_mask = htole32(changes);
	cmd->flags = 0;
	cmd->flags_mask = 0;
	if (changes & IWX_LINK_CONTEXT_MODIFY_HE_PARAMS) {
		/* Linux sends the BSS colour and leaves the rest zero. */
		cmd->bss_color = iwx_ht_he_color(&sc->sc_bss_ht);
		if (iwx_ht_he_color_disabled(&sc->sc_bss_ht))
			cmd->flags = htole32(IWX_LINK_FLG_BSS_COLOR_DIS);
	}
	cmd->spec_link_id = 0;
	cmd->listen_lmac = 0;
	cmd->action = IWX_FW_CTXT_ACTION_MODIFY;
#undef IWX_EXP2
}

int
iwx_mld_add_sta_cmd(struct iwx_softc *sc, struct iwx_node *in, int update)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_link_config_cmd link_cmd;
	struct iwx_sta_cfg_cmd_v2 sta_cmd;
	const struct wmeParams *params =
	    ic->ic_wme.wme_chanParams.cap_wmeParams;
	int cmd_ver;
	size_t cmd_size;
	int err, changes, ac;

	/* Validate the complete QoS set before the first firmware command. */
	if (update)
		for (ac = 0; ac < WME_NUM_AC; ac++)
			if (params[ac].wmep_txopLimit > 2047)
				return EOPNOTSUPP;

	cmd_ver = iwx_lookup_cmd_ver(sc, IWX_MAC_CONF_GROUP,
	    IWX_STA_CONFIG_CMD);
	switch (cmd_ver) {
	case 2:
		cmd_size = sizeof(sta_cmd);
		break;
	case 1:
	case IWX_FW_CMD_VER_UNKNOWN:
		/* v1 is a shorter variant of v2 */
		cmd_size = sizeof(struct iwx_mvm_sta_cfg_cmd);
		break;
	default:
		printf("%s: unsupported STA_CONFIG_CMD version %d\n",
		    device_xname(sc->sc_dev), cmd_ver);
		return ENOTSUP;
	}
		
	if (!update) {
		memset(&link_cmd, 0, sizeof(link_cmd));
		link_cmd.link_id = htole32(0);
		link_cmd.mac_id = htole32(in->in_id);
		link_cmd.spec_link_id = 0;
		if (in->in_phyctxt)
			link_cmd.phy_id = htole32(in->in_phyctxt->id);
		else
			link_cmd.phy_id = htole32(IWX_FW_CTXT_INVALID);
		IEEE80211_ADDR_COPY(link_cmd.local_link_addr, ic->ic_myaddr);
		link_cmd.listen_lmac = 0;
		link_cmd.action = IWX_FW_CTXT_ACTION_ADD;

		err = iwx_send_cmd_pdu(sc,
		    IWX_WIDE_ID(IWX_MAC_CONF_GROUP, IWX_LINK_CONFIG_CMD),
		    0, sizeof(link_cmd), &link_cmd);
		if (err)
			return err;
	}

	changes = IWX_LINK_CONTEXT_MODIFY_ACTIVE;
	changes |= IWX_LINK_CONTEXT_MODIFY_RATES_INFO;
	if (update) {
		changes |= IWX_LINK_CONTEXT_MODIFY_PROTECT_FLAGS;
		changes |= IWX_LINK_CONTEXT_MODIFY_QOS_PARAMS;
		changes |= IWX_LINK_CONTEXT_MODIFY_BEACON_TIMING;
	}

	memset(&link_cmd, 0, sizeof(link_cmd));
	iwx_mld_modify_link_fill(sc, in, &link_cmd, changes, 1);
	err = iwx_send_cmd_pdu(sc,
	    IWX_WIDE_ID(IWX_MAC_CONF_GROUP, IWX_LINK_CONFIG_CMD),
	    0, sizeof(link_cmd), &link_cmd);
	if (err)
		return err;

	memset(&sta_cmd, 0, sizeof(sta_cmd));
	if (ic->ic_opmode == IEEE80211_M_MONITOR) {
		sta_cmd.sta_id = htole32(IWX_MONITOR_STA_ID);
		sta_cmd.station_type = htole32(IWX_STA_GENERAL_PURPOSE);
	} else {
		sta_cmd.sta_id = htole32(IWX_STATION_ID);
		sta_cmd.station_type = htole32(IWX_STA_LINK);
	}
	sta_cmd.link_id = htole32(0);
	IEEE80211_ADDR_COPY(sta_cmd.peer_mld_address, in->in_macaddr);
	IEEE80211_ADDR_COPY(sta_cmd.peer_link_address, in->in_macaddr);
	sta_cmd.assoc_id = htole32(IEEE80211_AID(in->in_ni.ni_associd));

#if defined(IWX_HT)
	if (in->in_ni.ni_flags & IEEE80211_NODE_HT) {
		if (iwx_mimo_enabled(sc)) {
			if (in->in_ni.ni_flags & IEEE80211_NODE_VHT) {
				uint16_t rx_mcs = (in->in_ni.ni_vht_rxmcs &
				    IEEE80211_VHT_MCS_FOR_SS_MASK(2)) >>
				    IEEE80211_VHT_MCS_FOR_SS_SHIFT(2);
				if (rx_mcs != IEEE80211_VHT_MCS_SS_NOT_SUPP)
					sta_cmd.mimo = htole32(1);
			} else if (in->in_ni.ni_rxmcs[1] != 0)
				sta_cmd.mimo = htole32(1);
		}

		mpdu_dens = (in->in_ni.ni_ampdu_param &
		    IEEE80211_AMPDU_PARAM_SS) >> 2;

		if (in->in_ni.ni_flags & IEEE80211_NODE_VHT) {
			aggsize = (in->in_ni.ni_vhtcaps &
			    IEEE80211_VHTCAP_MAX_AMPDU_LEN_MASK) >>
			    IEEE80211_VHTCAP_MAX_AMPDU_LEN_SHIFT;
		} else {
			aggsize = (in->in_ni.ni_ampdu_param &
			    IEEE80211_AMPDU_PARAM_LE);
		}
		if (aggsize > max_aggsize)
			aggsize = max_aggsize;

		sta_cmd.tx_ampdu_spacing = htole32(mpdu_dens);
		sta_cmd.tx_ampdu_max_size = htole32(aggsize);
	}

	if (in->in_ni.ni_flags & IEEE80211_NODE_MFP)
		sta_cmd.mfp = htole32(1);
	if ((in->in_ni.ni_flags & IEEE80211_NODE_UAPSD) &&
	    (sc->sc_capaflags & IWX_UCODE_TLV_FLAGS_UAPSD_SUPPORT)) {
		sta_cmd.sp_length =
		    htole32(iwx_uapsd_sp_length(&in->in_ni));
		sta_cmd.uapsd_acs = htole32(iwx_uapsd_acs(&in->in_ni));
	}
#endif /* IWX_HT */
	if (in->in_ht) {
		if (iwx_mimo_enabled(sc) && in->in_htt.rates[1] != 0)
			sta_cmd.mimo = htole32(1);
		sta_cmd.tx_ampdu_spacing =
		    htole32((sc->sc_bss_ht.ampdu_param >> 2) & 0x7);
		if (in->in_htt.mode != IWX_HT_TLC_MODE_HT)
			sta_cmd.tx_ampdu_max_size =
			    htole32((sc->sc_bss_ht.vhtcaps >> 23) & 0x7);
		else
			sta_cmd.tx_ampdu_max_size =
			    htole32(sc->sc_bss_ht.ampdu_param & 0x3);
		if (in->in_htt.mode == IWX_HT_TLC_MODE_EHT) {
			uint32_t agg = ((sc->sc_bss_ht.vhtcaps >> 23) & 0x7) +
			    ((sc->sc_bss_ht.he_mac[3] >> 3) & 0x3) +
			    (sc->sc_bss_ht.eht_mac[1] & 0x1);

			/* As Linux: the HE and EHT A-MPDU exponents add up. */
			sta_cmd.tx_ampdu_max_size = htole32(agg < 9 ? agg : 9);
			iwx_ht_eht_pkt_ext(&sc->sc_bss_ht,
			    sta_cmd.pkt_ext.pkt_ext_qam_th);
		} else if (in->in_htt.mode == IWX_HT_TLC_MODE_HE)
			iwx_ht_he_pkt_ext(&sc->sc_bss_ht,
			    sta_cmd.pkt_ext.pkt_ext_qam_th);
		if (in->in_htt.mode >= IWX_HT_TLC_MODE_HE) {
			/*
			 * Packet extension as the AP asks for it (above).  No
			 * HT control field features: we did not offer
			 * +HTC-HE.
			 */
			sta_cmd.htc_flags = 0;
			if (sc->sc_bss_ht.he_mac[2] & 0x80)
				sta_cmd.ack_enabled = htole32(1);
		}
	}

	if (ieee80211_sae_active(ic))
		sta_cmd.mfp = htole32(1);
	return iwx_send_cmd_pdu(sc,
	    IWX_WIDE_ID(IWX_MAC_CONF_GROUP, IWX_STA_CONFIG_CMD),
	    0, cmd_size, &sta_cmd);
}

int
iwx_rm_sta_cmd(struct iwx_softc *sc, struct iwx_node *in)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_rm_sta_cmd rm_sta_cmd;
	int err;

	if ((sc->sc_flags & IWX_FLAG_STA_ACTIVE) == 0)
		panic("sta already removed");

	if (sc->sc_use_mld_api)
		return iwx_mld_rm_sta_cmd(sc, in);

	memset(&rm_sta_cmd, 0, sizeof(rm_sta_cmd));
	if (ic->ic_opmode == IEEE80211_M_MONITOR)
		rm_sta_cmd.sta_id = IWX_MONITOR_STA_ID;
	else
		rm_sta_cmd.sta_id = IWX_STATION_ID;

	err = iwx_send_cmd_pdu(sc, IWX_REMOVE_STA, 0, sizeof(rm_sta_cmd),
	    &rm_sta_cmd);

	return err;
}

int
iwx_rm_sta(struct iwx_softc *sc, struct iwx_node *in)
{
	int err, i, cmd_ver;

	err = iwx_flush_sta(sc, in);
	if (err) {
		printf("%s: could not flush Tx path (error %d)\n",
		    device_xname(sc->sc_dev), err);
		return err;
	}

	/*
	 * New SCD_QUEUE_CONFIG API requires explicit queue removal
	 * before a station gets removed.
	 */
	cmd_ver = iwx_lookup_cmd_ver(sc, IWX_DATA_PATH_GROUP,
	    IWX_SCD_QUEUE_CONFIG_CMD);
	if (cmd_ver != 0 && cmd_ver != IWX_FW_CMD_VER_UNKNOWN) {
		err = iwx_disable_mgmt_queue(sc);
		if (err)
			return err;
		for (i = IWX_FIRST_AGG_TX_QUEUE;
		    i <= IWX_LAST_AGG_TX_QUEUE; i++) {
			struct iwx_tx_ring *ring = &sc->txq[i];
			if ((sc->qenablemsk & (1 << i)) == 0)
				continue;
			err = iwx_disable_txq(sc, IWX_STATION_ID,
			    ring->qid, ring->tid);
			if (err) {
				printf("%s: could not disable Tx queue %d "
				    "(error %d)\n", device_xname(sc->sc_dev), ring->qid,
				    err);
				return err;
			}
		}
	}

	err = iwx_rm_sta_cmd(sc, in);
	if (err) {
		printf("%s: could not remove STA (error %d)\n",
		    device_xname(sc->sc_dev), err);
		return err;
	}

	in->in_flags = 0;
	/* The firmware removed the keys with the station. */
	iwx_sae_forget(sc);

	memset(sc->aggqid, 0, sizeof(sc->aggqid));
	for (i = IWX_FIRST_AGG_TX_QUEUE; i <= IWX_LAST_AGG_TX_QUEUE; i++)
		sc->qenablemsk &= ~(1 << i);
	sc->sc_txq_want = 0;
	return 0;
}

int
iwx_mld_rm_sta_cmd(struct iwx_softc *sc, struct iwx_node *in)
{
	struct iwx_mvm_remove_sta_cmd sta_cmd;
	struct iwx_link_config_cmd link_cmd;
	int err;

	memset(&sta_cmd, 0, sizeof(sta_cmd));
	sta_cmd.sta_id = htole32(IWX_STATION_ID);

	err = iwx_send_cmd_pdu(sc,
	    IWX_WIDE_ID(IWX_MAC_CONF_GROUP, IWX_STA_REMOVE_CMD),
	    0, sizeof(sta_cmd), &sta_cmd);
	if (err)
		return err;

	memset(&link_cmd, 0, sizeof(link_cmd));
	iwx_mld_modify_link_fill(sc, in, &link_cmd,
	    IWX_LINK_CONTEXT_MODIFY_ACTIVE, 0);
	err = iwx_send_cmd_pdu(sc,
	    IWX_WIDE_ID(IWX_MAC_CONF_GROUP, IWX_LINK_CONFIG_CMD),
	    0, sizeof(link_cmd), &link_cmd);
	if (err)
		return err;

	memset(&link_cmd, 0, sizeof(link_cmd));
	link_cmd.link_id = htole32(0);
	link_cmd.spec_link_id = 0;
	link_cmd.action = IWX_FW_CTXT_ACTION_REMOVE;

	return iwx_send_cmd_pdu(sc,
	    IWX_WIDE_ID(IWX_MAC_CONF_GROUP, IWX_LINK_CONFIG_CMD),
	    0, sizeof(link_cmd), &link_cmd);
}

uint8_t
iwx_umac_scan_fill_channels(struct iwx_softc *sc,
    struct iwx_scan_channel_cfg_umac *chan, size_t chan_nitems,
    int n_ssids, uint32_t channel_cfg_flags)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_channel *c;
	uint8_t nchan;

	for (nchan = 0, c = &ic->ic_channels[1];
	    c <= &ic->ic_channels[IEEE80211_CHAN_MAX] &&
	    nchan < chan_nitems &&
	    nchan < sc->sc_capa_n_scan_channels;
	    c++) {
		uint8_t channel_num;

		if (c->ic_flags == 0)
			continue;

		channel_num = ieee80211_mhz2ieee(c->ic_freq, 0);
		if (isset(sc->sc_ucode_api,
		    IWX_UCODE_TLV_API_SCAN_EXT_CHAN_VER)) {
			chan->v2.channel_num = channel_num;
			if (IEEE80211_IS_CHAN_2GHZ(c))
				chan->v2.band = IWX_PHY_BAND_24;
			else
				chan->v2.band = IWX_PHY_BAND_5;
			chan->v2.iter_count = 1;
			chan->v2.iter_interval = 0;
		} else {
			chan->v1.channel_num = channel_num;
			chan->v1.iter_count = 1;
			chan->v1.iter_interval = htole16(0);
		}

		chan->flags = htole32(channel_cfg_flags);
		chan++;
		nchan++;
	}

	return nchan;
}

uint8_t
iwx_umac_scan_fill_channels_v5(struct iwx_softc *sc,
    struct iwx_scan_channel_cfg_umac_v5 *chan, size_t chan_nitems,
    int n_ssids, uint32_t channel_cfg_flags)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_channel *c;
	uint8_t nchan;

	for (nchan = 0, c = &ic->ic_channels[1];
	    c <= &ic->ic_channels[IEEE80211_CHAN_MAX] &&
	    nchan < chan_nitems &&
	    nchan < sc->sc_capa_n_scan_channels;
	    c++) {
		uint8_t channel_num, band;

		if (c->ic_flags == 0)
			continue;

		channel_num = ieee80211_mhz2ieee(c->ic_freq, 0);
		if (IEEE80211_IS_CHAN_2GHZ(c))
			band = IWX_PHY_BAND_24;
		else
			band = IWX_PHY_BAND_5;

		chan->channel_num = channel_num;
		chan->psd_20 = -128;
		chan->iter_count = 1;
		chan->iter_interval = 0;

		chan->flags = htole32(channel_cfg_flags |
		    (band << IWX_CHAN_CFG_FLAGS_BAND_POS));
		chan++;
		nchan++;
	}

	return nchan;
}

int
iwx_fill_probe_req(struct iwx_softc *sc, struct iwx_scan_probe_req *preq)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_frame *wh = (struct ieee80211_frame *)preq->buf;
	struct ieee80211_rateset *rs;
	size_t remain = sizeof(preq->buf);
	uint8_t *frm, *pos;

	memset(preq, 0, sizeof(*preq));

	if (remain < sizeof(*wh) + 2)
		return ENOBUFS;

	/*
	 * Build a probe request frame.  Most of the following code is a
	 * copy & paste of what is done in net80211.
	 */
	wh->i_fc[0] = IEEE80211_FC0_VERSION_0 | IEEE80211_FC0_TYPE_MGT |
	    IEEE80211_FC0_SUBTYPE_PROBE_REQ;
	wh->i_fc[1] = IEEE80211_FC1_DIR_NODS;
	IEEE80211_ADDR_COPY(wh->i_addr1, etherbroadcastaddr);
	IEEE80211_ADDR_COPY(wh->i_addr2, ic->ic_myaddr);
	IEEE80211_ADDR_COPY(wh->i_addr3, etherbroadcastaddr);
	*(uint16_t *)&wh->i_dur[0] = 0;	/* filled by HW */
	*(uint16_t *)&wh->i_seq[0] = 0;	/* filled by HW */

	frm = (uint8_t *)(wh + 1);
	*frm++ = IEEE80211_ELEMID_SSID;
	*frm++ = 0;
	/* hardware inserts SSID */

	/* Tell the firmware where the MAC header is. */
	preq->mac_header.offset = 0;
	preq->mac_header.len = htole16(frm - (uint8_t *)wh);
	remain -= frm - (uint8_t *)wh;

	/* Fill in 2GHz IEs and tell firmware where they are. */
	rs = &ic->ic_sup_rates[IEEE80211_MODE_11G];
	if (rs->rs_nrates > IEEE80211_RATE_SIZE) {
		if (remain < 4 + rs->rs_nrates)
			return ENOBUFS;
	} else if (remain < 2 + rs->rs_nrates)
		return ENOBUFS;
	preq->band_data[0].offset = htole16(frm - (uint8_t *)wh);
	pos = frm;
	frm = ieee80211_add_rates(frm, rs);
	if (rs->rs_nrates > IEEE80211_RATE_SIZE)
		frm = ieee80211_add_xrates(frm, rs);
	remain -= frm - pos;

	if (isset(sc->sc_enabled_capa,
	    IWX_UCODE_TLV_CAPA_DS_PARAM_SET_IE_SUPPORT)) {
		if (remain < 3)
			return ENOBUFS;
		*frm++ = IEEE80211_ELEMID_DSPARMS;
		*frm++ = 1;
		*frm++ = 0;
		remain -= 3;
	}
	preq->band_data[0].len = htole16(frm - pos);

	if (sc->sc_nvm.sku_cap_band_52GHz_enable) {
		/* Fill in 5GHz IEs. */
		rs = &ic->ic_sup_rates[IEEE80211_MODE_11A];
		if (rs->rs_nrates > IEEE80211_RATE_SIZE) {
			if (remain < 4 + rs->rs_nrates)
				return ENOBUFS;
		} else if (remain < 2 + rs->rs_nrates)
			return ENOBUFS;
		preq->band_data[1].offset = htole16(frm - (uint8_t *)wh);
		pos = frm;
		frm = ieee80211_add_rates(frm, rs);
		if (rs->rs_nrates > IEEE80211_RATE_SIZE)
			frm = ieee80211_add_xrates(frm, rs);
		preq->band_data[1].len = htole16(frm - pos);
	}

	/* Send 11n IEs on both 2GHz and 5GHz bands. */
	preq->common_data.offset = htole16(frm - (uint8_t *)wh);
	pos = frm;

	preq->common_data.len = htole16(frm - pos);

	return 0;
}

int
iwx_config_umac_scan_reduced(struct iwx_softc *sc)
{
	struct iwx_scan_config scan_cfg;
	struct iwx_host_cmd hcmd = {
		.id = iwx_cmd_id(IWX_SCAN_CFG_CMD, IWX_LONG_GROUP, 0),
		.len[0] = sizeof(scan_cfg),
		.data[0] = &scan_cfg,
		.flags = 0,
	};
	int cmdver;

	if (!isset(sc->sc_ucode_api, IWX_UCODE_TLV_API_REDUCED_SCAN_CONFIG)) {
		printf("%s: firmware does not support reduced scan config\n",
		    device_xname(sc->sc_dev));
		return ENOTSUP;
	}

	memset(&scan_cfg, 0, sizeof(scan_cfg));

	/*
	 * SCAN_CFG version >= 5 implies that the broadcast
	 * STA ID field is deprecated.
	 */
	cmdver = iwx_lookup_cmd_ver(sc, IWX_LONG_GROUP, IWX_SCAN_CFG_CMD);
	if (cmdver == IWX_FW_CMD_VER_UNKNOWN || cmdver < 5)
		scan_cfg.bcast_sta_id = 0xff;

	scan_cfg.tx_chains = htole32(iwx_fw_valid_tx_ant(sc));
	scan_cfg.rx_chains = htole32(iwx_fw_valid_rx_ant(sc));

	return iwx_send_cmd(sc, &hcmd);
}

uint16_t
iwx_scan_umac_flags_v2(struct iwx_softc *sc, int bgscan)
{
	struct ieee80211com *ic = &sc->sc_ic;
	uint16_t flags = 0;

	if (ic->ic_des_esslen == 0)
		flags |= IWX_UMAC_SCAN_GEN_FLAGS_V2_FORCE_PASSIVE;

	flags |= IWX_UMAC_SCAN_GEN_FLAGS_V2_PASS_ALL;
	flags |= IWX_UMAC_SCAN_GEN_FLAGS_V2_NTFY_ITER_COMPLETE;
	flags |= IWX_UMAC_SCAN_GEN_FLAGS_V2_ADAPTIVE_DWELL;

	return flags;
}

/* The `bgscan' argument of the scan functions. */
#define IWX_SCAN_FOREGROUND	0
#define IWX_SCAN_BACKGROUND	1	/* asynchronous command */
#define IWX_SCAN_ASSOCIATED	2	/* the same timing, the caller may sleep */

#define IWX_SCAN_DWELL_ACTIVE		10
#define IWX_SCAN_DWELL_PASSIVE		110

/* adaptive dwell max budget time [TU] for full scan */
#define IWX_SCAN_ADWELL_MAX_BUDGET_FULL_SCAN 300
/* adaptive dwell max budget time [TU] for directed scan */
#define IWX_SCAN_ADWELL_MAX_BUDGET_DIRECTED_SCAN 100
/* adaptive dwell default high band APs number */
#define IWX_SCAN_ADWELL_DEFAULT_HB_N_APS 8
/* adaptive dwell default low band APs number */
#define IWX_SCAN_ADWELL_DEFAULT_LB_N_APS 2
/* adaptive dwell default APs number in social channels (1, 6, 11) */
#define IWX_SCAN_ADWELL_DEFAULT_N_APS_SOCIAL 10
/* adaptive dwell number of APs override for p2p friendly GO channels */
#define IWX_SCAN_ADWELL_N_APS_GO_FRIENDLY 10
/* adaptive dwell number of APs override for social channels */
#define IWX_SCAN_ADWELL_N_APS_SOCIAL_CHS 2

void
iwx_scan_umac_dwell_v10(struct iwx_softc *sc,
    struct iwx_scan_general_params_v10 *general_params, int bgscan)
{
	uint32_t suspend_time, max_out_time;
	uint8_t active_dwell, passive_dwell;

	active_dwell = IWX_SCAN_DWELL_ACTIVE;
	passive_dwell = IWX_SCAN_DWELL_PASSIVE;

	general_params->adwell_default_social_chn =
		IWX_SCAN_ADWELL_DEFAULT_N_APS_SOCIAL;
	general_params->adwell_default_2g = IWX_SCAN_ADWELL_DEFAULT_LB_N_APS;
	general_params->adwell_default_5g = IWX_SCAN_ADWELL_DEFAULT_HB_N_APS;

	if (bgscan)
		general_params->adwell_max_budget =
			htole16(IWX_SCAN_ADWELL_MAX_BUDGET_DIRECTED_SCAN);
	else
		general_params->adwell_max_budget =
			htole16(IWX_SCAN_ADWELL_MAX_BUDGET_FULL_SCAN);

	general_params->scan_priority = htole32(IWX_SCAN_PRIORITY_EXT_6);
	if (bgscan) {
		max_out_time = htole32(120);
		suspend_time = htole32(120);
	} else {
		max_out_time = htole32(0);
		suspend_time = htole32(0);
	}
	general_params->max_out_of_time[IWX_SCAN_LB_LMAC_IDX] =
		htole32(max_out_time);
	general_params->suspend_time[IWX_SCAN_LB_LMAC_IDX] =
		htole32(suspend_time);
	general_params->max_out_of_time[IWX_SCAN_HB_LMAC_IDX] =
		htole32(max_out_time);
	general_params->suspend_time[IWX_SCAN_HB_LMAC_IDX] =
		htole32(suspend_time);

	general_params->active_dwell[IWX_SCAN_LB_LMAC_IDX] = active_dwell;
	general_params->passive_dwell[IWX_SCAN_LB_LMAC_IDX] = passive_dwell;
	general_params->active_dwell[IWX_SCAN_HB_LMAC_IDX] = active_dwell;
	general_params->passive_dwell[IWX_SCAN_HB_LMAC_IDX] = passive_dwell;
}

void
iwx_scan_umac_dwell_v11(struct iwx_softc *sc,
    struct iwx_scan_general_params_v11 *general_params, int bgscan)
{
	uint32_t suspend_time, max_out_time;
	uint8_t active_dwell, passive_dwell;

	active_dwell = IWX_SCAN_DWELL_ACTIVE;
	passive_dwell = IWX_SCAN_DWELL_PASSIVE;

	general_params->adwell_default_social_chn =
		IWX_SCAN_ADWELL_DEFAULT_N_APS_SOCIAL;
	general_params->adwell_default_2g = IWX_SCAN_ADWELL_DEFAULT_LB_N_APS;
	general_params->adwell_default_5g = IWX_SCAN_ADWELL_DEFAULT_HB_N_APS;

	if (bgscan)
		general_params->adwell_max_budget =
			htole16(IWX_SCAN_ADWELL_MAX_BUDGET_DIRECTED_SCAN);
	else
		general_params->adwell_max_budget =
			htole16(IWX_SCAN_ADWELL_MAX_BUDGET_FULL_SCAN);

	general_params->scan_priority = htole32(IWX_SCAN_PRIORITY_EXT_6);
	if (bgscan) {
		max_out_time = htole32(120);
		suspend_time = htole32(120);
	} else {
		max_out_time = htole32(0);
		suspend_time = htole32(0);
	}
	general_params->max_out_of_time[IWX_SCAN_LB_LMAC_IDX] =
		htole32(max_out_time);
	general_params->suspend_time[IWX_SCAN_LB_LMAC_IDX] =
		htole32(suspend_time);
	general_params->max_out_of_time[IWX_SCAN_HB_LMAC_IDX] =
		htole32(max_out_time);
	general_params->suspend_time[IWX_SCAN_HB_LMAC_IDX] =
		htole32(suspend_time);

	general_params->active_dwell[IWX_SCAN_LB_LMAC_IDX] = active_dwell;
	general_params->passive_dwell[IWX_SCAN_LB_LMAC_IDX] = passive_dwell;
	general_params->active_dwell[IWX_SCAN_HB_LMAC_IDX] = active_dwell;
	general_params->passive_dwell[IWX_SCAN_HB_LMAC_IDX] = passive_dwell;
}

void
iwx_scan_umac_fill_general_p_v10(struct iwx_softc *sc,
    struct iwx_scan_general_params_v10 *gp, uint16_t gen_flags, int bgscan)
{
	iwx_scan_umac_dwell_v10(sc, gp, bgscan);

	gp->flags = htole16(gen_flags);

	if (gen_flags & IWX_UMAC_SCAN_GEN_FLAGS_V2_FRAGMENTED_LMAC1)
		gp->num_of_fragments[IWX_SCAN_LB_LMAC_IDX] = 3;
	if (gen_flags & IWX_UMAC_SCAN_GEN_FLAGS_V2_FRAGMENTED_LMAC2)
		gp->num_of_fragments[IWX_SCAN_HB_LMAC_IDX] = 3;

	gp->scan_start_mac_id = 0;
}

void
iwx_scan_umac_fill_general_p_v11(struct iwx_softc *sc,
    struct iwx_scan_general_params_v11 *gp, uint16_t gen_flags, int bgscan)
{
	iwx_scan_umac_dwell_v11(sc, gp, bgscan);

	gp->flags = htole16(gen_flags);
	gp->scan_start_mac_or_link_id = 0;

	if (gen_flags & IWX_UMAC_SCAN_GEN_FLAGS_V2_FRAGMENTED_LMAC1)
		gp->num_of_fragments[IWX_SCAN_LB_LMAC_IDX] = 3;
	if (gen_flags & IWX_UMAC_SCAN_GEN_FLAGS_V2_FRAGMENTED_LMAC2)
		gp->num_of_fragments[IWX_SCAN_HB_LMAC_IDX] = 3;
}

void
iwx_scan_umac_fill_ch_p_v6(struct iwx_softc *sc,
    struct iwx_scan_channel_params_v6 *cp, uint32_t channel_cfg_flags,
    int n_ssid)
{
	cp->flags = IWX_SCAN_CHANNEL_FLAG_ENABLE_CHAN_ORDER;

	cp->count = iwx_umac_scan_fill_channels(sc, cp->channel_config,
	    nitems(cp->channel_config), n_ssid, channel_cfg_flags);

	cp->n_aps_override[0] = IWX_SCAN_ADWELL_N_APS_GO_FRIENDLY;
	cp->n_aps_override[1] = IWX_SCAN_ADWELL_N_APS_SOCIAL_CHS;
}

void
iwx_scan_umac_fill_ch_p_v7(struct iwx_softc *sc,
    struct iwx_scan_channel_params_v7 *cp, uint32_t channel_cfg_flags,
    int n_ssid)
{
	cp->flags = IWX_SCAN_CHANNEL_FLAG_ENABLE_CHAN_ORDER;

	cp->count = iwx_umac_scan_fill_channels_v5(sc, cp->channel_config,
	    nitems(cp->channel_config), n_ssid, channel_cfg_flags);

	cp->n_aps_override[0] = IWX_SCAN_ADWELL_N_APS_GO_FRIENDLY;
	cp->n_aps_override[1] = IWX_SCAN_ADWELL_N_APS_SOCIAL_CHS;
}

int
iwx_umac_scan_v14(struct iwx_softc *sc, int bgscan)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_host_cmd hcmd = {
		.id = iwx_cmd_id(IWX_SCAN_REQ_UMAC, IWX_LONG_GROUP, 0),
		.len = { 0, },
		.data = { NULL, },
		.flags = 0,
	};
	struct iwx_scan_req_umac_v14 *cmd;
	struct iwx_scan_req_params_v14 *scan_p;
	int err, async = (bgscan == IWX_SCAN_BACKGROUND), n_ssid = 0;
	uint16_t gen_flags;
	uint32_t bitmap_ssid = 0;

	cmd = malloc(sizeof(*cmd), M_DEVBUF,
	    (async ? M_NOWAIT : M_WAIT) | M_CANFAIL | M_ZERO);
	if (cmd == NULL)
		return ENOMEM;

	scan_p = &cmd->scan_params;

	cmd->ooc_priority = htole32(IWX_SCAN_PRIORITY_EXT_6);
	cmd->uid = htole32(0);

	gen_flags = iwx_scan_umac_flags_v2(sc, bgscan);
	iwx_scan_umac_fill_general_p_v10(sc, &scan_p->general_params,
	    gen_flags, bgscan);

	scan_p->periodic_params.schedule[0].interval = htole16(0);
	scan_p->periodic_params.schedule[0].iter_count = 1;

	err = iwx_fill_probe_req(sc, &scan_p->probe_params.preq);
	if (err) {
		iwx_free(cmd, M_DEVBUF, sizeof(*cmd));
		return err;
	}

	if (ic->ic_des_esslen != 0) {
		scan_p->probe_params.direct_scan[0].id = IEEE80211_ELEMID_SSID;
		scan_p->probe_params.direct_scan[0].len = ic->ic_des_esslen;
		memcpy(scan_p->probe_params.direct_scan[0].ssid,
		    ic->ic_des_essid, ic->ic_des_esslen);
		bitmap_ssid |= (1 << 0);
		n_ssid = 1;
	}

	iwx_scan_umac_fill_ch_p_v6(sc, &scan_p->channel_params, bitmap_ssid,
	    n_ssid);

	hcmd.len[0] = sizeof(*cmd);
	hcmd.data[0] = (void *)cmd;
	hcmd.flags |= async ? IWX_CMD_ASYNC : 0;

	err = iwx_send_cmd(sc, &hcmd);
	iwx_free(cmd, M_DEVBUF, sizeof(*cmd));
	return err;
}

int
iwx_umac_scan_v17(struct iwx_softc *sc, int bgscan)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_host_cmd hcmd = {
		.id = iwx_cmd_id(IWX_SCAN_REQ_UMAC, IWX_LONG_GROUP, 0),
		.len = { 0, },
		.data = { NULL, },
		.flags = 0,
	};
	struct iwx_scan_req_umac_v17 *cmd;
	struct iwx_scan_req_params_v17 *scan_p;
	int err, async = (bgscan == IWX_SCAN_BACKGROUND), n_ssid = 0;
	uint16_t gen_flags;
	uint32_t bitmap_ssid = 0;

	cmd = malloc(sizeof(*cmd), M_DEVBUF,
	    (async ? M_NOWAIT : M_WAIT) | M_CANFAIL | M_ZERO);
	if (cmd == NULL)
		return ENOMEM;

	scan_p = &cmd->scan_params;

	cmd->ooc_priority = htole32(IWX_SCAN_PRIORITY_EXT_6);
	cmd->uid = htole32(0);

	gen_flags = iwx_scan_umac_flags_v2(sc, bgscan);
	iwx_scan_umac_fill_general_p_v11(sc, &scan_p->general_params,
	    gen_flags, bgscan);

	scan_p->periodic_params.schedule[0].interval = htole16(0);
	scan_p->periodic_params.schedule[0].iter_count = 1;

	err = iwx_fill_probe_req(sc, &scan_p->probe_params.preq);
	if (err) {
		iwx_free(cmd, M_DEVBUF, sizeof(*cmd));
		return err;
	}

	if (ic->ic_des_esslen != 0) {
		scan_p->probe_params.direct_scan[0].id = IEEE80211_ELEMID_SSID;
		scan_p->probe_params.direct_scan[0].len = ic->ic_des_esslen;
		memcpy(scan_p->probe_params.direct_scan[0].ssid,
		    ic->ic_des_essid, ic->ic_des_esslen);
		bitmap_ssid |= (1 << 0);
		n_ssid = 1;
	}

	iwx_scan_umac_fill_ch_p_v7(sc, &scan_p->channel_params, bitmap_ssid,
	    n_ssid);

	hcmd.len[0] = sizeof(*cmd);
	hcmd.data[0] = (void *)cmd;
	hcmd.flags |= async ? IWX_CMD_ASYNC : 0;

	err = iwx_send_cmd(sc, &hcmd);
	iwx_free(cmd, M_DEVBUF, sizeof(*cmd));
	return err;
}

void
iwx_mcc_update(struct iwx_softc *sc, struct iwx_mcc_chub_notif *notif)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ifnet *ifp = IC2IFP(ic);
	char alpha2[3];

	snprintf(alpha2, sizeof(alpha2), "%c%c",
	    (le16toh(notif->mcc) & 0xff00) >> 8, le16toh(notif->mcc) & 0xff);

	if (ifp->if_flags & IFF_DEBUG) {
		printf("%s: firmware has detected regulatory domain '%s' "
		    "(0x%x)\n", device_xname(sc->sc_dev), alpha2, le16toh(notif->mcc));
	}

	/*
	 * Under LAR the firmware starts in the world domain, where every
	 * 5 GHz channel is passive.  Ask for the detected country's channel
	 * profile, as Linux does, so that active scans and the 40/80 MHz
	 * flags of that country apply.  Not under a connection: see
	 * iwx_ht_mcc_follow().
	 */
	if (!iwx_ht_mcc_follow(alpha2, sc->sc_mcc_cur, notif->source_id,
	    ic->ic_state > IEEE80211_S_SCAN)) {
		if (ifp->if_flags & IFF_DEBUG)
			printf("%s: regulatory domain stays %.2s\n",
			    device_xname(sc->sc_dev), sc->sc_mcc_cur);
		return;
	}
	memcpy(sc->sc_mcc_new, alpha2, 3);
	iwx_add_task(sc, sc->sc_systq, &sc->mcc_task);
}

void
iwx_mcc_task(void *arg)
{
	struct iwx_softc *sc = arg;
	char alpha2[3];
	int err, s = splnet();

	if (sc->sc_flags & IWX_FLAG_SHUTDOWN) {
		refcnt_rele_wake(&sc->task_refs);
		splx(s);
		return;
	}

	memcpy(alpha2, sc->sc_mcc_new, sizeof(alpha2));
	err = iwx_send_update_mcc_cmd(sc, alpha2);
	if (err) {
		printf("%s: could not apply regulatory domain %s (error %d)\n",
		    device_xname(sc->sc_dev), alpha2, err);
	} else {
		memcpy(sc->sc_mcc_cur, alpha2, sizeof(alpha2));
		printf("%s: regulatory domain %s\n",
		    device_xname(sc->sc_dev), alpha2);
	}

	refcnt_rele_wake(&sc->task_refs);
	splx(s);
}

uint8_t
iwx_ridx2rate(struct ieee80211_rateset *rs, int ridx)
{
	int i;
	uint8_t rval;

	for (i = 0; i < rs->rs_nrates; i++) {
		rval = (rs->rs_rates[i] & IEEE80211_RATE_VAL);
		if (rval == iwx_rates[ridx].rate)
			return rs->rs_rates[i];
	}

	return 0;
}

int
iwx_rval2ridx(int rval)
{
	int ridx;

	for (ridx = 0; ridx < (int)nitems(iwx_rates); ridx++) {
		if (iwx_rates[ridx].plcp == IWX_RATE_INVM_PLCP)
			continue;
		if (rval == iwx_rates[ridx].rate)
			break;
	}

	return ridx;
}

void
iwx_ack_rates(struct iwx_softc *sc, struct iwx_node *in, int *cck_rates,
    int *ofdm_rates)
{
	struct ieee80211_node *ni = &in->in_ni;
	struct ieee80211_rateset *rs = &ni->ni_rates;
	int lowest_present_ofdm = -1;
	int lowest_present_cck = -1;
	uint8_t cck = 0;
	uint8_t ofdm = 0;
	int i;

	if (ni->ni_chan == IEEE80211_CHAN_ANYC ||
	    IEEE80211_IS_CHAN_2GHZ(ni->ni_chan)) {
		for (i = IWX_FIRST_CCK_RATE; i < IWX_FIRST_OFDM_RATE; i++) {
			if ((iwx_ridx2rate(rs, i) & IEEE80211_RATE_BASIC) == 0)
				continue;
			cck |= (1 << i);
			if (lowest_present_cck == -1 || lowest_present_cck > i)
				lowest_present_cck = i;
		}
	}
	for (i = IWX_FIRST_OFDM_RATE; i <= IWX_LAST_NON_HT_RATE; i++) {
		if ((iwx_ridx2rate(rs, i) & IEEE80211_RATE_BASIC) == 0)
			continue;
		ofdm |= (1 << (i - IWX_FIRST_OFDM_RATE));
		if (lowest_present_ofdm == -1 || lowest_present_ofdm > i)
			lowest_present_ofdm = i;
	}

	/*
	 * Now we've got the basic rates as bitmaps in the ofdm and cck
	 * variables. This isn't sufficient though, as there might not
	 * be all the right rates in the bitmap. E.g. if the only basic
	 * rates are 5.5 Mbps and 11 Mbps, we still need to add 1 Mbps
	 * and 6 Mbps because the 802.11-2007 standard says in 9.6:
	 *
	 *    [...] a STA responding to a received frame shall transmit
	 *    its Control Response frame [...] at the highest rate in the
	 *    BSSBasicRateSet parameter that is less than or equal to the
	 *    rate of the immediately previous frame in the frame exchange
	 *    sequence ([...]) and that is of the same modulation class
	 *    ([...]) as the received frame. If no rate contained in the
	 *    BSSBasicRateSet parameter meets these conditions, then the
	 *    control frame sent in response to a received frame shall be
	 *    transmitted at the highest mandatory rate of the PHY that is
	 *    less than or equal to the rate of the received frame, and
	 *    that is of the same modulation class as the received frame.
	 *
	 * As a consequence, we need to add all mandatory rates that are
	 * lower than all of the basic rates to these bitmaps.
	 */

	if (IWX_RATE_24M_INDEX < lowest_present_ofdm)
		ofdm |= IWX_RATE_BIT_MSK(24) >> IWX_FIRST_OFDM_RATE;
	if (IWX_RATE_12M_INDEX < lowest_present_ofdm)
		ofdm |= IWX_RATE_BIT_MSK(12) >> IWX_FIRST_OFDM_RATE;
	/* 6M already there or needed so always add */
	ofdm |= IWX_RATE_BIT_MSK(6) >> IWX_FIRST_OFDM_RATE;

	/*
	 * CCK is a bit more complex with DSSS vs. HR/DSSS vs. ERP.
	 * Note, however:
	 *  - if no CCK rates are basic, it must be ERP since there must
	 *    be some basic rates at all, so they're OFDM => ERP PHY
	 *    (or we're in 5 GHz, and the cck bitmap will never be used)
	 *  - if 11M is a basic rate, it must be ERP as well, so add 5.5M
	 *  - if 5.5M is basic, 1M and 2M are mandatory
	 *  - if 2M is basic, 1M is mandatory
	 *  - if 1M is basic, that's the only valid ACK rate.
	 * As a consequence, it's not as complicated as it sounds, just add
	 * any lower rates to the ACK rate bitmap.
	 */
	if (IWX_RATE_11M_INDEX < lowest_present_cck)
		cck |= IWX_RATE_BIT_MSK(11) >> IWX_FIRST_CCK_RATE;
	if (IWX_RATE_5M_INDEX < lowest_present_cck)
		cck |= IWX_RATE_BIT_MSK(5) >> IWX_FIRST_CCK_RATE;
	if (IWX_RATE_2M_INDEX < lowest_present_cck)
		cck |= IWX_RATE_BIT_MSK(2) >> IWX_FIRST_CCK_RATE;
	/* 1M already there or needed so always add */
	cck |= IWX_RATE_BIT_MSK(1) >> IWX_FIRST_CCK_RATE;

	*cck_rates = cck;
	*ofdm_rates = ofdm;
}

void
iwx_mac_ctxt_cmd_common(struct iwx_softc *sc, struct iwx_node *in,
    struct iwx_mac_ctx_cmd *cmd, uint32_t action)
{
#define IWX_EXP2(x)	((1 << (x)) - 1)	/* CWmin = 2^ECWmin - 1 */
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_node *ni = &in->in_ni;
	int cck_ack_rates, ofdm_ack_rates;
	int i;

	cmd->id_and_color = htole32(IWX_FW_CMD_ID_AND_COLOR(in->in_id,
	    in->in_color));
	cmd->action = htole32(action);

	if (action == IWX_FW_CTXT_ACTION_REMOVE)
		return;

	if (ic->ic_opmode == IEEE80211_M_MONITOR)
		cmd->mac_type = htole32(IWX_FW_MAC_TYPE_LISTENER);
	else if (ic->ic_opmode == IEEE80211_M_STA)
		cmd->mac_type = htole32(IWX_FW_MAC_TYPE_BSS_STA);
	else
		panic("unsupported operating mode %d", ic->ic_opmode);
	cmd->tsf_id = htole32(IWX_TSF_ID_A);

	IEEE80211_ADDR_COPY(cmd->node_addr, ic->ic_myaddr);
	if (ic->ic_opmode == IEEE80211_M_MONITOR) {
		IEEE80211_ADDR_COPY(cmd->bssid_addr, etherbroadcastaddr);
		return;
	}

	IEEE80211_ADDR_COPY(cmd->bssid_addr, in->in_macaddr);
	iwx_ack_rates(sc, in, &cck_ack_rates, &ofdm_ack_rates);
	cmd->cck_rates = htole32(cck_ack_rates);
	cmd->ofdm_rates = htole32(ofdm_ack_rates);

	cmd->cck_short_preamble
	    = htole32((ic->ic_flags & IEEE80211_F_SHPREAMBLE)
	      ? IWX_MAC_FLG_SHORT_PREAMBLE : 0);
	cmd->short_slot
	    = htole32((ic->ic_flags & IEEE80211_F_SHSLOT)
	      ? IWX_MAC_FLG_SHORT_SLOT : 0);

	for (i = 0; i < WME_NUM_AC; i++) {
		const struct wmeParams *ac =
		    &ic->ic_wme.wme_chanParams.cap_wmeParams[i];
		int txf;

		if (sc->sc_device_family >= IWX_DEVICE_FAMILY_BZ)
			txf = iwx_ac_to_bz_tx_fifo[i];
		else
			txf = iwx_ac_to_tx_fifo[i];

		cmd->ac[txf].cw_min = htole16(IWX_EXP2(ac->wmep_logcwmin));
		cmd->ac[txf].cw_max = htole16(IWX_EXP2(ac->wmep_logcwmax));
		cmd->ac[txf].aifsn = ac->wmep_aifsn;
		cmd->ac[txf].fifos_mask = (1 << txf);
		cmd->ac[txf].edca_txop = htole16(ac->wmep_txopLimit * 32);
	}
	if (ni->ni_flags & IEEE80211_NODE_QOS)
		cmd->qos_flags |= htole32(IWX_MAC_QOS_FLG_UPDATE_EDCA);

#if defined(IWX_HT)
	if (ni->ni_flags & IEEE80211_NODE_HT) {
		enum ieee80211_htprot htprot =
		    (ni->ni_htop1 & IEEE80211_HTOP1_PROT_MASK);
		switch (htprot) {
		case IEEE80211_HTPROT_NONE:
			break;
		case IEEE80211_HTPROT_NONMEMBER:
		case IEEE80211_HTPROT_NONHT_MIXED:
			cmd->protection_flags |=
			    htole32(IWX_MAC_PROT_FLG_HT_PROT |
			    IWX_MAC_PROT_FLG_FAT_PROT);
			break;
		case IEEE80211_HTPROT_20MHZ:
			if (in->in_phyctxt &&
			    (in->in_phyctxt->sco == IEEE80211_HTOP0_SCO_SCA ||
			    in->in_phyctxt->sco == IEEE80211_HTOP0_SCO_SCB)) {
				cmd->protection_flags |=
				    htole32(IWX_MAC_PROT_FLG_HT_PROT |
				    IWX_MAC_PROT_FLG_FAT_PROT);
			}
			break;
		default:
			break;
		}

		cmd->qos_flags |= htole32(IWX_MAC_QOS_FLG_TGN);
	}
#endif /* IWX_HT */
	if (ic->ic_flags & IEEE80211_F_USEPROT)
		cmd->protection_flags |= htole32(IWX_MAC_PROT_FLG_TGG_PROTECT);

	cmd->filter_flags = htole32(IWX_MAC_FILTER_ACCEPT_GRP);
#undef IWX_EXP2
}

void
iwx_mac_ctxt_cmd_fill_sta(struct iwx_softc *sc, struct iwx_node *in,
    struct iwx_mac_data_sta *sta, int assoc)
{
	struct ieee80211_node *ni = &in->in_ni;
	uint32_t dtim_off;
	uint64_t tsf;

	dtim_off = ni->ni_dtim_count * ni->ni_intval * IEEE80211_DUR_TU;
	memcpy(&tsf, (const void *)&ni->ni_tstamp, sizeof(tsf));
	tsf = letoh64(tsf);

	sta->is_assoc = htole32(assoc);
	if (assoc) {
		sta->dtim_time = htole32(ni->ni_rstamp + dtim_off);
		sta->dtim_tsf = htole64(tsf + dtim_off);
		sta->assoc_beacon_arrive_time = htole32(ni->ni_rstamp);
	}
	sta->bi = htole32(ni->ni_intval);
	sta->dtim_interval = htole32(ni->ni_intval * ni->ni_dtim_period);
	sta->data_policy = htole32(0);
	sta->listen_interval = htole32(10);
	sta->assoc_id = htole32(IEEE80211_AID(ni->ni_associd));
}

int
iwx_mac_ctxt_cmd(struct iwx_softc *sc, struct iwx_node *in, uint32_t action,
    int assoc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_node *ni = &in->in_ni;
	struct iwx_mac_ctx_cmd cmd;
	const struct wmeParams *params =
	    ic->ic_wme.wme_chanParams.cap_wmeParams;
	int active = (sc->sc_flags & IWX_FLAG_MAC_ACTIVE);
	int ac;

	if (action == IWX_FW_CTXT_ACTION_ADD && active)
		panic("MAC already added");
	if (action == IWX_FW_CTXT_ACTION_REMOVE && !active)
		panic("MAC already removed");

	if (sc->sc_use_mld_api)
		return iwx_mld_mac_ctxt_cmd(sc, in, action, assoc);

	/* These firmware fields hold microseconds in 16 bits. */
	if (action != IWX_FW_CTXT_ACTION_REMOVE &&
	    ic->ic_opmode != IEEE80211_M_MONITOR)
		for (ac = 0; ac < WME_NUM_AC; ac++)
			if (params[ac].wmep_txopLimit > 2047)
				return EOPNOTSUPP;

	memset(&cmd, 0, sizeof(cmd));

	iwx_mac_ctxt_cmd_common(sc, in, &cmd, action);

	if (action == IWX_FW_CTXT_ACTION_REMOVE) {
		return iwx_send_cmd_pdu(sc, IWX_MAC_CONTEXT_CMD, 0,
		    sizeof(cmd), &cmd);
	}

	if (ic->ic_opmode == IEEE80211_M_MONITOR) {
		cmd.filter_flags |= htole32(IWX_MAC_FILTER_IN_PROMISC |
		    IWX_MAC_FILTER_IN_CONTROL_AND_MGMT |
		    IWX_MAC_FILTER_ACCEPT_GRP |
		    IWX_MAC_FILTER_IN_BEACON |
		    IWX_MAC_FILTER_IN_PROBE_REQUEST |
		    IWX_MAC_FILTER_IN_CRC32);
	} else if (!assoc || !ni->ni_associd || !ni->ni_dtim_period) {
		/*
		 * Allow beacons to pass through as long as we are not
		 * associated or we do not have dtim period information.
		 */
		cmd.filter_flags |= htole32(IWX_MAC_FILTER_IN_BEACON);
	}
	iwx_mac_ctxt_cmd_fill_sta(sc, in, &cmd.sta, assoc);
	return iwx_send_cmd_pdu(sc, IWX_MAC_CONTEXT_CMD, 0, sizeof(cmd), &cmd);
}

int
iwx_mld_mac_ctxt_cmd(struct iwx_softc *sc, struct iwx_node *in,
    uint32_t action, int assoc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_node *ni = &in->in_ni;
	struct iwx_mac_config_cmd cmd;

	memset(&cmd, 0, sizeof(cmd));
	cmd.id_and_color = htole32(in->in_id);
	cmd.action = htole32(action);

	if (action == IWX_FW_CTXT_ACTION_REMOVE) {
		return iwx_send_cmd_pdu(sc,
		    IWX_WIDE_ID(IWX_MAC_CONF_GROUP, IWX_MAC_CONFIG_CMD),
		    0, sizeof(cmd), &cmd);
	}

	if (ic->ic_opmode == IEEE80211_M_MONITOR)
		cmd.mac_type = htole32(IWX_FW_MAC_TYPE_LISTENER);
	else if (ic->ic_opmode == IEEE80211_M_STA)
		cmd.mac_type = htole32(IWX_FW_MAC_TYPE_BSS_STA);
	else
		panic("unsupported operating mode %d", ic->ic_opmode);
	IEEE80211_ADDR_COPY(cmd.local_mld_addr, ic->ic_myaddr);
	cmd.client.assoc_id = htole32(IEEE80211_AID(ni->ni_associd));
	cmd.client.is_assoc = assoc ? 1 : 0;
	if (assoc && in->in_ht && in->in_htt.mode >= IWX_HT_TLC_MODE_HE) {
		/* As Linux: HE once associated; no ACK-enabled A-MPDUs. */
		cmd.he_support = htole16(1);
		cmd.nic_not_ack_enabled = htole32(1);
	}
	if (assoc && in->in_ht && in->in_htt.mode == IWX_HT_TLC_MODE_EHT) {
		/*
		 * Version 2 has a 32-bit eht_support after two 16-bit
		 * fields; versions 3 and 4 have one byte each for HE, HE AP,
		 * EHT and UHR there instead, so EHT is the low byte of
		 * he_ap_support and the 32-bit field must stay zero.
		 */
		if (iwx_lookup_cmd_ver(sc, IWX_MAC_CONF_GROUP,
		    IWX_MAC_CONFIG_CMD) == 2)
			cmd.eht_support = htole32(1);
		else
			cmd.he_ap_support = htole16(1);
	}

	cmd.filter_flags = htole32(IWX_MAC_CFG_FILTER_ACCEPT_GRP);
	if (ic->ic_opmode == IEEE80211_M_MONITOR) {
		cmd.filter_flags |= htole32(IWX_MAC_CFG_FILTER_PROMISC |
		    IWX_MAC_FILTER_IN_CONTROL_AND_MGMT |
		    IWX_MAC_CFG_FILTER_ACCEPT_BEACON |
		    IWX_MAC_CFG_FILTER_ACCEPT_PROBE_REQ |
		    IWX_MAC_CFG_FILTER_ACCEPT_GRP);
	} else if (!assoc || !ni->ni_associd || !ni->ni_dtim_period) {
		/*
		 * Allow beacons to pass through as long as we are not
		 * associated or we do not have dtim period information.
		 */
		cmd.filter_flags |= htole32(IWX_MAC_CFG_FILTER_ACCEPT_BEACON);
	}

	return iwx_send_cmd_pdu(sc,
	    IWX_WIDE_ID(IWX_MAC_CONF_GROUP, IWX_MAC_CONFIG_CMD),
	    0, sizeof(cmd), &cmd);
}

int
iwx_send_statistics_cmd_clear(struct iwx_softc *sc)
{
	struct iwx_statistics_cmd scmd = {
		.flags = htole32(IWX_STATISTICS_FLG_CLEAR)
	};
	struct iwx_host_cmd cmd = {
		.id = IWX_STATISTICS_CMD,
		.len[0] = sizeof(scmd),
		.data[0] = &scmd,
		.flags = IWX_CMD_WANT_RESP,
		.resp_pkt_len = sizeof(struct iwx_notif_statistics),
	};
	int err;

	err = iwx_send_cmd(sc, &cmd);
	if (err)
		return err;

	iwx_free_resp(sc, &cmd);
	return 0;
}

int
iwx_send_system_statistics_cmd_clear(struct iwx_softc *sc)
{
	struct iwx_system_statistics_cmd scmd = {
		.cfg_mask = htole32(IWX_STATS_CFG_FLG_ON_DEMAND_NTFY_MSK),
		.type_id_mask = htole32(IWX_STATS_NTFY_TYPE_ID_OPER |
		    IWX_STATS_NTFY_TYPE_ID_OPER_PART1),
	};
	struct iwx_host_cmd cmd = {
		.id = IWX_WIDE_ID(IWX_SYSTEM_GROUP, IWX_SYSTEM_STATISTICS_CMD),
		.len[0] = sizeof(scmd),
		.data[0] = &scmd,
		.flags = IWX_CMD_ASYNC,
	};
	int err;

	sc->sc_system_stats_cleared = 0;

	err = iwx_send_cmd(sc, &cmd);
	if (err)
		return err;

	/* Wait for SYSTEM_STATISTICS_END_NOTIF firmware notification. */
	while (!sc->sc_system_stats_cleared) {
		err = tsleep_nsec(&sc->sc_system_stats_cleared, 0, "iwxstat",
		    SEC_TO_NSEC(1));
		if (err)
			break;
	}

	return err;
}

int
iwx_clear_statistics(struct iwx_softc *sc)
{
	uint32_t ver;

	ver = iwx_lookup_cmd_ver(sc, IWX_SYSTEM_GROUP,
	    IWX_SYSTEM_STATISTICS_CMD);

	switch (ver) {
	case IWX_FW_CMD_VER_UNKNOWN:
		return iwx_send_statistics_cmd_clear(sc);
	case 1:
		return iwx_send_system_statistics_cmd_clear(sc);
	default:
		printf("%s: unknown statistics command version %u\n",
		    device_xname(sc->sc_dev), ver);
		break;
	}

	return 0;
}

void
iwx_add_task(struct iwx_softc *sc, struct taskq *taskq, struct task *task)
{
	int s = splnet();

	if (sc->sc_flags & IWX_FLAG_SHUTDOWN) {
		splx(s);
		return;
	}

	refcnt_take(&sc->task_refs);
	if (!task_add(taskq, task))
		refcnt_rele_wake(&sc->task_refs);
	splx(s);
}

void
iwx_del_task(struct iwx_softc *sc, struct taskq *taskq, struct task *task)
{
	if (task_del(taskq, task))
		refcnt_rele(&sc->task_refs);
}

int
iwx_initiate_scan(struct iwx_softc *sc, int bgscan)
{
	int err;
	uint8_t ver;

	ver = iwx_lookup_cmd_ver(sc, IWX_LONG_GROUP, IWX_SCAN_REQ_UMAC);
	DPRINTF(("%s: scan command version %u\n", device_xname(sc->sc_dev), ver));

	switch (ver) {
	case 17:
		err = iwx_umac_scan_v17(sc, bgscan);
		break;
	default:
		err = iwx_umac_scan_v14(sc, bgscan);
		break;
	}

	return err;
}

int
iwx_scan(struct iwx_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ifnet *ifp = IC2IFP(ic);
	int err;

	/*
	 * NetBSD net80211 only files beacons into the scan table while
	 * IEEE80211_F_SCAN is set; ieee80211_begin_scan() sets it and
	 * ieee80211_end_scan() clears it.  The firmware scan bypasses
	 * begin_scan(), so mark the scan here.
	 */
	ic->ic_flags |= IEEE80211_F_SCAN | IEEE80211_F_ASCAN;

	/*
	 * ieee80211_setupscan() forces ic_state to INIT before asking for
	 * SCAN.  If the firmware is already scanning, keep that scan instead
	 * of aborting it (an abort ends the scan with no results).
	 */
	if (sc->sc_flags & IWX_FLAG_SCANNING) {
		ic->ic_state = IEEE80211_S_SCAN;
		wakeup(&ic->ic_state);
		return 0;
	}
	ic->ic_scan.nt_scangen++;

	if (sc->sc_flags & IWX_FLAG_BGSCAN) {
		err = iwx_scan_abort(sc);
		if (err) {
			printf("%s: could not abort background scan\n",
			    device_xname(sc->sc_dev));
			ic->ic_flags &=
			    ~(IEEE80211_F_SCAN | IEEE80211_F_ASCAN);
			return err;
		}
	}

	err = iwx_initiate_scan(sc, 0);
	if (err) {
		printf("%s: could not initiate scan\n", device_xname(sc->sc_dev));
		ic->ic_flags &= ~(IEEE80211_F_SCAN | IEEE80211_F_ASCAN);
		return err;
	}

	/*
	 * The current mode might have been fixed during association.
	 * Ensure all channels get scanned.
	 */
	if (IFM_MODE(ic->ic_media.ifm_cur->ifm_media) == IFM_AUTO)
		ieee80211_setmode(ic, IEEE80211_MODE_AUTO);

	sc->sc_flags |= IWX_FLAG_SCANNING;
	if (ifp->if_flags & IFF_DEBUG)
		printf("%s: %s -> %s\n", ifp->if_xname,
		    ieee80211_state_name[ic->ic_state],
		    ieee80211_state_name[IEEE80211_S_SCAN]);
	if ((sc->sc_flags & IWX_FLAG_BGSCAN) == 0)
		if_link_state_change(ic->ic_ifp, LINK_STATE_DOWN);
	ic->ic_state = IEEE80211_S_SCAN;
	wakeup(&ic->ic_state); /* wake iwx_init() */

	return 0;
}

/*
 * A scan while associated.  A scan request through net80211 first leaves
 * the BSS.  Here the association stays: the firmware visits the other
 * channels between the beacons of the BSS.  No net80211 state changes:
 * the shared net80211 scan observer files foreign results and
 * iwx_endscan() reports the scan as finished.
 */
#define IWX_SCAN_ASSOC_TIMEOUT	30	/* seconds */

int
iwx_scan_assoc_start(struct iwx_softc *sc)
{
	int err;

	/*
	 * The command sleeps until the firmware answers, and the firmware
	 * may report results, and even the end of the scan, before that.
	 */
	sc->sc_flags |= IWX_FLAG_SCANNING | IWX_FLAG_BGSCAN;
	timeout_add_sec(&sc->sc_scan_assoc_to, IWX_SCAN_ASSOC_TIMEOUT);
	err = iwx_initiate_scan(sc, IWX_SCAN_ASSOCIATED);
	if (err) {
		sc->sc_flags &= ~(IWX_FLAG_SCANNING | IWX_FLAG_BGSCAN);
		timeout_del(&sc->sc_scan_assoc_to);
		printf("%s: could not start a scan while associated "
		    "(error %d)\n", device_xname(sc->sc_dev), err);
	}
	return err;
}

/* The firmware has not reported the end of a scan while associated. */
void
iwx_scan_assoc_timeout(void *arg)
{
	struct iwx_softc *sc = arg;

	/* The abort is a command that sleeps. */
	iwx_add_task(sc, sc->sc_systq, &sc->scan_assoc_task);
}

void
iwx_scan_assoc_task(void *arg)
{
	struct iwx_softc *sc = arg;
	struct ieee80211com *ic = &sc->sc_ic;
	int err, s = splnet();

	/*
	 * A pending timeout belongs to a later scan: the one this task was
	 * queued for has ended meanwhile.
	 */
	if ((sc->sc_flags & (IWX_FLAG_SHUTDOWN | IWX_FLAG_BGSCAN)) ==
	    IWX_FLAG_BGSCAN && !timeout_pending(&sc->sc_scan_assoc_to)) {
		printf("%s: the scan did not finish in %d seconds, "
		    "aborting it\n", device_xname(sc->sc_dev),
		    IWX_SCAN_ASSOC_TIMEOUT);
		err = iwx_umac_scan_abort(sc);
		if (err)
			printf("%s: could not abort the scan (error %d)\n",
			    device_xname(sc->sc_dev), err);
		if (sc->sc_flags & IWX_FLAG_SHUTDOWN) {
			/* iwx_stop() ran while the command slept. */
		} else if (ic->ic_state == IEEE80211_S_RUN ||
		    ic->ic_state == IEEE80211_S_SCAN) {
			/* Report what was found. */
			iwx_endscan(sc);
		} else
			sc->sc_flags &=
			    ~(IWX_FLAG_SCANNING | IWX_FLAG_BGSCAN);
	}
	refcnt_rele_wake(&sc->task_refs);
	splx(s);
}

/*
 * A scan request from user space.  Returns nonzero if it was handled
 * here, with the result in *errp: an associated station scans without
 * leaving its BSS.  Otherwise net80211 runs the scan as usual.
 */
int
iwx_scan_assoc_req(struct iwx_softc *sc, u_long cmd, void *data, int *errp)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211req *ireq = data;
	int what;

	if (ireq->i_type != IEEE80211_IOC_SCAN_REQ)
		return 0;
	what = iwx_ht_scan_request(ic->ic_opmode == IEEE80211_M_STA &&
	    ic->ic_state == IEEE80211_S_RUN &&
	    sc->ns_nstate == IEEE80211_S_RUN &&
	    (sc->sc_flags & IWX_FLAG_SHUTDOWN) == 0,
	    (sc->sc_flags & IWX_FLAG_SCANNING) != 0,
	    sc->sc_csa_valid || sc->sc_csa_wait);
	if (what == IWX_HT_SCANREQ_NET80211)
		return 0;

	/* The same privilege net80211 asks for. */
	*errp = kauth_authorize_network(kauth_cred_get(),
	    KAUTH_NETWORK_INTERFACE, KAUTH_REQ_NETWORK_INTERFACE_SETPRIV,
	    IC2IFP(ic), (void *)cmd, NULL);
	if (*errp != 0)
		return 1;
	if (what == IWX_HT_SCANREQ_BUSY)
		*errp = EBUSY;
	else if (what == IWX_HT_SCANREQ_START)
		*errp = iwx_scan_assoc_start(sc);
	return 1;
}
#if defined(IWX_HT) /* iwx_bgscan */

int
iwx_bgscan(struct ieee80211com *ic)
{
	struct iwx_softc *sc = IC2IFP(ic)->if_softc;
	int err;

	if (sc->sc_flags & IWX_FLAG_SCANNING)
		return 0;

	err = iwx_initiate_scan(sc, 1);
	if (err) {
		printf("%s: could not initiate scan\n", device_xname(sc->sc_dev));
		return err;
	}

	sc->sc_flags |= IWX_FLAG_BGSCAN;
	return 0;
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_bgscan_done */

void
iwx_bgscan_done(struct ieee80211com *ic,
    struct ieee80211_node_switch_bss_arg *arg, size_t arg_size)
{
	struct iwx_softc *sc = ic->ic_softc;

	iwx_free(sc->bgscan_unref_arg, M_DEVBUF, sc->bgscan_unref_arg_size);
	sc->bgscan_unref_arg = arg;
	sc->bgscan_unref_arg_size = arg_size;
	iwx_add_task(sc, sc->sc_systq, &sc->bgscan_done_task);
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_bgscan_done_task */

void
iwx_bgscan_done_task(void *arg)
{
	struct iwx_softc *sc = arg;
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_node *in = (void *)ic->ic_bss;
	struct ieee80211_node *ni = &in->in_ni;
	int tid, err = 0, s = splnet();

	if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) ||
	    (ic->ic_flags & IEEE80211_F_BGSCAN) == 0 ||
	    ic->ic_state != IEEE80211_S_RUN) {
		err = ENXIO;
		goto done;
	}

	err = iwx_flush_sta(sc, in);
	if (err)
		goto done;

	for (tid = 0; tid < IWX_MAX_TID_COUNT; tid++) {
		int qid = IWX_FIRST_AGG_TX_QUEUE + tid;

		if (sc->aggqid[tid] == 0)
			continue;

		err = iwx_disable_txq(sc, IWX_STATION_ID, qid, tid);
		if (err)
			goto done;
#if 0 /* disabled for now; we are going to DEAUTH soon anyway */
		IEEE80211_SEND_ACTION(ic, ni, IEEE80211_CATEG_BA,
		    IEEE80211_ACTION_DELBA,
		    IEEE80211_REASON_AUTH_LEAVE << 16 |
		    IEEE80211_FC1_DIR_TODS << 8 | tid);
#endif
		ieee80211_node_tx_ba_clear(ni, tid);
		sc->aggqid[tid] = 0;
	}

	/*
	 * Remove installed crypto keys while we still have access to them.
	 * Once iwx_newstate() is entered ic_bss will already contain
	 * information about our next AP.
	 */
	if (ic->ic_flags & IEEE80211_F_RSNON) {
		struct ieee80211_key *k;

		if (ic->ic_bss->ni_flags & IEEE80211_NODE_MFP)
			iwx_mfp_leave(sc);
	
		if (in->in_flags & IWX_NODE_FLAG_HAVE_PAIRWISE_KEY)
			(*ic->ic_delete_key)(ic, ni, &ni->ni_pairwise_key);

		if ((in->in_flags & IWX_NODE_FLAG_HAVE_GROUP_KEY) &&
		    (ic->ic_def_txkey == 1 || ic->ic_def_txkey == 2)) {
			k = &ic->ic_nw_keys[ic->ic_def_txkey];
			if ((k->k_flags & IEEE80211_KEY_GROUP) &&
			    k->k_cipher == IEEE80211_CIPHER_CCMP)
				(*ic->ic_delete_key)(ic, ni, k);
		}

		if ((in->in_flags & IWX_NODE_FLAG_HAVE_INTEGRITY_GROUP_KEY) &&
		    (ic->ic_igtk_kid == 4 || ic->ic_igtk_kid == 5)) {

			k = &ic->ic_nw_keys[ic->ic_igtk_kid];
			if (k->k_flags & IEEE80211_KEY_IGTK)
				(*ic->ic_delete_key)(ic, ni, k);
		}

		ni->ni_port_valid = 0;
		ni->ni_flags &= ~IEEE80211_NODE_TXRXPROT;
		ni->ni_flags &= ~IEEE80211_NODE_TXMGMTPROT;
		ni->ni_flags &= ~IEEE80211_NODE_RXMGMTPROT;
		ni->ni_rsn_supp_state = RSNA_SUPP_INITIALIZE;
	}

	/*
	 * Tx queues have been flushed and Tx agg has been stopped.
	 * Allow roaming to proceed.
	 */
	ni->ni_unref_arg = sc->bgscan_unref_arg;
	ni->ni_unref_arg_size = sc->bgscan_unref_arg_size;
	sc->bgscan_unref_arg = NULL;
	sc->bgscan_unref_arg_size = 0;
	if (ni->ni_flags & IEEE80211_NODE_MFP) {
		/* Deauth frame already sent. */
		ieee80211_node_switch_bss(ic, &in->in_ni);
	} else
		ieee80211_node_tx_stopped(ic, &in->in_ni);
done:
	if (err) {
		iwx_free(sc->bgscan_unref_arg, M_DEVBUF, sc->bgscan_unref_arg_size);
		sc->bgscan_unref_arg = NULL;
		sc->bgscan_unref_arg_size = 0;
		if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) == 0)
			task_add(sc->sc_initq, &sc->init_task);
	}
	refcnt_rele_wake(&sc->task_refs);
	splx(s);
}
#endif /* IWX_HT */

int
iwx_umac_scan_abort(struct iwx_softc *sc)
{
	struct iwx_umac_scan_abort cmd = { 0 };

	return iwx_send_cmd_pdu(sc,
	    IWX_WIDE_ID(IWX_LONG_GROUP, IWX_SCAN_ABORT_UMAC),
	    0, sizeof(cmd), &cmd);
}

int
iwx_scan_abort(struct iwx_softc *sc)
{
	int err;

	err = iwx_umac_scan_abort(sc);
	if (err == 0) {
		sc->sc_flags &= ~(IWX_FLAG_SCANNING | IWX_FLAG_BGSCAN);
		timeout_del(&sc->sc_scan_assoc_to);
	}
	return err;
}

int
iwx_enable_mgmt_queue(struct iwx_softc *sc)
{
	int err;

	sc->first_data_qid = IWX_DQA_CMD_QUEUE + 1;

	/*
	 * Non-QoS frames use the "MGMT" TID and queue.
	 * Other TIDs and data queues are reserved for QoS data frames.
	 */
	err = iwx_enable_txq(sc, IWX_STATION_ID, sc->first_data_qid,
	    IWX_MGMT_TID, IWX_TX_RING_COUNT);
	if (err) {
		printf("%s: could not enable Tx queue %d (error %d)\n",
		    device_xname(sc->sc_dev), sc->first_data_qid, err);
		return err;
	}

	return 0;
}

int
iwx_disable_mgmt_queue(struct iwx_softc *sc)
{
	int err, cmd_ver;

	/* Explicit removal is only required with old SCD_QUEUE_CFG command. */
	cmd_ver = iwx_lookup_cmd_ver(sc, IWX_DATA_PATH_GROUP,
	    IWX_SCD_QUEUE_CONFIG_CMD);
	if (cmd_ver == 0 || cmd_ver == IWX_FW_CMD_VER_UNKNOWN)
		return 0;

	sc->first_data_qid = IWX_DQA_CMD_QUEUE + 1;

	err = iwx_disable_txq(sc, IWX_STATION_ID, sc->first_data_qid,
	    IWX_MGMT_TID);
	if (err) {
		printf("%s: could not disable Tx queue %d (error %d)\n",
		    device_xname(sc->sc_dev), sc->first_data_qid, err);
		return err;
	}

	return 0;
}

int
iwx_rs_rval2idx(uint8_t rval)
{
	/* Firmware expects indices which match our 11g rate set. */
	const struct ieee80211_rateset *rs = &ieee80211_std_rateset_11g;
	int i;

	for (i = 0; i < rs->rs_nrates; i++) {
		if ((rs->rs_rates[i] & IEEE80211_RATE_VAL) == rval)
			return i;
	}

	return -1;
}
#if defined(IWX_HT) /* iwx_rs_ht_rates */

uint16_t
iwx_rs_ht_rates(struct iwx_softc *sc, struct ieee80211_node *ni, int rsidx)
{
	struct ieee80211com *ic = &sc->sc_ic;
	const struct ieee80211_ht_rateset *rs;
	uint16_t htrates = 0;
	int mcs;

	rs = &ieee80211_std_ratesets_11n[rsidx];
	for (mcs = rs->min_mcs; mcs <= rs->max_mcs; mcs++) {
		if (!isset(ni->ni_rxmcs, mcs) ||
		    !isset(ic->ic_sup_mcs, mcs))
			continue;
		htrates |= (1 << (mcs - rs->min_mcs));
	}

	return htrates;
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_rs_vht_rates */

uint16_t
iwx_rs_vht_rates(struct iwx_softc *sc, struct ieee80211_node *ni, int num_ss)
{
	uint16_t rx_mcs;
	int max_mcs = -1;

	rx_mcs = (ni->ni_vht_rxmcs & IEEE80211_VHT_MCS_FOR_SS_MASK(num_ss)) >>
	    IEEE80211_VHT_MCS_FOR_SS_SHIFT(num_ss);
	switch (rx_mcs) {
	case IEEE80211_VHT_MCS_SS_NOT_SUPP:
		break;
	case IEEE80211_VHT_MCS_0_7:
		max_mcs = 7;
		break;
	case IEEE80211_VHT_MCS_0_8:
		max_mcs = 8;
		break;
	case IEEE80211_VHT_MCS_0_9:
		/* Disable VHT MCS 9 for 20MHz-only stations. */
		if (!ieee80211_node_supports_ht_chan40(ni))
			max_mcs = 8;
		else
			max_mcs = 9;
		break;
	default:
		/* Should not happen; Values above cover the possible range. */
		panic("invalid VHT Rx MCS value %u", rx_mcs);
	}

	return ((1 << (max_mcs + 1)) - 1);
}
#endif /* IWX_HT */

/*
 * net80211 calls this whenever the WME parameters change and requires a
 * handler.  The EDCA values reach the firmware with the link update in
 * iwx_run(); a later change announced in beacons is not pushed until the
 * next association.
 */
int
iwx_wme_update(struct ieee80211com *ic)
{
	return 0;
}

/* What this station can offer on channel `c'. */
void
iwx_ht_local(struct iwx_softc *sc, struct ieee80211_channel *c,
    struct iwx_ht_local *loc)
{
	u_int chan = ieee80211_chan2ieee(&sc->sc_ic, c);
	uint32_t fl = chan <= IEEE80211_CHAN_MAX ? sc->sc_chflags[chan] : 0;

	memset(loc, 0, sizeof(*loc));
	loc->band5 = IEEE80211_IS_CHAN_5GHZ(c);
	loc->nss = iwx_mimo_enabled(sc) ? 2 : 1;
	iwx_ht_mode_offer(sc->sc_ht_mode, loc);
	loc->allow40 = (fl & IWX_NVM_CHANNEL_40MHZ) != 0;
	loc->allow80 = (fl & IWX_NVM_CHANNEL_80MHZ) != 0;
	/*
	 * The HE settings below exist for the MLD firmware API only.  As
	 * in Linux, HE is not offered when the NVM lacks it or the firmware
	 * forbids 11ax in the current country.
	 */
	loc->he = loc->he && sc->sc_use_mld_api &&
	    sc->sc_nvm.sku_cap_11ax_enable && !sc->sc_11ax_disabled;
	/*
	 * EHT on top of HE, unless the firmware forbids 11be in the
	 * current country.  As Linux, no NVM bit for it.  Only with the
	 * MAC and rate scaling command versions whose EHT fields are
	 * known here.
	 */
	loc->eht = loc->eht && loc->he && !sc->sc_11be_disabled &&
	    iwx_eht_cmds_known(sc);
	loc->allow160 = (fl & IWX_NVM_CHANNEL_160MHZ) != 0;
}

/*
 * Add HT/VHT capabilities to a (re)association request built by
 * net80211.  On any problem the original frame is sent unchanged, which
 * gives a legacy association.
 */
struct mbuf *
iwx_ht_tx_assoc(struct iwx_softc *sc, struct mbuf *m,
    struct ieee80211_node *ni)
{
	const size_t hdrlen = sizeof(struct ieee80211_frame);
	struct iwx_ht_local loc;
	struct mbuf *n;
	size_t len, fixed, newlen;
	uint8_t subtype;

	if (ni == NULL || ni->ni_chan == IEEE80211_CHAN_ANYC ||
	    (size_t)m->m_len < hdrlen)
		return m;
	subtype = mtod(m, struct ieee80211_frame *)->i_fc[0];
	if ((subtype & IEEE80211_FC0_TYPE_MASK) != IEEE80211_FC0_TYPE_MGT)
		return m;
	subtype &= IEEE80211_FC0_SUBTYPE_MASK;
	if (subtype == IEEE80211_FC0_SUBTYPE_ASSOC_REQ)
		fixed = 4;
	else if (subtype == IEEE80211_FC0_SUBTYPE_REASSOC_REQ)
		fixed = 10;
	else
		return m;
	/*
	 * The mode in force now holds for the whole association: what is
	 * offered here is what iwx_ht_setup_node() later configures.  A
	 * request that leaves below unchanged gets an answer without HT,
	 * and that gives legacy operation in any mode.
	 */
	sc->sc_ht_mode = atomic_load_relaxed(&iwx_ht_mode);
	if (sc->sc_ht_mode == IWX_HT_MODE_LEGACY)
		return m;
	len = m->m_pkthdr.len - hdrlen;
	if (len > IWX_HT_ASSOC_MAX)
		return m;

	m_copydata(m, hdrlen, len, sc->sc_ht_buf[0]);
	iwx_ht_local(sc, ni->ni_chan, &loc);
	newlen = iwx_ht_rewrite_assoc(sc->sc_ht_buf[0], len, fixed, &loc,
	    sc->sc_ht_buf[1], IWX_HT_ASSOC_MAX);
	if (newlen == 0)
		return m;
	iwx_ht_print_ies(sc, "association request", sc->sc_ht_buf[1] + fixed,
	    newlen - fixed);

	n = m_gethdr(M_DONTWAIT, MT_DATA);
	if (n == NULL)
		return m;
	if (hdrlen + newlen > MHLEN) {
		MCLGET(n, M_DONTWAIT);
		if ((n->m_flags & M_EXT) == 0) {
			m_freem(n);
			return m;
		}
	}
	/* Preserve native generation tags; keep the original on copy failure. */
	if (!m_tag_copy_chain(n, m)) {
		m_freem(n);
		return m;
	}
	m_copydata(m, 0, hdrlen, mtod(n, void *));
	memcpy(mtod(n, uint8_t *) + hdrlen, sc->sc_ht_buf[1], newlen);
	n->m_len = n->m_pkthdr.len = hdrlen + newlen;
	m_freem(m);
	return n;
}

/* Keep the HT/VHT elements of our AP's (re)association response. */
void
iwx_ht_rx_assoc(struct iwx_softc *sc, struct mbuf *m)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_frame *wh;
	const uint8_t *body;
	size_t len;
	uint8_t subtype;

	if ((size_t)m->m_len < sizeof(*wh) || m->m_len != m->m_pkthdr.len)
		return;
	wh = mtod(m, struct ieee80211_frame *);
	if ((wh->i_fc[0] & IEEE80211_FC0_TYPE_MASK) != IEEE80211_FC0_TYPE_MGT)
		return;
	subtype = wh->i_fc[0] & IEEE80211_FC0_SUBTYPE_MASK;
	if (subtype != IEEE80211_FC0_SUBTYPE_ASSOC_RESP &&
	    subtype != IEEE80211_FC0_SUBTYPE_REASSOC_RESP)
		return;
	if (!IEEE80211_ADDR_EQ(wh->i_addr2, ic->ic_bss->ni_bssid))
		return;
	body = (const uint8_t *)(wh + 1);
	len = m->m_len - sizeof(*wh);
	if (len >= 6)
		iwx_ht_print_ies(sc, "association response", body + 6, len - 6);
	if (len < 6 || iwx_ht_le16(body + 2) != 0)	/* status */
		return;
	if (iwx_ht_parse(body, len, 6, &sc->sc_bss_ht) != 0) {
		sc->sc_bss_ht_valid = 0;
		return;
	}
	IEEE80211_ADDR_COPY(sc->sc_bss_ht_bssid, wh->i_addr2);
	sc->sc_bss_ht_valid = 1;
}

/* With IFF_DEBUG, list the element IDs of a management frame body. */
void
iwx_ht_print_ies(struct iwx_softc *sc, const char *what, const uint8_t *ies,
    size_t len)
{
	size_t off;

	if ((IC2IFP(&sc->sc_ic)->if_flags & IFF_DEBUG) == 0)
		return;
	printf("%s: %s elements:", device_xname(sc->sc_dev), what);
	for (off = 0; off + 2 <= len && off + 2 + ies[off + 1] <= len;
	    off += 2 + ies[off + 1]) {
		if (ies[off] == IWX_HT_EID_VENDOR && ies[off + 1] >= 4)
			printf(" 221(%02x%02x%02x/%u)", ies[off + 2],
			    ies[off + 3], ies[off + 4], ies[off + 5]);
		else
			printf(" %u", ies[off]);
	}
	printf("\n");
}

/*
 * Block Ack action frames from our AP.  ADDBA requests are accepted
 * through sc_ba_task when HT is in use and the firmware allocates BAIDs;
 * otherwise they are declined, because net80211 discards action frames
 * and an AP may drop an HT station that never answers.
 */
void
iwx_ht_rx_action(struct iwx_softc *sc, struct mbuf *m)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ifnet *ifp = IC2IFP(ic);
	struct ieee80211_node *ni = ic->ic_bss;
	struct iwx_node *in = (void *)ni;
	struct ieee80211_frame *wh;
	struct iwx_ht_addba a;
	const uint8_t *body;
	uint8_t resp[16];
	size_t len, rlen;
	int tid, initiator;

	/* ns_nstate changes as soon as a new state is requested. */
	if (ic->ic_state != IEEE80211_S_RUN ||
	    sc->ns_nstate != IEEE80211_S_RUN ||
	    (size_t)m->m_len < sizeof(*wh) + 2 || m->m_len != m->m_pkthdr.len)
		return;
	wh = mtod(m, struct ieee80211_frame *);
	if ((wh->i_fc[0] & (IEEE80211_FC0_TYPE_MASK |
	    IEEE80211_FC0_SUBTYPE_MASK)) !=
	    (IEEE80211_FC0_TYPE_MGT | IWX_HT_FC0_SUBTYPE_ACTION))
		return;
	if (!IEEE80211_ADDR_EQ(wh->i_addr2, ni->ni_bssid) ||
	    (wh->i_fc[1] & IEEE80211_FC1_WEP))
		return;
	body = (const uint8_t *)(wh + 1);
	len = m->m_len - sizeof(*wh);
	if (ifp->if_flags & IFF_DEBUG)
		printf("%s: action frame category %u action %u\n",
		    device_xname(sc->sc_dev), body[0], body[1]);

	sc->sc_ba_sae_serial = ieee80211_sae_serial(ic);
	if (iwx_ht_delba_parse(body, len, &tid, &initiator) == 0) {
		if (initiator && tid < 8) {
			sc->sc_ba_stop |= 1 << tid;
			sc->sc_ba_start &= ~(1 << tid);
			iwx_add_task(sc, sc->sc_systq, &sc->sc_ba_task);
		}
		return;
	}
	if (iwx_ht_addba_parse(body, len, &a) != 0)
		return;
	if (ifp->if_flags & IFF_DEBUG)
		printf("%s: ADDBA request TID %u token %u ssn %u buf %u "
		    "timeout %u amsdu %u\n", device_xname(sc->sc_dev), a.tid,
		    a.token, a.ssn, a.bufsize, a.timeout, a.amsdu);
	if (in->in_ht && a.immediate && a.tid < 8 &&
	    isset(sc->sc_enabled_capa, IWX_UCODE_TLV_CAPA_BAID_ML_SUPPORT)) {
		sc->sc_ba_req[a.tid] = a;
		sc->sc_ba_start |= 1 << a.tid;
		iwx_add_task(sc, sc->sc_systq, &sc->sc_ba_task);
		return;
	}
	rlen = iwx_ht_addba_decline(body, len, resp);
	if (rlen != 0) {
		iwx_ht_send_action(sc, resp, rlen);
		if (ifp->if_flags & IFF_DEBUG)
			printf("%s: declined ADDBA request for TID %u\n",
			    device_xname(sc->sc_dev), a.tid);
	}
}

/* Send an action frame body to our AP. */
void
iwx_ht_send_action(struct iwx_softc *sc, const uint8_t *body, size_t len)
{
	struct ieee80211com *ic = &sc->sc_ic;

	if (ieee80211_send_action(ic, ic->ic_bss, body, len) != 0)
		if_statinc(IC2IFP(ic), if_oerrors);
}

/* Reorder callbacks: hand a frame to net80211, or drop it. */
void
iwx_ba_release(void *ctx, void *pkt)
{
	struct iwx_softc *sc = ctx;
	struct iwx_ba_frame *f = pkt;
	struct mbuf *m = f->m;

	f->m = NULL;
	iwx_rx_frame(sc, m, f->chanidx, f->status, f->shortpre,
	    f->rate_n_flags, f->tstamp, &f->rxi);
}

void
iwx_ba_drop(void *ctx, void *pkt)
{
	struct iwx_ba_frame *f = pkt;

	m_freem(f->m);
	f->m = NULL;
}

/*
 * Feed a received MPDU through its BA session.  Returns 1 if the frame
 * was taken (released, stored or dropped), 0 if it is not part of one.
 */
int
iwx_ba_rx_input(struct iwx_softc *sc, struct mbuf *m,
    struct iwx_rx_mpdu_desc *desc, int chanidx, uint32_t status,
    int shortpre, uint32_t rate_n_flags, uint32_t tstamp,
    struct ieee80211_rxinfo *rxi)
{
	struct ieee80211_frame *wh = mtod(m, struct ieee80211_frame *);
	uint32_t rd = le32toh(desc->reorder_data);
	struct iwx_ba_frame tmp, *f;
	struct iwx_ba_rx *b;
	uint16_t sn, nssn;
	int baid, tid, flags = 0;

	if (sc->sc_ba_sessions == 0 ||
	    (wh->i_fc[0] & (IEEE80211_FC0_TYPE_MASK | 0x80 | 0x40)) !=
	    (IEEE80211_FC0_TYPE_DATA | 0x80) ||	/* QoS data, not null */
	    IEEE80211_IS_MULTICAST(wh->i_addr1) ||
	    (size_t)m->m_len < sizeof(struct ieee80211_qosframe) ||
	    (wh->i_fc[1] & IEEE80211_FC1_DIR_MASK) == IEEE80211_FC1_DIR_DSTODS)
		return 0;
	baid = (rd & IWX_RX_MPDU_REORDER_BAID_MASK) >>
	    IWX_RX_MPDU_REORDER_BAID_SHIFT;
	if (baid >= IWX_MAX_BAID)
		return 0;
	sc->sc_dbg_ba_baid++;
	b = &sc->sc_ba[baid];
	tid = ((struct ieee80211_qosframe *)wh)->i_qos[0] & 0xf;
	if (!b->active || b->tid != tid)
		return 0;
	/* Our ADDBA response clears A-MSDU support (parameter bit zero).
	 * An aggregate must not bypass the negotiated BA receive window. */
	if (desc->mac_flags2 & IWX_RX_MPDU_MFLG2_AMSDU) {
		m_freem(m);
		return 1;
	}
	sc->sc_dbg_ba_rx++;

	nssn = rd & IWX_RX_MPDU_REORDER_NSSN_MASK;
	sn = (rd & IWX_RX_MPDU_REORDER_SN_MASK) >> IWX_RX_MPDU_REORDER_SN_SHIFT;
	if (rd & IWX_RX_MPDU_REORDER_BA_OLD_SN)
		flags |= IWX_HT_RO_OLD_SN;
	if (desc->status & htole32(IWX_RX_MPDU_RES_STATUS_DUPLICATE))
		flags |= IWX_HT_RO_DUP;

	/*
	 * An occupied slot means this copy will be dropped, so its
	 * metadata may live on the stack; otherwise it goes in the slot.
	 */
	f = &b->f[sn % b->ro.buf_size];
	if (f->m != NULL)
		f = &tmp;
	f->m = m;
	f->chanidx = chanidx;
	f->status = status;
	f->shortpre = shortpre;
	f->rate_n_flags = rate_n_flags;
	f->tstamp = tstamp;
	f->rxi = *rxi;
	iwx_ht_reorder_rx(&b->ro, sn, nssn, flags, f, iwx_ba_release,
	    iwx_ba_drop, sc);
	return 1;
}

/* FRAME_RELEASE / BAR_FRAME_RELEASE: the firmware moved the window. */
void
iwx_ba_frame_release(struct iwx_softc *sc, int baid, uint16_t nssn)
{
	if (baid < 0 || baid >= IWX_MAX_BAID || !sc->sc_ba[baid].active)
		return;
	sc->sc_dbg_ba_rel++;
	iwx_ht_reorder_release(&sc->sc_ba[baid].ro, nssn, iwx_ba_release, sc);
}

/*
 * End the session for `tid' (all TIDs if tid < 0).  With `cmd' the
 * firmware BAID is removed too; stored frames are delivered in order.
 */
void
iwx_ba_stop(struct iwx_softc *sc, int tid, int cmd)
{
	struct iwx_rx_baid_cfg_cmd c;
	uint32_t st;
	int i;

	for (i = 0; i < IWX_MAX_BAID; i++) {
		struct iwx_ba_rx *b = &sc->sc_ba[i];

		if (!b->active || (tid >= 0 && b->tid != tid))
			continue;
		iwx_ht_reorder_flush(&b->ro, iwx_ba_release, sc);
		b->active = 0;
		sc->sc_ba_sessions--;
		if (!cmd)
			continue;
		memset(&c, 0, sizeof(c));
		c.action = htole32(IWX_RX_BAID_ACTION_REMOVE);
		if (iwx_lookup_cmd_ver(sc, IWX_DATA_PATH_GROUP,
		    IWX_RX_BAID_ALLOCATION_CONFIG_CMD) == 1) {
			c.remove_v1.baid = htole32(i);
		} else {
			c.remove.sta_id_mask = htole32(1 << IWX_STATION_ID);
			c.remove.tid = htole32(b->tid);
		}
		st = 0;
		if (iwx_send_cmd_pdu_status(sc, IWX_WIDE_ID(IWX_DATA_PATH_GROUP,
		    IWX_RX_BAID_ALLOCATION_CONFIG_CMD), sizeof(c), &c, &st))
			printf("%s: could not remove BAID %d\n",
			    device_xname(sc->sc_dev), i);
	}
}

/* Forget all sessions without firmware commands (device stop, new BSS). */
void
iwx_ba_reset(struct iwx_softc *sc, int deliver)
{
	int i, j;

	for (i = 0; i < IWX_MAX_BAID; i++) {
		struct iwx_ba_rx *b = &sc->sc_ba[i];

		if (b->active && deliver)
			iwx_ht_reorder_flush(&b->ro, iwx_ba_release, sc);
		for (j = 0; j < IWX_HT_RO_MAX; j++) {
			m_freem(b->f[j].m);
			b->f[j].m = NULL;
		}
		b->active = 0;
	}
	sc->sc_ba_sessions = 0;
	sc->sc_ba_start = sc->sc_ba_stop = 0;
}

/* Answer pending ADDBA requests and apply DELBAs. */
void
iwx_ba_task(void *arg)
{
	struct iwx_softc *sc = arg;
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_rx_baid_cfg_cmd c;
	uint8_t resp[16];
	uint32_t baid;
	uint64_t serial = sc->sc_ba_sae_serial;
	int tid, s = splnet();

	/*
	 * Once another state is requested the association is going away,
	 * while ic_state is still RUN until the state task has taken it
	 * down.  iwx_run_stop() waits for sc_agg_busy, so claim it before
	 * looking at the state.
	 */
	sc->sc_agg_busy = 1;
	if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) ||
	    ic->ic_state != IEEE80211_S_RUN ||
	    sc->ns_nstate != IEEE80211_S_RUN ||
	    serial != ieee80211_sae_serial(ic)) {
		sc->sc_ba_start = sc->sc_ba_stop = 0;
		sc->sc_agg_busy = 0;
		wakeup(&sc->sc_agg_busy);
		refcnt_rele_wake(&sc->task_refs);
		splx(s);
		return;
	}

	for (tid = 0; tid < 8; tid++) {
		if (sc->ns_nstate != IEEE80211_S_RUN)
			break;
		if (sc->sc_ba_stop & (1 << tid)) {
			sc->sc_ba_stop &= ~(1 << tid);
			iwx_ba_stop(sc, tid, 1);
		}
	}
	for (tid = 0; tid < 8; tid++) {
		struct iwx_ht_addba request = sc->sc_ba_req[tid];
		const struct iwx_ht_addba *a = &request;
		uint16_t size;

		if (sc->ns_nstate != IEEE80211_S_RUN)
			break;
		if ((sc->sc_ba_start & (1 << tid)) == 0)
			continue;
		sc->sc_ba_start &= ~(1 << tid);
		iwx_ba_stop(sc, tid, 1);	/* a repeated ADDBA restarts */
		if (serial != ieee80211_sae_serial(ic) ||
		    sc->ns_nstate != IEEE80211_S_RUN)
			break;

		size = (a->bufsize == 0 || a->bufsize > IWX_HT_RO_MAX) ?
		    IWX_HT_RO_MAX : a->bufsize;
		memset(&c, 0, sizeof(c));
		c.action = htole32(IWX_RX_BAID_ACTION_ADD);
		c.alloc.sta_id_mask = htole32(1 << IWX_STATION_ID);
		c.alloc.tid = tid;
		c.alloc.ssn = htole16(a->ssn);
		c.alloc.win_size = htole16(size);
		baid = IWX_MAX_BAID;
		int error = iwx_send_cmd_pdu_status(sc,
		    IWX_WIDE_ID(IWX_DATA_PATH_GROUP,
		    IWX_RX_BAID_ALLOCATION_CONFIG_CMD), sizeof(c), &c, &baid);
		if (serial != ieee80211_sae_serial(ic)) {
			/* A sleeping command may have allocated a now-stale BAID. */
			task_add(sc->sc_initq, &sc->init_task);
			break;
		}
		if (sc->ns_nstate != IEEE80211_S_RUN) {
			/*
			 * The association is going away.  Keep the session
			 * on record for the teardown to remove and answer
			 * nothing.
			 */
			if (!error && baid < IWX_MAX_BAID &&
			    !sc->sc_ba[baid].active) {
				sc->sc_ba[baid].tid = tid;
				iwx_ht_reorder_init(&sc->sc_ba[baid].ro,
				    a->ssn, size);
				sc->sc_ba[baid].active = 1;
				sc->sc_ba_sessions++;
			} else if (!error)
				printf("%s: RX Block Ack for TID %d left "
				    "in the firmware (BAID %u)\n",
				    device_xname(sc->sc_dev), tid, baid);
			break;
		}
		if (error ||
		    baid >= IWX_MAX_BAID || sc->sc_ba[baid].active) {
			uint8_t req[9] = { 3, 0, a->token };

			printf("%s: could not start RX Block Ack for TID %d\n",
			    device_xname(sc->sc_dev), tid);
			iwx_ht_put16(req + 3, (uint16_t)((a->bufsize << 6) |
			    (tid << 2) | 0x2));
			iwx_ht_send_action(sc, resp,
			    iwx_ht_addba_decline(req, sizeof(req), resp));
			continue;
		}
		sc->sc_ba[baid].tid = tid;
		iwx_ht_reorder_init(&sc->sc_ba[baid].ro, a->ssn, size);
		sc->sc_ba[baid].active = 1;
		sc->sc_ba_sessions++;
		iwx_ht_send_action(sc, resp,
		    iwx_ht_addba_accept(a, IWX_HT_RO_MAX, resp));
		printf("%s: RX Block Ack TID %d, window %u\n",
		    device_xname(sc->sc_dev), tid, size);
	}

	sc->sc_agg_busy = 0;
	wakeup(&sc->sc_agg_busy);
	refcnt_rele_wake(&sc->task_refs);
	splx(s);
}

/* Decode a rate_n_flags (version 2) value for diagnostics. */
void
iwx_dbg_rate(struct iwx_softc *sc, uint32_t r, char *buf, size_t len)
{
	static const char *const mod[8] = { "CCK", "OFDM", "HT", "VHT",
	    "HE", "EHT", "?6", "?7" };
	unsigned m = (r >> 8) & 7;

	if (sc->sc_rate_n_flags_version < 2) {
		snprintf(buf, len, "0x%08x (v1)", r);
		return;
	}
	if (m <= 1)
		snprintf(buf, len, "%s idx %u (0x%08x)", mod[m], r & 7, r);
	else
		snprintf(buf, len, "%s MCS %u NSS %u %u MHz (0x%08x)", mod[m],
		    r & (m == 2 ? 7 : 15), ((r >> 4) & 1) + 1,
		    20U << ((r >> 11) & 7), r);
}

/* With IFF_DEBUG, print link counters every 5 seconds and reset them. */
void
iwx_dbg_report(struct iwx_softc *sc)
{
	struct ifnet *ifp = IC2IFP(&sc->sc_ic);
	char txr[48], rxr[48];
	unsigned i, n;

	if ((ifp->if_flags & IFF_DEBUG) == 0 ||
	    time_uptime - sc->sc_dbg_last < 5)
		return;
	sc->sc_dbg_last = time_uptime;
	iwx_dbg_rate(sc, sc->sc_dbg_tx_rate, txr, sizeof(txr));
	iwx_dbg_rate(sc, sc->sc_dbg_rx_rate, rxr, sizeof(rxr));
	printf("%s: tx ok %u fail %u retries %u rate %s\n",
	    device_xname(sc->sc_dev), sc->sc_dbg_tx_ok, sc->sc_dbg_tx_fail,
	    sc->sc_dbg_tx_retries, txr);
	printf("%s: ba baid %u session %u release %u sessions %d\n",
	    device_xname(sc->sc_dev), sc->sc_dbg_ba_baid, sc->sc_dbg_ba_rx,
	    sc->sc_dbg_ba_rel, sc->sc_ba_sessions);
	sc->sc_dbg_ba_baid = sc->sc_dbg_ba_rx = sc->sc_dbg_ba_rel = 0;
	printf("%s: rx %u (cck %u ofdm %u ht %u vht %u he %u eht %u) "
	    "last %s\n", device_xname(sc->sc_dev), sc->sc_dbg_rx_frames,
	    sc->sc_dbg_rx_mod[0], sc->sc_dbg_rx_mod[1], sc->sc_dbg_rx_mod[2],
	    sc->sc_dbg_rx_mod[3], sc->sc_dbg_rx_mod[4], sc->sc_dbg_rx_mod[5],
	    rxr);
	n = MIN(sc->sc_dbg_tx_nstatus, nitems(sc->sc_dbg_tx_status));
	if (n > 0) {
		printf("%s: tx failure status:", device_xname(sc->sc_dev));
		for (i = 0; i < n; i++)
			printf(" 0x%04x", sc->sc_dbg_tx_status[i]);
		printf("\n");
	}
	sc->sc_dbg_tx_ok = sc->sc_dbg_tx_fail = sc->sc_dbg_tx_retries = 0;
	sc->sc_dbg_tx_nstatus = 0;
	sc->sc_dbg_rx_frames = 0;
	memset(sc->sc_dbg_rx_mod, 0, sizeof(sc->sc_dbg_rx_mod));
}

/* Enable the TX queues requested by iwx_tx(). */
void
iwx_txq_task(void *arg)
{
	struct iwx_softc *sc = arg;
	struct ieee80211com *ic = &sc->sc_ic;
	int tid, qid, err, s = splnet();

	/* As in iwx_ba_task(): not while the association is going away. */
	sc->sc_agg_busy = 1;
	for (tid = 0; tid < IWX_MAX_TID_COUNT; tid++) {
		if ((sc->sc_txq_want & (1 << tid)) == 0)
			continue;
		if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) ||
		    ic->ic_state != IEEE80211_S_RUN ||
		    sc->ns_nstate != IEEE80211_S_RUN || sc->aggqid[tid] != 0 ||
		    !iwx_agg_tx_allowed(sc)) {
			sc->sc_txq_want &= ~(1 << tid);
			continue;
		}
		/* The firmware hands out the next unused queue. */
		qid = fls32(sc->qenablemsk);
		if (qid < IWX_FIRST_AGG_TX_QUEUE || qid > IWX_LAST_AGG_TX_QUEUE)
			continue;	/* bit stays set: no retry storm */
		if (!iwx_nic_lock(sc))
			break;
		err = iwx_enable_txq(sc, IWX_STATION_ID, qid, tid,
		    IWX_TX_RING_COUNT);
		iwx_nic_unlock(sc);
		if (err) {
			printf("%s: could not enable TX queue %d for TID %d "
			    "(error %d)\n", device_xname(sc->sc_dev), qid, tid,
			    err);
			continue;	/* bit stays set: no retry storm */
		}
		sc->aggqid[tid] = qid;
		sc->sc_txq_want &= ~(1 << tid);
		printf("%s: TX queue %d for TID %d (firmware aggregation)\n",
		    device_xname(sc->sc_dev), qid, tid);
	}

	sc->sc_agg_busy = 0;
	wakeup(&sc->sc_agg_busy);
	refcnt_rele_wake(&sc->task_refs);
	splx(s);
}

/* BA_NOTIF: the AP acknowledged an A-MPDU; free TFDs up to the index. */
void
iwx_rx_ba_notif(struct iwx_softc *sc, struct iwx_rx_packet *pkt)
{
	struct iwx_compressed_ba_notif *ba = (void *)pkt->data;
	size_t len = iwx_rx_packet_payload_len(pkt);
	uint16_t i, tfd_cnt;

	if (len < sizeof(*ba))
		return;
	tfd_cnt = le16toh(ba->tfd_cnt);
	if (len < sizeof(*ba) + tfd_cnt * sizeof(ba->tfd[0]))
		return;
	for (i = 0; i < tfd_cnt; i++) {
		int qid = le16toh(ba->tfd[i].q_num);
		struct iwx_tx_ring *ring;

		/* Any data queue: the default one carries data frames too. */
		if (qid <= IWX_DQA_CMD_QUEUE || qid > IWX_LAST_AGG_TX_QUEUE ||
		    (sc->qenablemsk & (1 << qid)) == 0)
			continue;
		ring = &sc->txq[qid];
		iwx_txq_advance(sc, ring, le16toh(ba->tfd[i].tfd_index));
		iwx_clear_oactive(sc, ring);
	}
}

/*
 * Remember a channel switch announced by our AP.  The firmware reports the
 * moment of the switch (IWX_CHANNEL_SWITCH_START_NOTIF) but not where the
 * AP goes; that is only in the AP's beacons and action frames.
 */
void
iwx_csa_rx(struct iwx_softc *sc, struct mbuf *m)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_frame *wh;
	struct iwx_ht_csa csa;
	const uint8_t *body;
	size_t len;
	uint8_t subtype;
	int r;

	if (ic->ic_opmode != IEEE80211_M_STA ||
	    ic->ic_state != IEEE80211_S_RUN ||
	    (size_t)m->m_len < sizeof(*wh) || m->m_len != m->m_pkthdr.len)
		return;
	wh = mtod(m, struct ieee80211_frame *);
	if ((wh->i_fc[0] & IEEE80211_FC0_TYPE_MASK) != IEEE80211_FC0_TYPE_MGT ||
	    !IEEE80211_ADDR_EQ(wh->i_addr2, ic->ic_bss->ni_bssid) ||
	    !IEEE80211_ADDR_EQ(wh->i_addr3, ic->ic_bss->ni_bssid))
		return;
	body = (const uint8_t *)(wh + 1);
	len = m->m_len - sizeof(*wh);
	subtype = wh->i_fc[0] & IEEE80211_FC0_SUBTYPE_MASK;
	switch (subtype) {
	case IEEE80211_FC0_SUBTYPE_BEACON:
		if (len < 12)	/* timestamp, interval, capabilities */
			return;
		r = iwx_ht_csa_parse(body + 12, len - 12, &csa);
		break;
	case IWX_HT_FC0_SUBTYPE_ACTION:
		r = iwx_ht_csa_action(body, len, &csa);
		if (r == 0)
			return;		/* some other action frame */
		break;
	default:
		return;
	}
	/*
	 * The first beacon heard on the new channel confirms a switch that
	 * was followed.  iwx_rx_frame() has set ni_chan to the channel this
	 * frame arrived on, so a late beacon from the old channel does not.
	 */
	if (sc->sc_csa_wait && subtype == IEEE80211_FC0_SUBTYPE_BEACON &&
	    ic->ic_bss->ni_chan == ic->ic_curchan) {
		sc->sc_csa_wait = 0;
		timeout_del(&sc->sc_csa_to);
	}
	if (r < 0)
		return;
	if (r == 0) {
		/* A beacon without it: the switch is over or withdrawn. */
		sc->sc_csa_valid = 0;
		return;
	}
	if ((IC2IFP(ic)->if_flags & IFF_DEBUG) &&
	    (!sc->sc_csa_valid || sc->sc_csa.chan != csa.chan))
		printf("%s: AP announces a switch to channel %u in %u "
		    "beacons (mode %u, offset %s, width %s)\n",
		    device_xname(sc->sc_dev), csa.chan, csa.count, csa.mode,
		    csa.have_sco ? (csa.sco == IWX_HT_SCO_ABOVE ? "above" :
		    csa.sco == IWX_HT_SCO_BELOW ? "below" : "none") : "unset",
		    !csa.have_wbcs ? "unset" : csa.width == 0 ? "40 MHz" :
		    "80 MHz or more");
	sc->sc_csa = csa;
	sc->sc_csa_valid = 1;
}

int
iwx_mld_link_modify(struct iwx_softc *sc, struct iwx_node *in, int changes,
    int active)
{
	struct iwx_link_config_cmd link_cmd;

	memset(&link_cmd, 0, sizeof(link_cmd));
	iwx_mld_modify_link_fill(sc, in, &link_cmd, changes, active);
	return iwx_send_cmd_pdu(sc,
	    IWX_WIDE_ID(IWX_MAC_CONF_GROUP, IWX_LINK_CONFIG_CMD),
	    0, sizeof(link_cmd), &link_cmd);
}

/*
 * Move the link of our AP to channel `c'.  This is the order in which
 * Linux iwlmld swaps the channel context under a link: the link goes
 * inactive, the PHY context is replaced, then the link gets its rates and
 * its rate scaling again and goes active.  The station and its keys are
 * not touched.  in->in_htc already describes the new channel.
 */
int
iwx_csa_switch(struct iwx_softc *sc, struct iwx_node *in,
    struct ieee80211_channel *c, uint8_t chains, uint8_t sco,
    uint8_t vht_chan_width)
{
	struct iwx_phy_ctxt *phyctxt = in->in_phyctxt;
	int err = 0, step;

	for (step = 0; step < 7 && err == 0; step++) {
		/*
		 * Every command sleeps; the association may end meanwhile.
		 * ns_nstate changes as soon as a new state is requested.
		 */
		if (sc->sc_ic.ic_state != IEEE80211_S_RUN ||
		    sc->ns_nstate != IEEE80211_S_RUN ||
		    (sc->sc_flags & IWX_FLAG_SHUTDOWN))
			return ENXIO;
		switch (step) {
		case 0:
			err = iwx_mld_link_modify(sc, in,
			    IWX_LINK_CONTEXT_MODIFY_ACTIVE, 0);
			break;
		case 1:
			err = iwx_phy_ctxt_cmd(sc, phyctxt, chains, chains,
			    IWX_FW_CTXT_ACTION_REMOVE, 0, sco, vht_chan_width);
			break;
		case 2:
			phyctxt->channel = c;
			err = iwx_phy_ctxt_cmd(sc, phyctxt, chains, chains,
			    IWX_FW_CTXT_ACTION_ADD, 0, sco, vht_chan_width);
			if (err == 0) {
				phyctxt->sco = sco;
				phyctxt->vht_chan_width = vht_chan_width;
			}
			break;
		case 3:
			if (iwx_lookup_cmd_ver(sc, IWX_DATA_PATH_GROUP,
			    IWX_RLC_CONFIG_CMD) == 2)
				err = iwx_phy_send_rlc(sc, phyctxt, chains,
				    chains);
			break;
		case 4:
			err = iwx_mld_link_modify(sc, in,
			    IWX_LINK_CONTEXT_MODIFY_RATES_INFO, 0);
			break;
		case 5:
			err = iwx_rs_init(sc, in);
			break;
		case 6:
			err = iwx_mld_link_modify(sc, in,
			    IWX_LINK_CONTEXT_MODIFY_ACTIVE, 1);
			break;
		}
	}
	return err;
}

/* Forget the announcement and stop waiting for the AP on a new channel. */
void
iwx_csa_clear(struct iwx_softc *sc)
{
	sc->sc_csa_valid = 0;
	sc->sc_csa_wait = 0;
	timeout_del(&sc->sc_csa_to);
}

/*
 * A followed switch was not confirmed by a beacon: the AP is not where it
 * said it would be.  Restart the interface, which scans for it.
 */
void
iwx_csa_timeout(void *arg)
{
	struct iwx_softc *sc = arg;
	int s = splnet();

	if (sc->sc_csa_wait && sc->sc_ic.ic_state == IEEE80211_S_RUN &&
	    (sc->sc_flags & IWX_FLAG_SHUTDOWN) == 0) {
		sc->sc_csa_wait = 0;
		printf("%s: no beacon from the AP on the new channel, "
		    "restarting\n", device_xname(sc->sc_dev));
		task_add(sc->sc_initq, &sc->init_task);
	}
	splx(s);
}

/*
 * The firmware says that our AP is switching channels now.  Follow it
 * when the announcement was seen and the association fits the new
 * channel unchanged: the station, its keys and its queues stay.
 * Otherwise restart the interface, which scans for the AP and associates
 * again.
 */
void
iwx_csa_task(void *arg)
{
	struct iwx_softc *sc = arg;
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_node *in = (void *)ic->ic_bss;
	struct ieee80211_channel *c;
	struct iwx_ht_csa csa;
	struct iwx_ht_peer peer;
	struct iwx_ht_local loc;
	struct iwx_ht_chan htc;
	const char *why;
	uint8_t chains, sco, vht_chan_width;
	u_int chan;
	int err, s = splnet();

	if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) ||
	    ic->ic_opmode != IEEE80211_M_STA ||
	    ic->ic_state != IEEE80211_S_RUN ||
	    sc->ns_nstate != IEEE80211_S_RUN || in->in_phyctxt == NULL) {
		refcnt_rele_wake(&sc->task_refs);
		splx(s);
		return;
	}

	csa = sc->sc_csa;
	chan = csa.chan;
	why = "no announcement seen";
	if (!sc->sc_csa_valid) {
		/* A repeated notification for the switch just followed. */
		if (sc->sc_csa_wait) {
			refcnt_rele_wake(&sc->task_refs);
			splx(s);
			return;
		}
		goto restart;
	}
	sc->sc_csa_valid = 0;

	why = "a scan is in progress";
	if (sc->sc_flags & IWX_FLAG_SCANNING)
		goto restart;

	why = "this firmware API is not supported";
	if (!sc->sc_use_mld_api)
		goto restart;

	why = "the channel is not available";
	if (iwx_ht_csa_6ghz(&csa) || chan > IEEE80211_CHAN_MAX ||
	    (sc->sc_chflags[chan] & IWX_NVM_CHANNEL_VALID) == 0 ||
	    ic->ic_channels[chan].ic_flags == 0 ||
	    isclr(ic->ic_chan_active, chan))
		goto restart;
	c = &ic->ic_channels[chan];

	why = "the band or the width changes";
	iwx_ht_local(sc, c, &loc);
	memset(&peer, 0, sizeof(peer));
	if (in->in_ht)
		iwx_ht_csa_peer(&sc->sc_bss_ht, &csa, &peer);
	if (!iwx_ht_csa_follow(&peer, &loc,
	    IEEE80211_IS_CHAN_5GHZ(in->in_ni.ni_chan), &in->in_htc,
	    (int)chan, &htc))
		goto restart;

	in->in_ni.ni_chan = c;
	ic->ic_curchan = c;
	if (in->in_ht) {
		sc->sc_bss_ht = peer;
		in->in_htc = htc;
		iwx_ht_tlc(&sc->sc_bss_ht, &loc, &in->in_htc, &in->in_htt);
	}
	chains = iwx_mimo_enabled(sc) ? 2 : 1;
	sco = in->in_ht ? in->in_htc.sco : IEEE80211_HTOP0_SCO_SCN;
	vht_chan_width = (in->in_ht && in->in_htc.vht80) ?
	    IEEE80211_VHTOP0_CHAN_WIDTH_80 : IEEE80211_VHTOP0_CHAN_WIDTH_HT;
	err = iwx_csa_switch(sc, in, c, chains, sco, vht_chan_width);
	why = err == ENXIO ? "the association ended meanwhile" :
	    "the firmware refused the new channel";
	if (err)
		goto restart;

	/* The AP must now be heard there; iwx_csa_rx() confirms it. */
	if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) == 0) {
		sc->sc_csa_wait = 1;
		timeout_add_msec(&sc->sc_csa_to,
		    MAX(10 * (u_int)in->in_ni.ni_intval, 2000));
	}
	printf("%s: followed the AP to channel %u\n",
	    device_xname(sc->sc_dev), chan);
	refcnt_rele_wake(&sc->task_refs);
	splx(s);
	return;

restart:
	iwx_csa_clear(sc);
	printf("%s: channel switch not followed (%s), restarting\n",
	    device_xname(sc->sc_dev), why);
	if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) == 0)
		task_add(sc->sc_initq, &sc->init_task);
	refcnt_rele_wake(&sc->task_refs);
	splx(s);
}

/* Decide HT/VHT for the BSS node once the association succeeded. */
void
iwx_ht_setup_node(struct iwx_softc *sc, struct iwx_node *in)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_node *ni = &in->in_ni;
	struct iwx_ht_local loc;

	in->in_ht = 0;
	memset(&in->in_htc, 0, sizeof(in->in_htc));
	memset(&in->in_htt, 0, sizeof(in->in_htt));
	if (sc->sc_ht_mode == IWX_HT_MODE_LEGACY || !sc->sc_bss_ht_valid ||
	    !sc->sc_bss_ht.ht || ni->ni_chan == IEEE80211_CHAN_ANYC ||
	    !IEEE80211_ADDR_EQ(sc->sc_bss_ht_bssid, ni->ni_bssid)) {
		printf("%s: legacy rates only (ht=%d, AP answer %s, HT %s, "
		    "BSSID %s)\n", device_xname(sc->sc_dev), sc->sc_ht_mode,
		    sc->sc_bss_ht_valid ? "parsed" : "missing",
		    sc->sc_bss_ht_valid && sc->sc_bss_ht.ht ? "yes" : "no",
		    IEEE80211_ADDR_EQ(sc->sc_bss_ht_bssid, ni->ni_bssid) ?
		    "matches" : "differs");
		return;
	}

	iwx_ht_local(sc, ni->ni_chan, &loc);
	iwx_ht_chan(&sc->sc_bss_ht, &loc, ieee80211_chan2ieee(ic, ni->ni_chan),
	    &in->in_htc);
	iwx_ht_tlc(&sc->sc_bss_ht, &loc, &in->in_htc, &in->in_htt);
	in->in_ht = 1;
	printf("%s: %s, %d MHz, %d spatial stream%s%s\n",
	    device_xname(sc->sc_dev),
	    in->in_htt.mode == IWX_HT_TLC_MODE_EHT ? "802.11be" :
	    in->in_htt.mode == IWX_HT_TLC_MODE_HE ? "802.11ax" :
	    in->in_htt.mode == IWX_HT_TLC_MODE_VHT ? "802.11ac" : "802.11n",
	    20 << in->in_htc.width, in->in_htt.rates[1] ? 2 : 1,
	    in->in_htt.rates[1] ? "s" : "",
	    (ni->ni_flags & IEEE80211_NODE_QOS) ? "" : ", no WMM");
	if (loc.he && in->in_htt.mode < IWX_HT_TLC_MODE_HE)
		printf("%s: HE offered but not used: AP HE capabilities %s, "
		    "operation %s, basic set 0x%04x\n",
		    device_xname(sc->sc_dev),
		    sc->sc_bss_ht.he ? "yes" : "no",
		    sc->sc_bss_ht.heop ? "yes" : "no", sc->sc_bss_ht.he_basic);
	if (sc->sc_ht_mode >= IWX_HT_MODE_EHT80 && !loc.eht)
		printf("%s: EHT not offered: %s\n", device_xname(sc->sc_dev),
		    !loc.he ? "no HE" : sc->sc_11be_disabled ?
		    "the firmware forbids 11be in this country" :
		    !iwx_eht_cmds_known(sc) ?
		    "unknown MAC or rate scaling command version" :
		    "not on this band");
	if (loc.eht && in->in_htt.mode != IWX_HT_TLC_MODE_EHT)
		printf("%s: EHT offered but not used: AP EHT capabilities %s, "
		    "operation %s (params 0x%02x, width %u, punctured "
		    "0x%04x, basic %02x %02x %02x %02x), our width %u\n",
		    device_xname(sc->sc_dev),
		    sc->sc_bss_ht.eht ? "yes" : "no",
		    sc->sc_bss_ht.ehtop ? "yes" : "no",
		    sc->sc_bss_ht.ehtop_params, sc->sc_bss_ht.ehtop_width,
		    sc->sc_bss_ht.ehtop_punct, sc->sc_bss_ht.eht_basic[0],
		    sc->sc_bss_ht.eht_basic[1], sc->sc_bss_ht.eht_basic[2],
		    sc->sc_bss_ht.eht_basic[3], in->in_htc.width);
	/* Why the width is what it is: the AP's offer and the local limits. */
	printf("%s: AP HT40 %s VHT %s width %u centres %u/%u/%u, 160 MHz "
	    "capability %u/%u, channel %u allows 40 MHz %s 80 MHz %s "
	    "160 MHz %s\n", device_xname(sc->sc_dev),
	    (sc->sc_bss_ht.htop0 & IWX_HT_STA_CHAN_WIDTH) ? "yes" : "no",
	    sc->sc_bss_ht.vht && sc->sc_bss_ht.vhtop ? "yes" : "no",
	    sc->sc_bss_ht.vht_width, sc->sc_bss_ht.vht_ccfs0,
	    sc->sc_bss_ht.vht_ccfs1, (sc->sc_bss_ht.htop1 >> 5) & 0xff,
	    IWX_VHT_CAP_CWSET(sc->sc_bss_ht.vhtcaps),
	    IWX_VHT_CAP_EXTNSS(sc->sc_bss_ht.vhtcaps),
	    ieee80211_chan2ieee(ic, ni->ni_chan),
	    loc.allow40 ? "yes" : "no", loc.allow80 ? "yes" : "no",
	    loc.allow160 ? (loc.vht160 ? "yes" : "yes (ht=3 enables it)") :
	    "no");
}

/* Firmware channel width and control channel position. */
void
iwx_phy_ctxt_layout(struct iwx_softc *sc, uint8_t sco,
    uint8_t vht_chan_width, uint8_t *width, uint8_t *pos)
{
	struct iwx_node *in = (void *)sc->sc_ic.ic_bss;

	*width = IWX_PHY_VHT_CHANNEL_MODE20;
	*pos = IWX_PHY_VHT_CTRL_POS_1_BELOW;
	if (vht_chan_width == IEEE80211_VHTOP0_CHAN_WIDTH_80 &&
	    in != NULL && in->in_ht && in->in_htc.vht80) {
		/* 80 or 160 MHz: the layout names both. */
		*width = in->in_htc.width;
		*pos = in->in_htc.ctrl_pos;
	} else if (sco == IEEE80211_HTOP0_SCO_SCA) {
		/* secondary channel above: control channel below */
		*width = IWX_PHY_VHT_CHANNEL_MODE40;
		*pos = IWX_PHY_VHT_CTRL_POS_1_BELOW;
	} else if (sco == IEEE80211_HTOP0_SCO_SCB) {
		*width = IWX_PHY_VHT_CHANNEL_MODE40;
		*pos = IWX_PHY_VHT_CTRL_POS_1_ABOVE;
	}
}

int
iwx_rs_init_v3(struct iwx_softc *sc, struct iwx_node *in)
{
	struct ieee80211_node *ni = &in->in_ni;
	struct ieee80211_rateset *rs = &ni->ni_rates;
	struct iwx_tlc_config_cmd_v3 cfg_cmd;
	uint32_t cmd_id;
	int i;
	size_t cmd_size = sizeof(cfg_cmd);
	memset(&cfg_cmd, 0, sizeof(cfg_cmd));

	for (i = 0; i < rs->rs_nrates; i++) {
		uint8_t rval = rs->rs_rates[i] & IEEE80211_RATE_VAL;
		int idx = iwx_rs_rval2idx(rval);
		if (idx == -1)
			return EINVAL;
		cfg_cmd.non_ht_rates |= (1 << idx);
	}

	cfg_cmd.sta_id = IWX_STATION_ID;
	if (iwx_mimo_enabled(sc))
		cfg_cmd.chains = IWX_TLC_MNG_CHAIN_A_MSK | IWX_TLC_MNG_CHAIN_B_MSK;
	else
		cfg_cmd.chains = IWX_TLC_MNG_CHAIN_A_MSK;
	if (in->in_ht) {
		const struct iwx_ht_tlc *t = &in->in_htt;

		cfg_cmd.mode = t->mode;
		cfg_cmd.ht_rates[IWX_TLC_NSS_1][IWX_TLC_MCS_PER_BW_80] =
		    htole16(t->rates[0]);
		cfg_cmd.ht_rates[IWX_TLC_NSS_2][IWX_TLC_MCS_PER_BW_80] =
		    htole16(t->rates[1]);
		cfg_cmd.ht_rates[IWX_TLC_NSS_1][IWX_TLC_MCS_PER_BW_160] =
		    htole16(t->rates160[0]);
		cfg_cmd.ht_rates[IWX_TLC_NSS_2][IWX_TLC_MCS_PER_BW_160] =
		    htole16(t->rates160[1]);
		cfg_cmd.max_ch_width = t->width;
		cfg_cmd.sgi_ch_width_supp = t->sgi;
		cfg_cmd.flags = htole16(t->flags);
		cfg_cmd.max_mpdu_len = htole16(t->max_mpdu_len);
	} else {
		cfg_cmd.mode = IWX_TLC_MNG_MODE_NON_HT;
		cfg_cmd.max_ch_width = IWX_TLC_MNG_CH_WIDTH_20MHZ;
		cfg_cmd.max_mpdu_len = htole16(IEEE80211_MAX_LEN);
	}
	cmd_id = iwx_cmd_id(IWX_TLC_MNG_CONFIG_CMD, IWX_DATA_PATH_GROUP, 0);
	return iwx_send_cmd_pdu(sc, cmd_id, IWX_CMD_ASYNC, cmd_size, &cfg_cmd);
}

int
iwx_rs_init_v4(struct iwx_softc *sc, struct iwx_node *in)
{
	struct ieee80211_node *ni = &in->in_ni;
	struct ieee80211_rateset *rs = &ni->ni_rates;
	struct iwx_tlc_config_cmd_v4 cfg_cmd;
	uint32_t cmd_id;
	int i;
	size_t cmd_size = sizeof(cfg_cmd);
	memset(&cfg_cmd, 0, sizeof(cfg_cmd));

	for (i = 0; i < rs->rs_nrates; i++) {
		uint8_t rval = rs->rs_rates[i] & IEEE80211_RATE_VAL;
		int idx = iwx_rs_rval2idx(rval);
		if (idx == -1)
			return EINVAL;
		cfg_cmd.non_ht_rates |= (1 << idx);
	}

	cfg_cmd.sta_id = IWX_STATION_ID;
	if (iwx_mimo_enabled(sc))
		cfg_cmd.chains = IWX_TLC_MNG_CHAIN_A_MSK | IWX_TLC_MNG_CHAIN_B_MSK;
	else
		cfg_cmd.chains = IWX_TLC_MNG_CHAIN_A_MSK;
	if (in->in_ht) {
		const struct iwx_ht_tlc *t = &in->in_htt;

		cfg_cmd.mode = t->mode;
		cfg_cmd.ht_rates[IWX_TLC_NSS_1][IWX_TLC_MCS_PER_BW_80] =
		    htole16(t->rates[0]);
		cfg_cmd.ht_rates[IWX_TLC_NSS_2][IWX_TLC_MCS_PER_BW_80] =
		    htole16(t->rates[1]);
		cfg_cmd.ht_rates[IWX_TLC_NSS_1][IWX_TLC_MCS_PER_BW_160] =
		    htole16(t->rates160[0]);
		cfg_cmd.ht_rates[IWX_TLC_NSS_2][IWX_TLC_MCS_PER_BW_160] =
		    htole16(t->rates160[1]);
		cfg_cmd.max_ch_width = t->width;
		cfg_cmd.sgi_ch_width_supp = t->sgi;
		cfg_cmd.flags = htole16(t->flags);
		cfg_cmd.max_mpdu_len = htole16(t->max_mpdu_len);
	} else {
		cfg_cmd.mode = IWX_TLC_MNG_MODE_NON_HT;
		cfg_cmd.max_ch_width = IWX_TLC_MNG_CH_WIDTH_20MHZ;
		cfg_cmd.max_mpdu_len = htole16(IEEE80211_MAX_LEN);
	}
	cmd_id = iwx_cmd_id(IWX_TLC_MNG_CONFIG_CMD, IWX_DATA_PATH_GROUP, 0);
	return iwx_send_cmd_pdu(sc, cmd_id, IWX_CMD_ASYNC, cmd_size, &cfg_cmd);
}

int
iwx_rs_init(struct iwx_softc *sc, struct iwx_node *in)
{
	int cmd_ver;

	cmd_ver = iwx_lookup_cmd_ver(sc, IWX_DATA_PATH_GROUP,
	    IWX_TLC_MNG_CONFIG_CMD);
	if (cmd_ver == 4)
		return iwx_rs_init_v4(sc, in);
	return iwx_rs_init_v3(sc, in);
}
#if defined(IWX_HT) /* iwx_rs_update */

void
iwx_rs_update(struct iwx_softc *sc, struct iwx_tlc_update_notif *notif)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_node *ni = ic->ic_bss;
	struct ieee80211_rateset *rs = &ni->ni_rates;
	uint32_t rate_n_flags;
	uint8_t plcp, rval;
	int i, cmd_ver, rate_n_flags_ver2 = 0;

	if (notif->sta_id != IWX_STATION_ID ||
	    (le32toh(notif->flags) & IWX_TLC_NOTIF_FLAG_RATE) == 0)
		return;

	rate_n_flags = le32toh(notif->rate);

	cmd_ver = iwx_lookup_notif_ver(sc, IWX_DATA_PATH_GROUP,
	    IWX_TLC_MNG_UPDATE_NOTIF);
	if (cmd_ver != IWX_FW_CMD_VER_UNKNOWN && cmd_ver >= 3)
		rate_n_flags_ver2 = 1;
	if (rate_n_flags_ver2) {
		uint32_t mod_type = (rate_n_flags & IWX_RATE_MCS_MOD_TYPE_MSK);
		if (mod_type == IWX_RATE_MCS_VHT_MSK) {
			ni->ni_txmcs = (rate_n_flags &
			    IWX_RATE_HT_MCS_CODE_MSK);
			ni->ni_vht_ss = ((rate_n_flags &
			    IWX_RATE_MCS_NSS_MSK) >>
			    IWX_RATE_MCS_NSS_POS) + 1;
			return;
		} else if (mod_type == IWX_RATE_MCS_HT_MSK) {
			ni->ni_txmcs = IWX_RATE_HT_MCS_INDEX(rate_n_flags);
			return;
		}
	} else {
		if (rate_n_flags & IWX_RATE_MCS_VHT_MSK_V1) {
			ni->ni_txmcs = (rate_n_flags &
			    IWX_RATE_VHT_MCS_RATE_CODE_MSK);
			ni->ni_vht_ss = ((rate_n_flags &
			    IWX_RATE_VHT_MCS_NSS_MSK) >>
			    IWX_RATE_VHT_MCS_NSS_POS) + 1;
			return;
		} else if (rate_n_flags & IWX_RATE_MCS_HT_MSK_V1) {
			ni->ni_txmcs = (rate_n_flags &
			    (IWX_RATE_HT_MCS_RATE_CODE_MSK_V1 |
			    IWX_RATE_HT_MCS_NSS_MSK_V1));
			return;
		}
	}

	if (rate_n_flags_ver2) {
		const struct ieee80211_rateset *rs;
		uint32_t ridx = (rate_n_flags & IWX_RATE_LEGACY_RATE_MSK);
		if (rate_n_flags & IWX_RATE_MCS_LEGACY_OFDM_MSK)
			rs = &ieee80211_std_rateset_11a;
		else
			rs = &ieee80211_std_rateset_11b;
		if (ridx < rs->rs_nrates)
			rval = (rs->rs_rates[ridx] & IEEE80211_RATE_VAL);
		else
			rval = 0;
	} else {
		plcp = (rate_n_flags & IWX_RATE_LEGACY_RATE_MSK_V1);

		rval = 0;
		for (i = IWX_RATE_1M_INDEX; i < nitems(iwx_rates); i++) {
			if (iwx_rates[i].plcp == plcp) {
				rval = iwx_rates[i].rate;
				break;
			}
		}
	}

	if (rval) {
		uint8_t rv;
		for (i = 0; i < rs->rs_nrates; i++) {
			rv = rs->rs_rates[i] & IEEE80211_RATE_VAL;
			if (rv == rval) {
				ni->ni_txrate = i;
				break;
			}
		}
	}
}
#endif /* IWX_HT */

int
iwx_phy_send_rlc(struct iwx_softc *sc, struct iwx_phy_ctxt *phyctxt,
    uint8_t chains_static, uint8_t chains_dynamic)
{
	struct iwx_rlc_config_cmd cmd;
	uint32_t cmd_id;
	uint8_t active_cnt, idle_cnt;

	memset(&cmd, 0, sizeof(cmd));

	idle_cnt = chains_static;
	active_cnt = chains_dynamic;

	cmd.phy_id = htole32(phyctxt->id);
	cmd.rlc.rx_chain_info = htole32(iwx_fw_valid_rx_ant(sc) <<
	    IWX_PHY_RX_CHAIN_VALID_POS);
	cmd.rlc.rx_chain_info |= htole32(idle_cnt << IWX_PHY_RX_CHAIN_CNT_POS);
	cmd.rlc.rx_chain_info |= htole32(active_cnt <<
	    IWX_PHY_RX_CHAIN_MIMO_CNT_POS);

	cmd_id = iwx_cmd_id(IWX_RLC_CONFIG_CMD, IWX_DATA_PATH_GROUP, 2);
	return iwx_send_cmd_pdu(sc, cmd_id, 0, sizeof(cmd), &cmd);
}

int
iwx_phy_ctxt_update(struct iwx_softc *sc, struct iwx_phy_ctxt *phyctxt,
    struct ieee80211_channel *chan, uint8_t chains_static,
    uint8_t chains_dynamic, uint32_t apply_time, uint8_t sco,
    uint8_t vht_chan_width)
{
	uint16_t band_flags = (IEEE80211_CHAN_2GHZ | IEEE80211_CHAN_5GHZ);
	int err;

	if (isset(sc->sc_enabled_capa,
	    IWX_UCODE_TLV_CAPA_BINDING_CDB_SUPPORT) &&
	    (phyctxt->channel->ic_flags & band_flags) !=
	    (chan->ic_flags & band_flags)) {
		err = iwx_phy_ctxt_cmd(sc, phyctxt, chains_static,
		    chains_dynamic, IWX_FW_CTXT_ACTION_REMOVE, apply_time, sco,
		    vht_chan_width);
		if (err) {
			printf("%s: could not remove PHY context "
			    "(error %d)\n", device_xname(sc->sc_dev), err);
			return err;
		}
		phyctxt->channel = chan;
		err = iwx_phy_ctxt_cmd(sc, phyctxt, chains_static,
		    chains_dynamic, IWX_FW_CTXT_ACTION_ADD, apply_time, sco,
		    vht_chan_width);
		if (err) {
			printf("%s: could not add PHY context "
			    "(error %d)\n", device_xname(sc->sc_dev), err);
			return err;
		}
	} else {
		phyctxt->channel = chan;
		err = iwx_phy_ctxt_cmd(sc, phyctxt, chains_static,
		    chains_dynamic, IWX_FW_CTXT_ACTION_MODIFY, apply_time, sco,
		    vht_chan_width);
		if (err) {
			printf("%s: could not update PHY context (error %d)\n",
			    device_xname(sc->sc_dev), err);
			return err;
		}
	}

	phyctxt->sco = sco;
	phyctxt->vht_chan_width = vht_chan_width;

	if (iwx_lookup_cmd_ver(sc, IWX_DATA_PATH_GROUP,
	    IWX_RLC_CONFIG_CMD) == 2)
		return iwx_phy_send_rlc(sc, phyctxt,
		    chains_static, chains_dynamic);

	return 0;
}

/*
 * The firmware contexts (PHY, MAC, link or binding, station) belong to
 * one BSS.  What the driver needs to change and remove them is kept in
 * the node of that BSS: in_phyctxt, in_macaddr, in_flags and the
 * negotiated HT state.
 *
 * net80211 here makes the node of a newly joined BSS the new ic_bss
 * before the driver is asked for anything, so during a join ic_bss is no
 * longer the node the contexts belong to.  OpenBSD's net80211, where
 * this driver comes from, has one ic_bss and copies the new BSS into it.
 * Here the driver remembers the owner of the contexts instead, with a
 * reference, and takes the association down through that node.
 */

/* The firmware contexts made from here on belong to `in'. */
void
iwx_bss_own(struct iwx_softc *sc, struct iwx_node *in)
{
	if (sc->sc_fw_in == in)
		return;
	iwx_bss_disown(sc, 0);
	sc->sc_fw_in = (struct iwx_node *)ieee80211_ref_node(&in->in_ni);
}

/* The node the firmware contexts belong to. */
struct iwx_node *
iwx_bss_owner(struct iwx_softc *sc)
{
	if (sc->sc_fw_in != NULL)
		return sc->sc_fw_in;
	return (struct iwx_node *)sc->sc_ic.ic_bss;
}

/* Whether net80211 has joined a BSS other than the one in the firmware. */
int
iwx_bss_joined(struct iwx_softc *sc)
{
	return sc->sc_fw_in != NULL &&
	    &sc->sc_fw_in->in_ni != sc->sc_ic.ic_bss &&
	    (sc->sc_flags & (IWX_FLAG_STA_ACTIVE | IWX_FLAG_BINDING_ACTIVE |
	    IWX_FLAG_MAC_ACTIVE | IWX_FLAG_PHY_ACTIVE)) != 0;
}

/*
 * No firmware context belongs to the owner any more.  With `cleanup'
 * net80211 forgets its association state and pairwise key, as
 * ieee80211_sta_leave() does for a BSS left the usual way, but without
 * telling user space of a disassociation: for a BSS left by a join.
 */
void
iwx_bss_disown(struct iwx_softc *sc, int cleanup)
{
	struct iwx_node *old = sc->sc_fw_in;

	if (old == NULL)
		return;
	sc->sc_fw_in = NULL;
	old->in_phyctxt = NULL;
	old->in_flags = 0;
	old->in_ht = 0;
	if (cleanup)
		sc->sc_ic.ic_node_cleanup(&old->in_ni);
	ieee80211_free_node(&old->in_ni);
}

int
iwx_auth(struct iwx_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_node *in = (void *)ic->ic_bss;
	uint32_t duration;
	int generation = sc->sc_generation, err;

	/* A new association negotiates HT/VHT from scratch. */
	sc->sc_bss_ht_valid = 0;
	sc->sc_bmiss_level = 0;
	iwx_csa_clear(sc);
	in->in_ht = 0;
	iwx_ba_reset(sc, 0);
	iwx_bss_own(sc, in);

	splassert(IPL_NET);

	if (ic->ic_opmode == IEEE80211_M_MONITOR)
		sc->sc_phyctxt[0].channel = ic->ic_ibss_chan;
	else
		sc->sc_phyctxt[0].channel = in->in_ni.ni_chan;

	err = iwx_phy_ctxt_cmd(sc, &sc->sc_phyctxt[0], 1, 1,
	    IWX_FW_CTXT_ACTION_ADD, 0, IEEE80211_HTOP0_SCO_SCN,
	    IEEE80211_VHTOP0_CHAN_WIDTH_HT);
	if (err) {
		printf("%s: could not add phy context (error %d)\n",
		    device_xname(sc->sc_dev), err);
		return err;
	}
	sc->sc_flags |= IWX_FLAG_PHY_ACTIVE;

	if (iwx_lookup_cmd_ver(sc, IWX_DATA_PATH_GROUP,
	    IWX_RLC_CONFIG_CMD) == 2) {
		err = iwx_phy_send_rlc(sc, &sc->sc_phyctxt[0], 1, 1);
		if (err) {
			printf("%s: could not configure RLC for PHY "
			    "(error %d)\n", device_xname(sc->sc_dev), err);
			goto rm_phy_ctxt;
		}
	}

	in->in_phyctxt = &sc->sc_phyctxt[0];
	IEEE80211_ADDR_COPY(in->in_macaddr, in->in_ni.ni_macaddr);

	err = iwx_mac_ctxt_cmd(sc, in, IWX_FW_CTXT_ACTION_ADD, 0);
	if (err) {
		printf("%s: could not add MAC context (error %d)\n",
		    device_xname(sc->sc_dev), err);
		goto rm_phy_ctxt;
 	}
	sc->sc_flags |= IWX_FLAG_MAC_ACTIVE;

	err = iwx_binding_cmd(sc, in, IWX_FW_CTXT_ACTION_ADD);
	if (err) {
		printf("%s: could not add binding (error %d)\n",
		    device_xname(sc->sc_dev), err);
		goto rm_mac_ctxt;
	}
	sc->sc_flags |= IWX_FLAG_BINDING_ACTIVE;

	err = iwx_add_sta_cmd(sc, in, 0);
	if (err) {
		printf("%s: could not add sta (error %d)\n",
		    device_xname(sc->sc_dev), err);
		goto rm_binding;
	}
	sc->sc_flags |= IWX_FLAG_STA_ACTIVE;

	if (ic->ic_opmode == IEEE80211_M_MONITOR) {
		err = iwx_enable_txq(sc, IWX_MONITOR_STA_ID,
		    IWX_DQA_INJECT_MONITOR_QUEUE, IWX_MGMT_TID,
		    IWX_TX_RING_COUNT);
		if (err)
			goto rm_sta;
		return 0;
	}

	err = iwx_enable_mgmt_queue(sc);
	if (err)
		goto rm_sta;

	err = iwx_clear_statistics(sc);
	if (err)
		goto rm_mgmt_queue;

	/*
	 * Prevent the FW from wandering off channel during association
	 * by "protecting" the session with a time event.
	 */
	if (in->in_ni.ni_intval)
		duration = in->in_ni.ni_intval * 9;
	else
		duration = 900;
	return iwx_schedule_session_protection(sc, in, duration);
rm_mgmt_queue:
	if (generation == sc->sc_generation)
		iwx_disable_mgmt_queue(sc);
rm_sta:
	if (generation == sc->sc_generation) {
		iwx_rm_sta_cmd(sc, in);
		sc->sc_flags &= ~IWX_FLAG_STA_ACTIVE;
	}
rm_binding:
	if (generation == sc->sc_generation) {
		iwx_binding_cmd(sc, in, IWX_FW_CTXT_ACTION_REMOVE);
		sc->sc_flags &= ~IWX_FLAG_BINDING_ACTIVE;
	}
rm_mac_ctxt:
	if (generation == sc->sc_generation) {
		iwx_mac_ctxt_cmd(sc, in, IWX_FW_CTXT_ACTION_REMOVE, 0);
		sc->sc_flags &= ~IWX_FLAG_MAC_ACTIVE;
	}
rm_phy_ctxt:
	if (generation == sc->sc_generation) {
		iwx_phy_ctxt_cmd(sc, &sc->sc_phyctxt[0], 1, 1,
		    IWX_FW_CTXT_ACTION_REMOVE, 0, IEEE80211_HTOP0_SCO_SCN,
		    IEEE80211_VHTOP0_CHAN_WIDTH_HT);
		sc->sc_flags &= ~IWX_FLAG_PHY_ACTIVE;
	}
	return err;
}

int
iwx_deauth(struct iwx_softc *sc)
{
	struct iwx_node *in = iwx_bss_owner(sc);
	int err;

	splassert(IPL_NET);

	iwx_unprotect_session(sc, in);

	if (sc->sc_flags & IWX_FLAG_STA_ACTIVE) {
		err = iwx_rm_sta(sc, in);
		if (err)
			return err;
		sc->sc_flags &= ~IWX_FLAG_STA_ACTIVE;
	}

	if (sc->sc_flags & IWX_FLAG_BINDING_ACTIVE) {
		err = iwx_binding_cmd(sc, in, IWX_FW_CTXT_ACTION_REMOVE);
		if (err) {
			printf("%s: could not remove binding (error %d)\n",
			    device_xname(sc->sc_dev), err);
			return err;
		}
		sc->sc_flags &= ~IWX_FLAG_BINDING_ACTIVE;
	}

	if (sc->sc_flags & IWX_FLAG_MAC_ACTIVE) {
		err = iwx_mac_ctxt_cmd(sc, in, IWX_FW_CTXT_ACTION_REMOVE, 0);
		if (err) {
			printf("%s: could not remove MAC context (error %d)\n",
			    device_xname(sc->sc_dev), err);
			return err;
		}
		sc->sc_flags &= ~IWX_FLAG_MAC_ACTIVE;
	}

	if (sc->sc_flags & IWX_FLAG_PHY_ACTIVE) {
		err = iwx_phy_ctxt_cmd(sc, &sc->sc_phyctxt[0], 1, 1,
		    IWX_FW_CTXT_ACTION_REMOVE, 0, IEEE80211_HTOP0_SCO_SCN,
		    IEEE80211_VHTOP0_CHAN_WIDTH_HT);
		if (err) {
			printf("%s: could not remove PHY context (error %d)\n",
			    device_xname(sc->sc_dev), err);
			return err;
		}
		sc->sc_flags &= ~IWX_FLAG_PHY_ACTIVE;
	}

	return 0;
}

int
iwx_run(struct iwx_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_node *in = (void *)ic->ic_bss;
	int err;

	splassert(IPL_NET);

	if (ic->ic_opmode == IEEE80211_M_MONITOR) {
		/* Add a MAC context and a sniffing STA. */
		err = iwx_auth(sc);
		if (err)
			return err;
	}

	/* From here on iwx_run_stop() has something to undo. */
	sc->sc_fw_assoc = 1;

	/* Configure Rx chains for MIMO and configure 40 MHz channel. */
	if (ic->ic_opmode == IEEE80211_M_MONITOR) {
		uint8_t chains = iwx_mimo_enabled(sc) ? 2 : 1;
		err = iwx_phy_ctxt_update(sc, in->in_phyctxt,
		    in->in_phyctxt->channel, chains, chains,
		    0, IEEE80211_HTOP0_SCO_SCN,
		    IEEE80211_VHTOP0_CHAN_WIDTH_HT);
		if (err) {
			printf("%s: failed to update PHY\n", device_xname(sc->sc_dev));
			return err;
		}
	}

	iwx_ht_setup_node(sc, in);
	if (in->in_ht && ic->ic_opmode == IEEE80211_M_STA) {
		uint8_t chains = iwx_mimo_enabled(sc) ? 2 : 1;

		err = iwx_phy_ctxt_update(sc, in->in_phyctxt,
		    in->in_phyctxt->channel, chains, chains, 0,
		    in->in_htc.sco, in->in_htc.vht80 ?
		    IEEE80211_VHTOP0_CHAN_WIDTH_80 :
		    IEEE80211_VHTOP0_CHAN_WIDTH_HT);
		if (err) {
			printf("%s: failed to update PHY\n",
			    device_xname(sc->sc_dev));
			return err;
		}
	}

	/* Update STA again to apply HT and VHT settings. */
	err = iwx_add_sta_cmd(sc, in, 1);
	if (err) {
		printf("%s: could not update STA (error %d)\n",
		    device_xname(sc->sc_dev), err);
		return err;
	}

	/* We have now been assigned an associd by the AP. */
	err = iwx_mac_ctxt_cmd(sc, in, IWX_FW_CTXT_ACTION_MODIFY, 1);
	if (err) {
		printf("%s: failed to update MAC\n", device_xname(sc->sc_dev));
		return err;
	}

	/*
	 * The link learns the HE parameters once the MAC is in HE mode;
	 * EHT has none of its own there.
	 */
	if (in->in_ht && in->in_htt.mode >= IWX_HT_TLC_MODE_HE) {
		err = iwx_mld_link_modify(sc, in,
		    IWX_LINK_CONTEXT_MODIFY_HE_PARAMS |
		    IWX_LINK_CONTEXT_MODIFY_BSS_COLOR_DISABLE, 1);
		if (err) {
			printf("%s: could not set HE link parameters "
			    "(error %d)\n", device_xname(sc->sc_dev), err);
			return err;
		}
	}

	err = iwx_sf_config(sc, IWX_SF_FULL_ON);
	if (err) {
		printf("%s: could not set sf full on (error %d)\n",
		    device_xname(sc->sc_dev), err);
		return err;
	}

	err = iwx_allow_mcast(sc);
	if (err) {
		printf("%s: could not allow mcast (error %d)\n",
		    device_xname(sc->sc_dev), err);
		return err;
	}

	err = iwx_set_pslevel(sc, 0,
	    (ic->ic_flags & IEEE80211_F_PMGTON) ? 3 : 0, 1);
	if (err) {
		printf("%s: could not send power command (error %d)\n",
		    device_xname(sc->sc_dev), err);
		return err;
	}
#ifdef notyet
	/*
	 * Disabled for now. Default beacon filter settings
	 * prevent net80211 from getting ERP and HT protection
	 * updates from beacons.
	 */
	err = iwx_enable_beacon_filter(sc, in);
	if (err) {
		printf("%s: could not enable beacon filter\n",
		    device_xname(sc->sc_dev));
		return err;
	}
#endif
	if (ic->ic_opmode == IEEE80211_M_MONITOR)
		return 0;

	/* Start at lowest available bit-rate. Firmware will raise. */
	in->in_ni.ni_txrate = 0;

	err = iwx_rs_init(sc, in);
	if (err) {
		printf("%s: could not init rate scaling (error %d)\n",
		    device_xname(sc->sc_dev), err);
		return err;
	}

	return 0;
}

/*
 * Queue the frame that tells the AP that this station leaves, while the
 * firmware still has the station to send through; see
 * iwx_ht_leave_notify().
 */
int
iwx_leave_send(struct iwx_softc *sc, int to_init)
{
	struct ieee80211com *ic = &sc->sc_ic;

	return iwx_ht_leave_notify(ic->ic_opmode == IEEE80211_M_STA,
	    ic->ic_state == IEEE80211_S_RUN, to_init,
	    (sc->sc_flags & IWX_FLAG_STA_ACTIVE) != 0,
	    (sc->sc_flags & (IWX_FLAG_HW_ERR | IWX_FLAG_RFKILL)) != 0) &&
	    IEEE80211_SEND_MGMT(ic, ic->ic_bss, IEEE80211_FC0_SUBTYPE_DEAUTH,
	    IEEE80211_REASON_AUTH_LEAVE) == 0;
}

/*
 * Tell the AP that this station leaves, unless iwx_newstate() did, and
 * wait a short time for the frame to go out: the teardown that follows
 * drops what is queued.
 */
void
iwx_leave_notify(struct iwx_softc *sc, int to_init)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_tx_ring *ring = &sc->txq[sc->first_data_qid];
	int n;

	if (!sc->sc_leave_sent && !iwx_leave_send(sc, to_init))
		return;
	sc->sc_leave_sent = 0;
	/* The firmware can have died after the frame was queued. */
	if (sc->sc_flags & (IWX_FLAG_HW_ERR | IWX_FLAG_RFKILL))
		return;

	for (n = 0; iwx_ht_leave_wait(!IF_IS_EMPTY(&ic->ic_mgtq),
	    ring->queued > 0, n); n++)
		tsleep_nsec(ring, 0, "iwxlv",
		    MSEC_TO_NSEC(IWX_HT_LEAVE_STEP_MS));
	if (IC2IFP(ic)->if_flags & IFF_DEBUG)
		printf("%s: told the AP that the station leaves (%d ms)\n",
		    device_xname(sc->sc_dev), n * IWX_HT_LEAVE_STEP_MS);
}

/*
 * A supplicant that leaves a native SAE session disables SAE right after.
 * That starts a new session serial, and a state change queued under the
 * old one is cancelled: the association would stay in the firmware.  Let
 * the change to INIT finish before the request returns.  The caller holds
 * ioctl_rwl, so no other request comes between; the recovery of a dead
 * device needs that lock, so do not wait for a change that cannot finish.
 */
void
iwx_leave_finish(struct iwx_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	int n;

	for (n = 0; iwx_ht_leave_pending(ic->ic_state == IEEE80211_S_RUN,
	    sc->ns_nstate == IEEE80211_S_INIT, ieee80211_sae_active(ic),
	    (sc->sc_flags & (IWX_FLAG_HW_ERR | IWX_FLAG_RFKILL |
	    IWX_FLAG_SHUTDOWN)) != 0 ||
	    sc->sc_ns_sae_serial != ieee80211_sae_serial(ic), n); n++)
		tsleep_nsec(&sc->sc_leave_sent, 0, "iwxlvw",
		    MSEC_TO_NSEC(IWX_HT_LEAVE_STEP_MS));
}

int
iwx_run_stop(struct iwx_softc *sc)
{
	struct iwx_node *in = iwx_bss_owner(sc);
	int err, n;

	splassert(IPL_NET);

	sc->sc_fw_assoc = 0;

	/*
	 * The Block Ack and queue tasks run on another queue and sleep in
	 * firmware commands.  Start nothing more and let the one in flight
	 * finish: a session added behind the teardown outlives the station
	 * in the firmware, and the firmware does not survive that.
	 */
	sc->sc_ba_start = sc->sc_ba_stop = sc->sc_txq_want = 0;
	for (n = 0; sc->sc_agg_busy && n < 30; n++)
		tsleep_nsec(&sc->sc_agg_busy, 0, "iwxagg",
		    SEC_TO_NSEC(1) / 10);
	if (sc->sc_agg_busy)
		printf("%s: Block Ack setup still in flight\n",
		    device_xname(sc->sc_dev));

	err = iwx_flush_sta(sc, in);
	if (err) {
		printf("%s: could not flush Tx path (error %d)\n",
		    device_xname(sc->sc_dev), err);
		return err;
	}

	/*
	 * Stop Rx BA sessions now. We cannot rely on the BA task
	 * for this when moving out of RUN state since it runs in a
	 * separate thread.
	 * `in' is the node the firmware contexts belong to: while another
	 * BSS is joined it is the BSS being left, not ic_bss.
	 */
#if defined(IWX_HT)
	for (i = 0; i < nitems(sc->sc_rxba_data); i++) {
		struct iwx_rxba_data *rxba = &sc->sc_rxba_data[i];
		if (rxba->baid == IWX_RX_REORDER_DATA_INVALID_BAID)
			continue;
		iwx_sta_rx_agg(sc, ni, rxba->tid, 0, 0, 0, 0);
	}
#endif

	iwx_ba_stop(sc, -1, 1);

	err = iwx_sf_config(sc, IWX_SF_INIT_OFF);
	if (err)
		return err;

	err = iwx_disable_beacon_filter(sc);
	if (err) {
		printf("%s: could not disable beacon filter (error %d)\n",
		    device_xname(sc->sc_dev), err);
		return err;
	}

	/* Mark station as disassociated. */
	err = iwx_mac_ctxt_cmd(sc, in, IWX_FW_CTXT_ACTION_MODIFY, 0);
	if (err) {
		printf("%s: failed to update MAC\n", device_xname(sc->sc_dev));
		return err;
	}

	return 0;
}

struct ieee80211_node *
iwx_node_alloc(struct ieee80211_node_table *nt __unused)
{
	return malloc(sizeof (struct iwx_node), M_80211_NODE,
	    M_NOWAIT | M_ZERO);
}
/*
 * Native SAE keeps protocol, key lifetime and replay in net80211.  The
 * firmware decrypts with all keys.  In a firmware TX profile it also
 * encrypts with the pairwise key and is the only owner of its TX PN;
 * group keys are always receive-only.
 * The firmware's CCMP RX contract (MLD and the AX210 MVM API) retains the
 * IV and removes the MIC.
 * Epoch publication therefore requires removing the replaced keys and
 * draining RX.
 */
void
iwx_sae_fence(struct ieee80211com *ic)
{
	struct iwx_softc *sc = IC2IFP(ic)->if_softc;
	int i;

	sc->sc_sae_epoch = 0;
	sc->sc_ba_start = sc->sc_ba_stop = sc->sc_txq_want = 0;
	for (i = 0; i < IWX_MAX_BAID; i++) {
		if (sc->sc_ba[i].active)
			iwx_ht_reorder_flush(&sc->sc_ba[i].ro, iwx_ba_drop, sc);
	}
}

/* These commands return an ACK, not a generic four-byte status response. */
int
iwx_sae_send_cmd(struct iwx_softc *sc, uint32_t id, uint16_t len,
    const void *data)
{
	struct iwx_host_cmd cmd = {
		.id = id,
		.len = { len },
		.data = { data },
		.flags = IWX_CMD_WANT_RESP,
		.resp_pkt_len = IWX_CMD_RESP_MAX
	};
	int error;

	error = iwx_send_cmd(sc, &cmd);
	/* Modern RX headers carry a group ID, not a guessed status payload.
	 * Exact correlation also rejects an unfilled preallocated buffer. */
	if (error == 0 && (cmd.resp_pkt == NULL ||
	    cmd.resp_pkt->hdr.code != iwx_cmd_opcode(id) ||
	    cmd.resp_pkt->hdr.flags != iwx_cmd_groupid(id) ||
	    iwx_rx_packet_len(cmd.resp_pkt) < sizeof(cmd.resp_pkt->hdr) ||
	    iwx_rx_packet_len(cmd.resp_pkt) >
	    IWX_CMD_RESP_MAX - sizeof(cmd.resp_pkt->len_n_flags)))
		error = EIO;
	if (cmd.resp_pkt != NULL)
		iwx_free_resp(sc, &cmd);
	return error;
}

/* One RX queue is configured by this transport; firmware echoes our cookie. */
int
iwx_sae_sync_rx(struct iwx_softc *sc)
{
	struct iwx_rxq_sync_cmd cmd;
	int error, generation = sc->sc_generation;

	if (sc->sc_sae_rx_cookie == UINT64_MAX)
		return EOVERFLOW;
	memset(&cmd, 0, sizeof(cmd));
	cmd.rxq_mask = htole32(1);
	cmd.count = htole32(sizeof(cmd.cookie));
	cmd.cookie = htole64(++sc->sc_sae_rx_cookie);
	sc->sc_sae_rx_pending = true;
	error = iwx_sae_send_cmd(sc, IWX_WIDE_ID(IWX_DATA_PATH_GROUP,
	    IWX_TRIGGER_RX_QUEUES_NOTIF_CMD), sizeof(cmd), &cmd);
	if (error == 0 && sc->sc_sae_rx_pending)
		error = tsleep_nsec(&sc->sc_sae_rx_pending, PCATCH, "iwxrxsync",
		    SEC_TO_NSEC(1));
	if (error == 0 && (sc->sc_sae_rx_pending ||
	    generation != sc->sc_generation))
		error = EIO;
	sc->sc_sae_rx_pending = false;
	return error;
}

void
iwx_sae_rx_synced(struct iwx_softc *sc, struct iwx_rx_packet *pkt)
{
	const struct iwx_rxq_sync_notification *n = (const void *)pkt->data;

	if (iwx_rx_packet_payload_len(pkt) != sizeof(*n) ||
	    le32toh(n->count) != sizeof(n->cookie) ||
	    !sc->sc_sae_rx_pending ||
	    le64toh(n->cookie) != sc->sc_sae_rx_cookie)
		return;
	sc->sc_sae_rx_pending = false;
	wakeup(&sc->sc_sae_rx_pending);
}

/*
 * Origin: EmberBSD (AI-assisted).  Firmware without SEC_KEY_CMD (the MVM
 * API of AX210 and AX211) takes CCMP keys with ADD_STA_KEY, as Linux iwlmvm
 * does: one key offset for each slot, the MFP flag on the pairwise key.
 * TX stays in software on this API.  The IGTK is not programmed: net80211
 * verifies BIP with the MMIE that the firmware keeps.
 */
int
iwx_sae_legacy_key_cmd(struct iwx_softc *sc, unsigned slot,
    const struct ieee80211_sae_hw_key *key)
{
	struct iwx_add_sta_key_cmd cmd;
	uint32_t status;
	uint16_t flags;
	unsigned keyid;
	int error;

	if (slot >= 7)
		return EINVAL;
	if (slot >= 5)
		return 0;
	keyid = slot == 0 ? 0 : slot - 1;
	flags = IWX_STA_KEY_FLG_WEP_KEY_MAP |
	    ((keyid << IWX_STA_KEY_FLG_KEYID_POS) & IWX_STA_KEY_FLG_KEYID_MSK);
	if (slot != 0)
		flags |= IWX_STA_KEY_MULTICAST;
	if (key == NULL)
		flags |= IWX_STA_KEY_NOT_VALID | IWX_STA_KEY_FLG_NO_ENC;
	else {
		flags |= IWX_STA_KEY_FLG_CCM;
		if (slot == 0)
			flags |= IWX_STA_KEY_MFP;
	}
	memset(&cmd, 0, sizeof(cmd));
	cmd.common.key_flags = htole16(flags);
	cmd.common.key_offset = slot;
	cmd.common.sta_id = IWX_STATION_ID;
	if (key != NULL)
		memcpy(cmd.common.key, key->key,
		    MIN(sizeof(cmd.common.key), sizeof(key->key)));
	status = IWX_ADD_STA_SUCCESS;
	error = iwx_send_cmd_pdu_status(sc, IWX_ADD_STA_KEY, sizeof(cmd), &cmd,
	    &status);
	explicit_memset(&cmd, 0, sizeof(cmd));
	if (error == 0 &&
	    (status & IWX_ADD_STA_STATUS_MASK) != IWX_ADD_STA_SUCCESS)
		error = EIO;
	return error;
}

/* Slots: pairwise, GTK 0..3, IGTK 4..5. No key material is retained here. */
int
iwx_sae_key_cmd(struct iwx_softc *sc, unsigned slot,
    const struct ieee80211_sae_hw_key *key)
{
	struct iwx_sec_key_cmd cmd;
	uint32_t flags = IWX_SEC_KEY_FLAG_CIPHER_CCMP;
	uint8_t ver;
	int error;

	if (slot >= 7)
		return EINVAL;
	ver = iwx_lookup_cmd_ver(sc, IWX_DATA_PATH_GROUP, IWX_SEC_KEY_CMD);
	if (ver == 0 || ver == IWX_FW_CMD_VER_UNKNOWN)
		return iwx_sae_legacy_key_cmd(sc, slot, key);
	/*
	 * A station never transmits with a group key.  Without a firmware
	 * TX profile the pairwise key is receive-only too.
	 */
	if (slot != 0)
		flags |= IWX_SEC_KEY_FLAG_MCAST_KEY | IWX_SEC_KEY_FLAG_NO_TX;
	else if (!iwx_sae_fw_tx(sc))
		flags |= IWX_SEC_KEY_FLAG_NO_TX;
	if (slot == 0 || slot >= 5)
		flags |= IWX_SEC_KEY_FLAG_MFP;
	memset(&cmd, 0, sizeof(cmd));
	cmd.action = htole32(key == NULL ? IWX_FW_CTXT_ACTION_REMOVE :
	    IWX_FW_CTXT_ACTION_ADD);
	cmd.u.add.sta_mask = htole32(1 << IWX_STATION_ID);
	cmd.u.add.key_id = htole32(slot == 0 ? 0 : slot - 1);
	cmd.u.add.key_flags = htole32(flags);
	if (key != NULL) {
		memcpy(cmd.u.add.key, key->key, sizeof(key->key));
		/* Replay remains in net80211, including separate TID/PMF spaces. */
		cmd.u.add.rx_seq = 0;
		/* tx_seq stays zero: a new instance starts its TX PN once. */
	}
	error = iwx_sae_send_cmd(sc,
	    IWX_WIDE_ID(IWX_DATA_PATH_GROUP, IWX_SEC_KEY_CMD),
	    sizeof(cmd), &cmd);
	explicit_memset(&cmd, 0, sizeof(cmd));
	return error;
}

/* Does the firmware own pairwise TX in the registered profile? */
int
iwx_sae_fw_tx(struct iwx_softc *sc)
{
	return sc->sc_sae_ops != NULL &&
	    (sc->sc_sae_ops->flags & IEEE80211_SAE_HW_TX_DATA) != 0;
}

/* The firmware key state is gone. */
void
iwx_sae_forget(struct iwx_softc *sc)
{
	sc->sc_sae_keys = 0;
	memset(sc->sc_sae_inst, 0, sizeof(sc->sc_sae_inst));
}

/*
 * The firmware originates Block Ack action frames for its aggregation
 * queues.  It protects them with the pairwise key, so the queues go
 * before that key instance does.
 */
int
iwx_sae_agg_stop(struct iwx_softc *sc)
{
	int tid, qid, error;

	sc->sc_txq_want = 0;
	for (tid = 0; tid < IWX_MAX_TID_COUNT; tid++) {
		qid = sc->aggqid[tid];
		if (qid == 0)
			continue;
		error = iwx_disable_txq(sc, IWX_STATION_ID, qid, tid);
		if (error != 0)
			return error;
		sc->aggqid[tid] = 0;
	}
	return 0;
}

/*
 * A slot whose instance is equal to the programmed instance is not
 * touched: its firmware counters continue.  Only a new instance is
 * programmed, and its TX PN starts at zero one time.
 */
int
iwx_sae_replace(struct ieee80211com *ic, uint64_t epoch,
    const struct ieee80211_sae_hw_key *keys, size_t count)
{
	struct iwx_softc *sc = IC2IFP(ic)->if_softc;
	uint64_t wanted[7];
	unsigned i, slot;
	int error = 0, generation = sc->sc_generation, n;
	bool pairwise;

	if (sc->sc_sae_replacing || count > 7)
		return EBUSY;
	memset(wanted, 0, sizeof(wanted));
	for (i = 0; i < count; i++) {
		slot = keys[i].id == IEEE80211_SAE_HW_PTK ? 0 : keys[i].id + 1;
		if (slot >= 7 || wanted[slot] != 0 || keys[i].instance == 0 ||
		    keys[i].cipher != (slot >= 5 ? IEEE80211_SAE_HW_BIP :
		    IEEE80211_CIPHER_AES_CCM))
			return EINVAL;
		wanted[slot] = keys[i].instance;
	}
	iwx_sae_fence(ic);
	sc->sc_sae_replacing = true;
	if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) ||
	    !(IC2IFP(ic)->if_flags & IFF_RUNNING)) {
		if (count != 0)
			error = ENETDOWN;
		else
			iwx_sae_forget(sc);
		goto done;
	}
	/* Let a queue task in flight finish its command. */
	for (n = 0; sc->sc_agg_busy && n < 30; n++)
		tsleep_nsec(&sc->sc_agg_busy, 0, "iwxagg", SEC_TO_NSEC(1) / 10);
	if (sc->sc_agg_busy) {
		error = EBUSY;
		goto done;
	}
	/* The session or the device can change during that sleep. */
	if (epoch != ieee80211_sae_serial(ic) ||
	    generation != sc->sc_generation ||
	    (sc->sc_flags & IWX_FLAG_SHUTDOWN)) {
		error = ESTALE;
		goto done;
	}
	if (sc->sc_flags & IWX_FLAG_STA_ACTIVE) {
		/* The programmed pairwise instance goes away. */
		pairwise = sc->sc_sae_inst[0] != 0 &&
		    sc->sc_sae_inst[0] != wanted[0];
		error = iwx_flush_sta(sc, (void *)ic->ic_bss);
		if (error != 0)
			goto done;
		if (pairwise) {
			error = iwx_sae_agg_stop(sc);
			if (error != 0)
				goto done;
		}
		for (slot = 0; slot < 7; slot++) {
			if (epoch != ieee80211_sae_serial(ic) ||
			    generation != sc->sc_generation) {
				error = ESTALE;
				goto done;
			}
			if (!(sc->sc_sae_keys & (1 << slot)) ||
			    sc->sc_sae_inst[slot] == wanted[slot])
				continue;
			error = iwx_sae_key_cmd(sc, slot, NULL);
			if (error != 0)
				goto done;
			sc->sc_sae_keys &= ~(1 << slot);
			sc->sc_sae_inst[slot] = 0;
		}
	} else {
		iwx_sae_forget(sc);
		if (count != 0) {
			error = ENOTCONN;
			goto done;
		}
	}
	error = iwx_sae_sync_rx(sc);
	for (i = 0; error == 0 && i < count; i++) {
		if (epoch != ieee80211_sae_serial(ic) ||
		    generation != sc->sc_generation) {
			error = ESTALE;
			break;
		}
		slot = keys[i].id == IEEE80211_SAE_HW_PTK ? 0 : keys[i].id + 1;
		if (sc->sc_sae_keys & (1 << slot))
			continue;
		error = iwx_sae_key_cmd(sc, slot, &keys[i]);
		if (error == 0) {
			sc->sc_sae_keys |= 1 << slot;
			sc->sc_sae_inst[slot] = keys[i].instance;
		}
	}
done:
	if (error == 0 && (epoch != ieee80211_sae_serial(ic) ||
	    generation != sc->sc_generation))
		error = ESTALE;
	if (error == 0)
		sc->sc_sae_epoch = epoch;
	else if (IC2IFP(ic)->if_flags & IFF_RUNNING)
		task_add(sc->sc_initq, &sc->init_task);
	sc->sc_sae_replacing = false;
	iwx_tx_resume(sc);
	return error;
}

/*
 * TX disposition of a native SAE frame: 1 the firmware encrypts with the
 * pairwise key, 0 firmware encryption is disabled, -1 drop the frame.
 * The common owner selects it; the adapter adds its firmware key state.
 */
int
iwx_sae_tx(struct iwx_softc *sc, struct ieee80211_node *ni, struct mbuf *m)
{
	const uint8_t *fc = mtod(m, const uint8_t *);
	int result;

	if (sc->sc_sae_replacing)
		return -1;
	result = ieee80211_sae_hw_tx(&sc->sc_ic, ni, m);
	if (result < 0)
		return -1;
	if (result > 0) {
		/* The published set must have the pairwise key in firmware. */
		if (sc->sc_sae_epoch == 0 || sc->sc_sae_inst[0] == 0)
			return -1;
		return 1;
	}
	/* A protected frame never leaves with encryption disabled. */
	return (fc[1] & IEEE80211_FC1_PROTECTED) ? -1 : 0;
}

/*
 * Select who encrypts a frame.  Native SAE with a firmware TX profile:
 * the firmware does, and the host never runs software CCMP with the
 * pairwise key.  Otherwise: common software encryption, with firmware
 * encryption disabled.
 * Software encryption may move the 802.11 header.
 */
int
iwx_tx_crypto(struct iwx_softc *sc, struct ieee80211_node *ni, struct mbuf *m,
    uint16_t *flags)
{
	struct ieee80211com *ic = &sc->sc_ic;
	const uint8_t *fc = mtod(m, const uint8_t *);

	if (ieee80211_sae_active(ic) && iwx_sae_fw_tx(sc)) {
		switch (iwx_sae_tx(sc, ni, m)) {
		case 1:
			return 0;
		case 0:
			*flags |= IWX_TX_FLAGS_ENCRYPT_DIS;
			return 0;
		default:
			return ESTALE;
		}
	}
	if ((fc[1] & IEEE80211_FC1_PROTECTED) &&
	    ieee80211_crypto_encap(ic, ni, m) == NULL)
		return ENOBUFS;
	if (sc->sc_sae_replacing || !ieee80211_sae_tx_current(ic, ni, m))
		return ESTALE;
	*flags |= IWX_TX_FLAGS_ENCRYPT_DIS;
	return 0;
}

/* Aggregation queues need the owner's permission and the firmware key. */
int
iwx_agg_tx_allowed(struct iwx_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;

	if (sc->sc_sae_replacing || !ieee80211_sae_agg_tx_allowed(ic))
		return 0;
	return !ieee80211_sae_active(ic) ||
	    (sc->sc_sae_epoch != 0 && sc->sc_sae_inst[0] != 0);
}

/* Indexed by hw.iwx.sae_tx. */
static const struct ieee80211_sae_hw_ops iwx_sae_ops[] = {
	{ iwx_sae_fence, iwx_sae_replace,
	    IEEE80211_SAE_HW_KEEP_KEYS | IEEE80211_SAE_HW_NO_QOS_TX },
	{ iwx_sae_fence, iwx_sae_replace,
	    IEEE80211_SAE_HW_KEEP_KEYS | IEEE80211_SAE_HW_TX_DATA |
	    IEEE80211_SAE_HW_TX_MGMT | IEEE80211_SAE_HW_NO_QOS_TX },
	{ iwx_sae_fence, iwx_sae_replace,
	    IEEE80211_SAE_HW_KEEP_KEYS | IEEE80211_SAE_HW_TX_DATA |
	    IEEE80211_SAE_HW_TX_MGMT | IEEE80211_SAE_HW_TX_BA },
};

/*
 * Register the native SAE adapter with the selected TX profile.  The TX
 * owner of a pairwise key never changes during the life of that key: a
 * new profile replaces the adapter, which retires the session.
 */
void
iwx_sae_select(struct iwx_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	const struct ieee80211_sae_hw_ops *ops;
	int error;

	/*
	 * BZ MLD firmware can own TX with the selected profile.  Origin:
	 * EmberBSD (AI-assisted): AX210 and AX211 on the MVM API use the same
	 * RX descriptor and CCMP RX contract, with keys from ADD_STA_KEY.
	 * There the firmware keys are receive-only and TX stays in software.
	 */
	if (sc->sc_device_family == IWX_DEVICE_FAMILY_BZ &&
	    sc->sc_use_mld_api)
		ops = &iwx_sae_ops[atomic_load_relaxed(&iwx_sae_tx_mode)];
	else if (sc->sc_device_family == IWX_DEVICE_FAMILY_AX210 &&
	    !sc->sc_use_mld_api)
		ops = &iwx_sae_ops[0];
	else
		return;
	if (sc->sc_sae_ops == ops)
		return;
	ieee80211_sae_detach(ic);
	sc->sc_sae_ops = NULL;
	error = ieee80211_sae_attach_hw(ic, ops);
	if (error != 0) {
		printf("%s: native SAE/PMF unavailable (error %d)\n",
		    device_xname(sc->sc_dev), error);
		return;
	}
	sc->sc_sae_ops = ops;
}

#if defined(IWX_HT) /* iwx_set_key */

int
iwx_set_key(struct ieee80211com *ic, struct ieee80211_node *ni,
    struct ieee80211_key *k)
{
	struct iwx_softc *sc = ic->ic_softc;
	struct iwx_node *in = (void *)ni;
	struct iwx_setkey_task_arg *a;
	int err;

	if (k->k_cipher != IEEE80211_CIPHER_CCMP &&
	    (k->k_flags & IEEE80211_KEY_IGTK) == 0) {
		/* Fallback to software crypto for other ciphers. */
		err = ieee80211_set_key(ic, ni, k);
		if (!err && in != NULL && (k->k_flags & IEEE80211_KEY_GROUP))
			in->in_flags |= IWX_NODE_FLAG_HAVE_GROUP_KEY;
		return err;
	}

	if (sc->setkey_nkeys >= nitems(sc->setkey_arg))
		return ENOSPC;

	a = &sc->setkey_arg[sc->setkey_cur];
	a->sta_id = IWX_STATION_ID;
	a->ni = ni;
	a->k = k;
	sc->setkey_cur = (sc->setkey_cur + 1) % nitems(sc->setkey_arg);
	sc->setkey_nkeys++;
	iwx_add_task(sc, sc->sc_systq, &sc->setkey_task);
	return EBUSY;
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_mld_set_sta_key_cmd */

int
iwx_mld_set_sta_key_cmd(struct iwx_softc *sc, int sta_id,
    struct ieee80211_node *ni, struct ieee80211_key *k,
    int remove_key)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_sec_key_cmd cmd;
	uint32_t flags = IWX_SEC_KEY_FLAG_CIPHER_CCMP;
	int err;

	if (k->k_flags & IEEE80211_KEY_GROUP)
		flags |= IWX_SEC_KEY_FLAG_MCAST_KEY;
	else if (k->k_flags & IEEE80211_KEY_IGTK)
		flags |= IWX_SEC_KEY_FLAG_MCAST_KEY | IWX_SEC_KEY_FLAG_MFP;
	else if (ni->ni_flags & IEEE80211_NODE_MFP)
		flags |= IWX_SEC_KEY_FLAG_MFP;

	memset(&cmd, 0, sizeof(cmd));
	cmd.u.add.sta_mask = htole32(1 << sta_id);
	cmd.u.add.key_id = htole32(k->k_id);
	cmd.u.add.key_flags = htole32(flags);
	cmd.u.add.tx_seq = htole64(k->k_tsc);
	memcpy(cmd.u.add.key, k->k_key, k->k_len);
	if (remove_key)
		cmd.action = IWX_FW_CTXT_ACTION_REMOVE;
	else
		cmd.action = IWX_FW_CTXT_ACTION_ADD;

	err = iwx_send_cmd_pdu(sc,
	    IWX_WIDE_ID(IWX_DATA_PATH_GROUP, IWX_SEC_KEY_CMD),
	    remove_key ? IWX_CMD_ASYNC : 0, sizeof(cmd), &cmd);
	if (err) {
		if (remove_key)
			return err;

		IEEE80211_SEND_MGMT(ic, ni, IEEE80211_FC0_SUBTYPE_DEAUTH,
		    IEEE80211_REASON_AUTH_LEAVE);
		ieee80211_new_state(ic, IEEE80211_S_SCAN, -1);
		return err;
	}

	if (!remove_key) {
		if (k->k_flags & IEEE80211_KEY_GROUP)
			ic->ic_def_txkey = k->k_id;
		if (k->k_flags & IEEE80211_KEY_IGTK)
			ic->ic_igtk_kid = k->k_id;
	}

	return 0;
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_add_sta_key_cmd */

int
iwx_add_sta_key_cmd(struct iwx_softc *sc, int sta_id,
    struct ieee80211_node *ni, struct ieee80211_key *k)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_add_sta_key_cmd cmd;
	uint32_t status;
	int err;

	memset(&cmd, 0, sizeof(cmd));

	cmd.common.key_flags = htole16(IWX_STA_KEY_FLG_CCM |
	    IWX_STA_KEY_FLG_WEP_KEY_MAP |
	    ((k->k_id << IWX_STA_KEY_FLG_KEYID_POS) &
	    IWX_STA_KEY_FLG_KEYID_MSK));
	if (k->k_flags & IEEE80211_KEY_GROUP) {
		cmd.common.key_offset = 1;
		cmd.common.key_flags |= htole16(IWX_STA_KEY_MULTICAST);
	} else {
		cmd.common.key_offset = 0;
		if (ni->ni_flags & IEEE80211_NODE_MFP)
			cmd.common.key_flags |= htole16(IWX_STA_KEY_MFP);
	}

	memcpy(cmd.common.key, k->k_key, MIN(sizeof(cmd.common.key), k->k_len));
	cmd.common.sta_id = sta_id;

	cmd.transmit_seq_cnt = htole64(k->k_tsc);

	status = IWX_ADD_STA_SUCCESS;
	err = iwx_send_cmd_pdu_status(sc, IWX_ADD_STA_KEY, sizeof(cmd), &cmd,
	    &status);
	if (sc->sc_flags & IWX_FLAG_SHUTDOWN)
		return ECANCELED;
	if (!err && (status & IWX_ADD_STA_STATUS_MASK) != IWX_ADD_STA_SUCCESS)
		err = EIO;
	if (err) {
		IEEE80211_SEND_MGMT(ic, ni, IEEE80211_FC0_SUBTYPE_DEAUTH,
		    IEEE80211_REASON_AUTH_LEAVE);
		ieee80211_new_state(ic, IEEE80211_S_SCAN, -1);
		return err;
	}

	if (k->k_flags & IEEE80211_KEY_GROUP)
		ic->ic_def_txkey = k->k_id;

	return 0;
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_set_sta_igtk */

int
iwx_set_sta_igtk(struct iwx_softc *sc, int sta_id, struct ieee80211_node *ni,
    struct ieee80211_key *k, int remove_key)
{
	struct iwx_mgmt_mcast_key_cmd igtk_cmd = {};

	/* Verify key details match the required command's expectations. */
	if (k == &ni->ni_pairwise_key  ||
	    (k->k_id != 4 && k->k_id != 5 &&
	    k->k_id != 6 && k->k_id != 7) ||
	    /* TODO: Other ciphers for WPA3? */
	    k->k_cipher != IEEE80211_CIPHER_BIP)
		return EINVAL;

	if (!isset(sc->sc_enabled_capa,
	    IWX_UCODE_TLV_CAPA_MULTI_QUEUE_RX_SUPPORT) &&
	    k->k_cipher != IEEE80211_CIPHER_BIP)
		return EINVAL;

	igtk_cmd.key_id = htole32(k->k_id);
	igtk_cmd.sta_id = htole32(sta_id);

	if (remove_key) {
		igtk_cmd.ctrl_flags |= htole32(IWX_STA_KEY_NOT_VALID);
	} else {
		switch (k->k_cipher) {
		case IEEE80211_CIPHER_BIP:
			igtk_cmd.ctrl_flags |= htole32(IWX_STA_KEY_FLG_CCM);
			break;
		/* TODO: Other ciphers for WPA3? */
		default:
			return EINVAL;
		}

		memcpy(igtk_cmd.igtk, k->k_key, k->k_len);
		igtk_cmd.receive_seq_cnt = htole64(k->k_mgmt_rsc);
	}

	DPRINTF(("%s %sIGTK (%d) for sta %u\n",
	    remove_key ? "removing" : "installing",
	    k->k_id >= 6 ? "B" : "", k->k_id, sta_id));

	if (!isset(sc->sc_enabled_capa,
	    IWX_UCODE_TLV_CAPA_MULTI_QUEUE_RX_SUPPORT)) {
		struct iwx_mgmt_mcast_key_cmd_v1 igtk_cmd_v1 = {
			.ctrl_flags = igtk_cmd.ctrl_flags,
			.key_id = igtk_cmd.key_id,
			.sta_id = igtk_cmd.sta_id,
			.receive_seq_cnt = igtk_cmd.receive_seq_cnt
		};

		memcpy(igtk_cmd_v1.igtk, igtk_cmd.igtk,
		       sizeof(igtk_cmd_v1.igtk));
		return iwx_send_cmd_pdu(sc, IWX_MGMT_MCAST_KEY,
		    remove_key ? IWX_CMD_ASYNC : 0,
		    sizeof(igtk_cmd_v1), &igtk_cmd_v1);
	}

	return iwx_send_cmd_pdu(sc, IWX_MGMT_MCAST_KEY,
	    remove_key ? IWX_CMD_ASYNC : 0, sizeof(igtk_cmd), &igtk_cmd);
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_add_sta_key */

int
iwx_add_sta_key(struct iwx_softc *sc, int sta_id, struct ieee80211_node *ni,
    struct ieee80211_key *k)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_node *in = (void *)ni;
	int want_keymask = (IWX_NODE_FLAG_HAVE_PAIRWISE_KEY |
	    IWX_NODE_FLAG_HAVE_GROUP_KEY);
	uint8_t sec_key_ver;
	int err;

	if (ni->ni_flags & IEEE80211_NODE_MFP)
		want_keymask |= IWX_NODE_FLAG_HAVE_INTEGRITY_GROUP_KEY;

	/*
	 * Keys are stored in 'ni' so 'k' is valid if 'ni' is valid.
	 * Currently we only implement station mode where 'ni' is always
	 * ic->ic_bss so there is no need to validate arguments beyond this:
	 */
	KASSERT(ni == ic->ic_bss);

	sec_key_ver = iwx_lookup_cmd_ver(sc, IWX_DATA_PATH_GROUP,
	    IWX_SEC_KEY_CMD);
	if (sec_key_ver != 0 && sec_key_ver != IWX_FW_CMD_VER_UNKNOWN)
		err = iwx_mld_set_sta_key_cmd(sc, sta_id, ni, k, 0);
	else if (k->k_flags & IEEE80211_KEY_IGTK)
		err = iwx_set_sta_igtk(sc, sta_id, ni, k, 0);
	else
		err = iwx_add_sta_key_cmd(sc, sta_id, ni, k);
	if (err)
		return err;

	if (k->k_flags & IEEE80211_KEY_IGTK) {
		in->in_flags |= IWX_NODE_FLAG_HAVE_INTEGRITY_GROUP_KEY;
		ic->ic_igtk_kid = k->k_id;
	} else if (k->k_flags & IEEE80211_KEY_GROUP) {
		in->in_flags |= IWX_NODE_FLAG_HAVE_GROUP_KEY;
		ic->ic_def_txkey = k->k_id;
	} else
		in->in_flags |= IWX_NODE_FLAG_HAVE_PAIRWISE_KEY;

	if ((in->in_flags & want_keymask) == want_keymask) {
		DPRINTF(("marking port %s valid\n",
		    ether_sprintf(ni->ni_macaddr)));
		if (ni->ni_flags & IEEE80211_NODE_MFP)
			ni->ni_flags |= IEEE80211_NODE_TXMGMTPROT;
		ni->ni_port_valid = 1;
		ieee80211_set_link_state(ic, LINK_STATE_UP);
	}

	return 0;
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_setkey_task */

void
iwx_setkey_task(void *arg)
{
	struct iwx_softc *sc = arg;
	struct iwx_setkey_task_arg *a;
	int err = 0, s = splnet();

	while (sc->setkey_nkeys > 0) {
		if (err || (sc->sc_flags & IWX_FLAG_SHUTDOWN))
			break;
		a = &sc->setkey_arg[sc->setkey_tail];
		err = iwx_add_sta_key(sc, a->sta_id, a->ni, a->k);
		a->sta_id = 0;
		a->ni = NULL;
		a->k = NULL;
		sc->setkey_tail = (sc->setkey_tail + 1) %
		    nitems(sc->setkey_arg);
		sc->setkey_nkeys--;
	}

	refcnt_rele_wake(&sc->task_refs);
	splx(s);
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_delete_key */

void
iwx_delete_key(struct ieee80211com *ic, struct ieee80211_node *ni,
    struct ieee80211_key *k)
{
	struct iwx_softc *sc = ic->ic_softc;
	struct iwx_add_sta_key_cmd cmd;
	uint8_t sec_key_ver;

	if (k->k_cipher != IEEE80211_CIPHER_CCMP &&
	    (k->k_flags & IEEE80211_KEY_IGTK) == 0) {
		/* Fallback to software crypto for other ciphers. */
                ieee80211_delete_key(ic, ni, k);
		return;
	}

	if ((sc->sc_flags & IWX_FLAG_STA_ACTIVE) == 0)
		return;

	sec_key_ver = iwx_lookup_cmd_ver(sc, IWX_DATA_PATH_GROUP,
	    IWX_SEC_KEY_CMD);
	if (sec_key_ver != 0 && sec_key_ver != IWX_FW_CMD_VER_UNKNOWN) {
		iwx_mld_set_sta_key_cmd(sc, IWX_STATION_ID, ni, k, 1);
		return;
	}

	if (k->k_flags & IEEE80211_KEY_IGTK) {
		iwx_set_sta_igtk(sc, IWX_STATION_ID, ni, k, 1);
		return;
	}

	memset(&cmd, 0, sizeof(cmd));

	cmd.common.key_flags = htole16(IWX_STA_KEY_NOT_VALID |
	    IWX_STA_KEY_FLG_NO_ENC | IWX_STA_KEY_FLG_WEP_KEY_MAP |
	    ((k->k_id << IWX_STA_KEY_FLG_KEYID_POS) &
	    IWX_STA_KEY_FLG_KEYID_MSK));
	memcpy(cmd.common.key, k->k_key, MIN(sizeof(cmd.common.key), k->k_len));
	if (k->k_flags & IEEE80211_KEY_GROUP)
		cmd.common.key_offset = 1;
	else
		cmd.common.key_offset = 0;
	cmd.common.sta_id = IWX_STATION_ID;

	iwx_send_cmd_pdu(sc, IWX_ADD_STA_KEY, IWX_CMD_ASYNC, sizeof(cmd), &cmd);
}
#endif /* IWX_HT */

int
iwx_media_change(struct ifnet *ifp)
{
	int err;

	err = ieee80211_media_change(ifp);
	if (err != ENETRESET)
		return err;

	if ((ifp->if_flags & (IFF_UP | IFF_RUNNING)) ==
	    (IFF_UP | IFF_RUNNING)) {
		struct iwx_softc *sc = ifp->if_softc;

		iwx_stop(ifp, 1);
		err = iwx_init(ifp);
		if (err)
			iwx_restart_later(sc, err, 0);
	}
	return err;
}

/*
 * net80211 has no HT or VHT mode and would report the first legacy rate
 * ("OFDM6 mode 11a") for a link the firmware runs at VHT rates.  Report
 * the mode negotiated by iwx_ht_setup_node() instead.
 */
void
iwx_media_status(struct ifnet *ifp, struct ifmediareq *imr)
{
	struct iwx_softc *sc = ifp->if_softc;
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_node *in = (struct iwx_node *)ic->ic_bss;
	int m;

	ieee80211_media_status(ifp, imr);
	if (ic->ic_opmode != IEEE80211_M_STA ||
	    ic->ic_state != IEEE80211_S_RUN || in == NULL || !in->in_ht ||
	    in->in_ni.ni_chan == IEEE80211_CHAN_ANYC)
		return;
	m = iwx_ht_media(in->in_htt.mode,
	    IEEE80211_IS_CHAN_5GHZ(in->in_ni.ni_chan));
	if (m != 0)
		imr->ifm_active =
		    (imr->ifm_active & ~(IFM_TMASK | IFM_MMASK)) | m;
}

void
iwx_newstate_task(void *psc)
{
	struct iwx_softc *sc = (struct iwx_softc *)psc;
	struct ieee80211com *ic = &sc->sc_ic;
	enum ieee80211_state nstate = sc->ns_nstate;
	enum ieee80211_state ostate = ic->ic_state;
	int arg = sc->ns_arg;
	uint64_t serial = sc->sc_ns_sae_serial;
	int err = 0, join, s = splnet();

	if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) ||
	    serial != ieee80211_sae_serial(ic)) {
		/* iwx_stop() is waiting for us. */
		refcnt_rele_wake(&sc->task_refs);
		splx(s);
		return;
	}

	/* Another BSS was joined: ic_bss is its node already. */
	join = iwx_bss_joined(sc);

	if (ostate == IEEE80211_S_SCAN) {
		if (nstate == ostate) {
			if (sc->sc_flags & IWX_FLAG_SCANNING) {
				refcnt_rele_wake(&sc->task_refs);
				splx(s);
				return;
			}
			/* Firmware is no longer scanning. Do another scan. */
			goto next_scan;
		}
	}

	if (nstate <= ostate) {
		switch (ostate) {
		case IEEE80211_S_RUN:
			/*
			 * With native SAE the keys of the BSS being left
			 * live in the firmware under an owner of their own:
			 * a join of another BSS is not taken down in place
			 * then.  Nor is anything while a scan is in flight.
			 */
			switch (iwx_ht_leave_run(nstate == IEEE80211_S_INIT,
			    join && ieee80211_sae_active(ic),
			    (sc->sc_flags & IWX_FLAG_BGSCAN) != 0)) {
			case IWX_HT_LEAVE_JOIN:
				printf("%s: asked to join another BSS while "
				    "associated with SAE, restarting\n",
				    device_xname(sc->sc_dev));
				err = EBUSY;
				goto out;
			case IWX_HT_LEAVE_SCAN:
				printf("%s: leaving the BSS during a scan, "
				    "restarting\n", device_xname(sc->sc_dev));
				err = EBUSY;
				goto out;
			default:
				break;
			}
			iwx_leave_notify(sc, nstate == IEEE80211_S_INIT);
			err = iwx_run_stop(sc);
			if (err)
				goto out;
			/* FALLTHROUGH */
		case IEEE80211_S_ASSOC:
		case IEEE80211_S_AUTH:
			if (nstate <= IEEE80211_S_AUTH) {
				err = iwx_deauth(sc);
				if (err)
					goto out;
			}
			/* FALLTHROUGH */
		case IEEE80211_S_SCAN:
		case IEEE80211_S_INIT:
			break;
		}

		/* Die now if iwx_stop() was called while we were sleeping. */
		if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) ||
		    serial != ieee80211_sae_serial(ic)) {
			refcnt_rele_wake(&sc->task_refs);
			splx(s);
			return;
		}

		/*
		 * Once its contexts are gone the node owns nothing.  For a
		 * BSS left by a join net80211 has not cleaned up either.
		 */
		if ((sc->sc_flags & (IWX_FLAG_STA_ACTIVE |
		    IWX_FLAG_BINDING_ACTIVE | IWX_FLAG_MAC_ACTIVE |
		    IWX_FLAG_PHY_ACTIVE)) == 0)
			iwx_bss_disown(sc, join);
	}

	/*
	 * net80211 can leave a BSS without asking: before a scan it sets its
	 * own state back by hand, and the teardown above does not happen.
	 * The contexts made for that BSS, by an association or by the
	 * authentication the driver starts again after a deauthentication,
	 * are then still in the firmware.  A scan has no use for them, and
	 * the firmware fails when an authentication adds them again.
	 */
	if ((nstate == IEEE80211_S_SCAN || nstate == IEEE80211_S_AUTH) &&
	    (sc->sc_flags & (IWX_FLAG_STA_ACTIVE | IWX_FLAG_BINDING_ACTIVE |
	    IWX_FLAG_MAC_ACTIVE | IWX_FLAG_PHY_ACTIVE))) {
		if (sc->sc_fw_assoc)
			err = iwx_run_stop(sc);
		if (err == 0)
			err = iwx_deauth(sc);
		if (err)
			goto out;
		if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) ||
		    serial != ieee80211_sae_serial(ic)) {
			refcnt_rele_wake(&sc->task_refs);
			splx(s);
			return;
		}
		iwx_bss_disown(sc, 0);
	}

	switch (nstate) {
	case IEEE80211_S_INIT:
		break;

	case IEEE80211_S_SCAN:
		/*
		 * iwx_scan() sets the state itself, and net80211 does not
		 * see the BSS being left: tell user space that it is gone.
		 * The teardown slept: another request can own ic_bss now.
		 */
		if (ostate == IEEE80211_S_RUN && !join &&
		    ic->ic_state == IEEE80211_S_RUN &&
		    sc->ns_nstate == nstate &&
		    ic->ic_opmode == IEEE80211_M_STA)
			ieee80211_sta_leave(ic, ic->ic_bss);
next_scan:
		err = iwx_scan(sc);
		if (err)
			break;
		refcnt_rele_wake(&sc->task_refs);
		splx(s);
		return;

	case IEEE80211_S_AUTH:
		err = iwx_auth(sc);
		break;

	case IEEE80211_S_ASSOC:
		break;

	case IEEE80211_S_RUN:
		err = iwx_run(sc);
		break;
	}

out:
	if (serial != ieee80211_sae_serial(ic))
		err = ESTALE;
	if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) == 0) {
		if (err) {
			ieee80211_sae_retire(ic);
			task_add(sc->sc_initq, &sc->init_task);
		} else {
			/*
			 * net80211 sends the first authentication frame only
			 * on the way up from a scan.  A join, of another BSS
			 * or of this one again, arrives from a later state
			 * with no frame behind it and nothing to send.  The
			 * association is gone by now: start as from a scan.
			 */
			if (nstate == IEEE80211_S_AUTH && arg == -1 &&
			    ostate >= IEEE80211_S_AUTH &&
			    !ieee80211_sae_active(ic))
				ic->ic_state = IEEE80211_S_SCAN;
			sc->sc_newstate(ic, nstate, arg);
			if (nstate == IEEE80211_S_RUN)
				iwx_tx_resume(sc);
		}
	}
	refcnt_rele_wake(&sc->task_refs);
	splx(s);
}

int
iwx_newstate(struct ieee80211com *ic, enum ieee80211_state nstate, int arg)
{
	struct ifnet *ifp = IC2IFP(ic);
	struct iwx_softc *sc = ifp->if_softc;

	/*
	 * The request retires a native SAE session, and the pairwise key
	 * with it.  The AP takes the frame only under that key: an AP that
	 * hears nothing keeps the association and refuses the next one
	 * until its SA Query times out.
	 */
	if (nstate == IEEE80211_S_RUN)
		sc->sc_leave_sent = 0;
	else if (nstate == IEEE80211_S_INIT &&
	    sc->ns_nstate == IEEE80211_S_RUN &&
	    ieee80211_sae_active(ic) && iwx_leave_send(sc, 1))
		sc->sc_leave_sent = 1;
	ieee80211_sae_state_request(ic, nstate);

	/*
	 * Prevent attempts to transition towards the same state, unless
	 * we are scanning in which case a SCAN -> SCAN transition
	 * triggers another scan iteration. And AUTH -> AUTH is needed
	 * to support band-steering.
	 */
	if (sc->ns_nstate == nstate && nstate != IEEE80211_S_SCAN &&
	    nstate != IEEE80211_S_AUTH)
		return 0;

	if (ic->ic_state == IEEE80211_S_RUN) {
#if defined(IWX_HT)
	iwx_del_task(sc, sc->sc_systq, &sc->ba_task);
	iwx_del_task(sc, sc->sc_systq, &sc->setkey_task);
	iwx_del_task(sc, sc->sc_systq, &sc->bgscan_done_task);
#endif
	iwx_del_task(sc, sc->sc_systq, &sc->mac_ctxt_task);
	iwx_del_task(sc, sc->sc_systq, &sc->phy_ctxt_task);
	iwx_del_task(sc, sc->sc_systq, &sc->csa_task);
	iwx_del_task(sc, sc->sc_systq, &sc->scan_assoc_task);
	iwx_csa_clear(sc);
	}

	sc->ns_nstate = nstate;
	sc->ns_arg = arg;
	sc->sc_ns_sae_serial = ieee80211_sae_serial(ic);

	iwx_add_task(sc, sc->sc_nswq, &sc->newstate_task);

	return 0;
}

void
iwx_endscan(struct iwx_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	int assoc;

	if ((sc->sc_flags & (IWX_FLAG_SCANNING | IWX_FLAG_BGSCAN)) == 0)
		return;

	/*
	 * A scan while associated ends with the news that the results are
	 * ready.  ieee80211_end_scan() is for a scan by net80211: it would
	 * pick a BSS and join it.
	 */
	assoc = (sc->sc_flags & IWX_FLAG_BGSCAN) &&
	    ic->ic_opmode == IEEE80211_M_STA &&
	    ic->ic_state == IEEE80211_S_RUN;
	sc->sc_flags &= ~(IWX_FLAG_SCANNING | IWX_FLAG_BGSCAN);
	timeout_del(&sc->sc_scan_assoc_to);
	if (assoc)
		ieee80211_notify_scan_done(ic);
	else
		ieee80211_end_scan(ic);
}

/*
 * Aging and idle timeouts for the different possible scenarios
 * in default configuration
 */
static const uint32_t
iwx_sf_full_timeout_def[IWX_SF_NUM_SCENARIO][IWX_SF_NUM_TIMEOUT_TYPES] = {
	{
		htole32(IWX_SF_SINGLE_UNICAST_AGING_TIMER_DEF),
		htole32(IWX_SF_SINGLE_UNICAST_IDLE_TIMER_DEF)
	},
	{
		htole32(IWX_SF_AGG_UNICAST_AGING_TIMER_DEF),
		htole32(IWX_SF_AGG_UNICAST_IDLE_TIMER_DEF)
	},
	{
		htole32(IWX_SF_MCAST_AGING_TIMER_DEF),
		htole32(IWX_SF_MCAST_IDLE_TIMER_DEF)
	},
	{
		htole32(IWX_SF_BA_AGING_TIMER_DEF),
		htole32(IWX_SF_BA_IDLE_TIMER_DEF)
	},
	{
		htole32(IWX_SF_TX_RE_AGING_TIMER_DEF),
		htole32(IWX_SF_TX_RE_IDLE_TIMER_DEF)
	},
};

/*
 * Aging and idle timeouts for the different possible scenarios
 * in single BSS MAC configuration.
 */
static const uint32_t
iwx_sf_full_timeout[IWX_SF_NUM_SCENARIO][IWX_SF_NUM_TIMEOUT_TYPES] = {
	{
		htole32(IWX_SF_SINGLE_UNICAST_AGING_TIMER),
		htole32(IWX_SF_SINGLE_UNICAST_IDLE_TIMER)
	},
	{
		htole32(IWX_SF_AGG_UNICAST_AGING_TIMER),
		htole32(IWX_SF_AGG_UNICAST_IDLE_TIMER)
	},
	{
		htole32(IWX_SF_MCAST_AGING_TIMER),
		htole32(IWX_SF_MCAST_IDLE_TIMER)
	},
	{
		htole32(IWX_SF_BA_AGING_TIMER),
		htole32(IWX_SF_BA_IDLE_TIMER)
	},
	{
		htole32(IWX_SF_TX_RE_AGING_TIMER),
		htole32(IWX_SF_TX_RE_IDLE_TIMER)
	},
};

void
iwx_fill_sf_command(struct iwx_softc *sc, struct iwx_sf_cfg_cmd *sf_cmd,
    struct ieee80211_node *ni)
{
	int i, j, watermark;

	sf_cmd->watermark[IWX_SF_LONG_DELAY_ON] = htole32(IWX_SF_W_MARK_SCAN);

	/*
	 * If we are in association flow - check antenna configuration
	 * capabilities of the AP station, and choose the watermark accordingly.
	 */
	if (ni) {
		{
			watermark = IWX_SF_W_MARK_LEGACY;
		}
	/* default watermark value for unassociated mode. */
	} else {
		watermark = IWX_SF_W_MARK_MIMO2;
	}
	sf_cmd->watermark[IWX_SF_FULL_ON] = htole32(watermark);

	for (i = 0; i < IWX_SF_NUM_SCENARIO; i++) {
		for (j = 0; j < IWX_SF_NUM_TIMEOUT_TYPES; j++) {
			sf_cmd->long_delay_timeouts[i][j] =
					htole32(IWX_SF_LONG_DELAY_AGING_TIMER);
		}
	}

	if (ni) {
		memcpy(sf_cmd->full_on_timeouts, iwx_sf_full_timeout,
		       sizeof(iwx_sf_full_timeout));
	} else {
		memcpy(sf_cmd->full_on_timeouts, iwx_sf_full_timeout_def,
		       sizeof(iwx_sf_full_timeout_def));
	}

}

int
iwx_sf_config(struct iwx_softc *sc, int new_state)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_sf_cfg_cmd sf_cmd = {
		.state = htole32(new_state),
	};
	int err = 0;

	if (isset(sc->sc_ucode_api, IWX_UCODE_TLV_API_SMART_FIFO_OFFLOAD))
		return 0;

	switch (new_state) {
	case IWX_SF_UNINIT:
	case IWX_SF_INIT_OFF:
		iwx_fill_sf_command(sc, &sf_cmd, NULL);
		break;
	case IWX_SF_FULL_ON:
		iwx_fill_sf_command(sc, &sf_cmd, ic->ic_bss);
		break;
	default:
		return EINVAL;
	}

	err = iwx_send_cmd_pdu(sc, IWX_REPLY_SF_CFG_CMD, IWX_CMD_ASYNC,
				   sizeof(sf_cmd), &sf_cmd);
	return err;
}

int
iwx_send_bt_init_conf(struct iwx_softc *sc)
{
	struct iwx_bt_coex_cmd bt_cmd;

	bt_cmd.mode = htole32(IWX_BT_COEX_WIFI);
	bt_cmd.enabled_modules = 0;

	return iwx_send_cmd_pdu(sc, IWX_BT_CONFIG, 0, sizeof(bt_cmd),
	    &bt_cmd);
}

int
iwx_send_soc_conf(struct iwx_softc *sc)
{
	struct iwx_soc_configuration_cmd cmd;
	int err;
	uint32_t cmd_id, flags = 0;

	memset(&cmd, 0, sizeof(cmd));

	/*
	 * In VER_1 of this command, the discrete value is considered
	 * an integer; In VER_2, it's a bitmask.  Since we have only 2
	 * values in VER_1, this is backwards-compatible with VER_2,
	 * as long as we don't set any other flag bits.
	 */
	if (!sc->sc_integrated) { /* VER_1 */
		flags = IWX_SOC_CONFIG_CMD_FLAGS_DISCRETE;
	} else { /* VER_2 */
		uint8_t scan_cmd_ver;
		if (sc->sc_ltr_delay != IWX_SOC_FLAGS_LTR_APPLY_DELAY_NONE)
			flags |= (sc->sc_ltr_delay &
			    IWX_SOC_FLAGS_LTR_APPLY_DELAY_MASK);
		scan_cmd_ver = iwx_lookup_cmd_ver(sc, IWX_LONG_GROUP,
		    IWX_SCAN_REQ_UMAC);
		if (scan_cmd_ver != IWX_FW_CMD_VER_UNKNOWN &&
		    scan_cmd_ver >= 2 && sc->sc_low_latency_xtal)
			flags |= IWX_SOC_CONFIG_CMD_FLAGS_LOW_LATENCY;
	}
	cmd.flags = htole32(flags);

	cmd.latency = htole32(sc->sc_xtal_latency);

	cmd_id = iwx_cmd_id(IWX_SOC_CONFIGURATION_CMD, IWX_SYSTEM_GROUP, 0);
	err = iwx_send_cmd_pdu(sc, cmd_id, 0, sizeof(cmd), &cmd);
	if (err)
		printf("%s: failed to set soc latency: %d\n", device_xname(sc->sc_dev), err);
	return err;
}

/*
 * Regulatory country sent with MCC_UPDATE for LAR, "ZZ" (world) by default;
 * override with "modload -s mcc=RU if_iwx.kmod".  On the tested BE200 the
 * firmware kept every 5 GHz channel passive with either value.
 */
static char iwx_mcc[3] = "ZZ";

int
iwx_send_update_mcc_cmd(struct iwx_softc *sc, const char *alpha2)
{
	struct iwx_mcc_update_cmd mcc_cmd;
	struct iwx_host_cmd hcmd = {
		.id = IWX_MCC_UPDATE_CMD,
		.flags = IWX_CMD_WANT_RESP,
		.data = { &mcc_cmd },
	};
	struct iwx_rx_packet *pkt;
	size_t resp_len;
	int err, resp_version;

	resp_version = iwx_lookup_notif_ver(sc, IWX_LONG_GROUP,
	    IWX_MCC_UPDATE_CMD);
	if (resp_version > 8) {
		printf("%s: unsupported MCC update command response "
		    "version %d\n", device_xname(sc->sc_dev), resp_version);
		return ENOTSUP;
	}

	memset(&mcc_cmd, 0, sizeof(mcc_cmd));
	mcc_cmd.mcc = htole16(alpha2[0] << 8 | alpha2[1]);
	if (isset(sc->sc_ucode_api, IWX_UCODE_TLV_API_WIFI_MCC_UPDATE) ||
	    isset(sc->sc_enabled_capa, IWX_UCODE_TLV_CAPA_LAR_MULTI_MCC))
		mcc_cmd.source_id = IWX_MCC_SOURCE_GET_CURRENT;
	else
		mcc_cmd.source_id = IWX_MCC_SOURCE_OLD_FW;

	hcmd.len[0] = sizeof(struct iwx_mcc_update_cmd);
	hcmd.resp_pkt_len = IWX_CMD_RESP_MAX;

	err = iwx_send_cmd(sc, &hcmd);
	if (err)
		return err;

	pkt = hcmd.resp_pkt;
	if (!pkt || (pkt->hdr.flags & IWX_CMD_FAILED_MSK)) {
		err = EIO;
		goto out;
	}

	resp_len = iwx_rx_packet_payload_len(pkt);

	if (resp_version == 8) {
		struct iwx_mcc_update_resp_v8 *resp;

		if (resp_len < sizeof(*resp)) {
			err = EIO;
			goto out;
		}
		resp = (void *)pkt->data;
		if (resp_len != sizeof(*resp) +
		    le32toh(resp->n_channels) * sizeof(resp->channels[0])) {
			err = EIO;
			goto out;
		}
		/*
		 * What the firmware allows in this country: the capability
		 * word carries the 11ax/11be and 320 MHz permissions, and
		 * the channels past 5 GHz are the 6 GHz band.
		 */
		{
			uint32_t i, n = le32toh(resp->n_channels), n6 = 0;

			for (i = IWX_NUM_2GHZ_CHANNELS + IWX_NUM_5GHZ_CHANNELS;
			    i < n; i++)
				if (le32toh(resp->channels[i]) &
				    IWX_NVM_CHANNEL_VALID)
					n6++;
			printf("%s: MCC %c%c status %u cap 0x%08x geo 0x%04x, "
			    "%u channels, %u valid in 6 GHz\n",
			    device_xname(sc->sc_dev),
			    (le16toh(resp->mcc) >> 8) & 0xff,
			    le16toh(resp->mcc) & 0xff, le32toh(resp->status),
			    le32toh(resp->cap), le16toh(resp->geo_info), n, n6);
			sc->sc_11ax_disabled = (le32toh(resp->cap) &
			    IWX_MCC_CAP_V8_11AX_DISABLED) != 0;
			sc->sc_11be_disabled = (le32toh(resp->cap) &
			    IWX_MCC_CAP_V8_11BE_DISABLED) != 0;
		}
		/* Update channel map and our scan configuration. */
		iwx_init_channel_map(sc, NULL, resp->channels,
		    le32toh(resp->n_channels));
	} else if (isset(sc->sc_enabled_capa,
	    IWX_UCODE_TLV_CAPA_MCC_UPDATE_11AX_SUPPORT)) {
		struct iwx_mcc_update_resp_v4 *resp;

		if (resp_len < sizeof(*resp)) {
			err = EIO;
			goto out;
		}

		resp = (void *)pkt->data;
		if (resp_len != sizeof(*resp) +
		    resp->n_channels * sizeof(resp->channels[0])) {
			err = EIO;
			goto out;
		}

		DPRINTF(("MCC status=0x%x mcc=0x%x cap=0x%x time=0x%x "
		    "geo_info=0x%x source_id=0x%d n_channels=%u\n",
		    resp->status, resp->mcc, resp->cap, resp->time,
		    resp->geo_info, resp->source_id, resp->n_channels));

		/* Update channel map and our scan configuration. */
		iwx_init_channel_map(sc, NULL, resp->channels,
		    resp->n_channels);
	} else {
		struct iwx_mcc_update_resp *resp;

		if (resp_len < sizeof(*resp)) {
			err = EIO;
			goto out;
		}
		resp = (void *)pkt->data;
		if (resp_len != sizeof(*resp) +
		    resp->n_channels * sizeof(resp->channels[0])) {
			err = EIO;
			goto out;
		}

		DPRINTF(("MCC status=0x%x mcc=0x%x cap=0x%x time=0x%x "
		    "geo_info=0x%x source_id=0x%d n_channels=%u\n",
		    resp->status, resp->mcc, resp->cap, resp->time,
		    resp->geo_info, resp->source_id, resp->n_channels));

		/* Update channel map and our scan configuration. */
		iwx_init_channel_map(sc, NULL, resp->channels,
		    resp->n_channels);
	}

out:
	iwx_free_resp(sc, &hcmd);

	return err;
}

int
iwx_send_temp_report_ths_cmd(struct iwx_softc *sc)
{
	struct iwx_temp_report_ths_cmd cmd;
	int err;

	/*
	 * In order to give responsibility for critical-temperature-kill
	 * and TX backoff to FW we need to send an empty temperature
	 * reporting command at init time.
	 */
	memset(&cmd, 0, sizeof(cmd));

	err = iwx_send_cmd_pdu(sc,
	    IWX_WIDE_ID(IWX_PHY_OPS_GROUP, IWX_TEMP_REPORTING_THRESHOLDS_CMD),
	    0, sizeof(cmd), &cmd);
	if (err)
		printf("%s: TEMP_REPORT_THS_CMD command failed (error %d)\n",
		    device_xname(sc->sc_dev), err);

	return err;
}

int
iwx_init_hw(struct iwx_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	int err, i;

	err = iwx_run_init_mvm_ucode(sc, 0);
	if (err)
		return err;

	if (!iwx_nic_lock(sc))
		return EBUSY;

	err = iwx_send_tx_ant_cfg(sc, iwx_fw_valid_tx_ant(sc));
	if (err) {
		printf("%s: could not init tx ant config (error %d)\n",
		    device_xname(sc->sc_dev), err);
		goto err;
	}

	if (sc->sc_tx_with_siso_diversity) {
		err = iwx_send_phy_cfg_cmd(sc);
		if (err) {
			printf("%s: could not send phy config (error %d)\n",
			    device_xname(sc->sc_dev), err);
			goto err;
		}
	}

	err = iwx_send_bt_init_conf(sc);
	if (err) {
		printf("%s: could not init bt coex (error %d)\n",
		    device_xname(sc->sc_dev), err);
		return err;
	}

	err = iwx_send_soc_conf(sc);
	if (err)
		return err;

	if (isset(sc->sc_enabled_capa, IWX_UCODE_TLV_CAPA_DQA_SUPPORT)) {
		err = iwx_send_dqa_cmd(sc);
		if (err)
			return err;
	}

	for (i = 0; i < IWX_NUM_PHY_CTX; i++) {
		/*
		 * The channel used here isn't relevant as it's
		 * going to be overwritten in the other flows.
		 * For now use the first channel we have.
		 */
		sc->sc_phyctxt[i].id = i;
		sc->sc_phyctxt[i].channel = &ic->ic_channels[1];
	}

	err = iwx_config_ltr(sc);
	if (err) {
		printf("%s: PCIe LTR configuration failed (error %d)\n",
		    device_xname(sc->sc_dev), err);
	}

	if (isset(sc->sc_enabled_capa, IWX_UCODE_TLV_CAPA_CT_KILL_BY_FW)) {
		err = iwx_send_temp_report_ths_cmd(sc);
		if (err)
			goto err;
	}

	err = iwx_set_pslevel(sc, 0,
	    (ic->ic_flags & IEEE80211_F_PMGTON) ? 3 : 0, 0);
	if (err) {
		printf("%s: could not send power command (error %d)\n",
		    device_xname(sc->sc_dev), err);
		goto err;
	}

	if (sc->sc_nvm.lar_enabled) {
		err = iwx_send_update_mcc_cmd(sc, iwx_mcc);
		if (!err)
			memcpy(sc->sc_mcc_cur, iwx_mcc, sizeof(sc->sc_mcc_cur));
		if (err) {
			printf("%s: could not init LAR (error %d)\n",
			    device_xname(sc->sc_dev), err);
			goto err;
		}
	}

	err = iwx_config_umac_scan_reduced(sc);
	if (err) {
		printf("%s: could not configure scan (error %d)\n",
		    device_xname(sc->sc_dev), err);
		goto err;
	}

	err = iwx_disable_beacon_filter(sc);
	if (err) {
		printf("%s: could not disable beacon filter (error %d)\n",
		    device_xname(sc->sc_dev), err);
		goto err;
	}

err:
	iwx_nic_unlock(sc);
	return err;
}

/* Allow multicast from our BSSID. */
int
iwx_allow_mcast(struct iwx_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_node *in = (void *)ic->ic_bss;
	struct iwx_mcast_filter_cmd *cmd;
	size_t size;
	int err;

	size = roundup(sizeof(*cmd), 4);
	cmd = malloc(size, M_DEVBUF, M_NOWAIT | M_ZERO);
	if (cmd == NULL)
		return ENOMEM;
	cmd->filter_own = 1;
	cmd->port_id = 0;
	cmd->count = 0;
	cmd->pass_all = 1;
	IEEE80211_ADDR_COPY(cmd->bssid, in->in_macaddr);

	err = iwx_send_cmd_pdu(sc, IWX_MCAST_FILTER_CMD,
	    0, size, cmd);
	iwx_free(cmd, M_DEVBUF, size);
	return err;
}

/* A start failed before the interface ran: let its tasks finish. */
void
iwx_init_abort(struct iwx_softc *sc)
{
	sc->sc_flags |= IWX_FLAG_SHUTDOWN;
	refcnt_finalize(&sc->task_refs, "iwxabort");
	sc->sc_flags &= ~IWX_FLAG_SHUTDOWN;
}

int
iwx_init(struct ifnet *ifp)
{
	struct iwx_softc *sc = ifp->if_softc;
	struct ieee80211com *ic = &sc->sc_ic;
	int err, generation;

	rw_assert_wrlock(&sc->ioctl_rwl);

	/*
	 * The firmware sends notifications, and they queue tasks, before the
	 * interface runs: count these too, after those queued while stopped,
	 * which have nothing to do any more.
	 */
	sc->sc_flags |= IWX_FLAG_SHUTDOWN;
	while (!(ifp->if_flags & IFF_RUNNING) && sc->task_refs.r_refs != 0)
		tsleep(&sc->task_refs, 0, "iwxtask", hz / 10);
	sc->sc_flags &= ~IWX_FLAG_SHUTDOWN;
	refcnt_init(&sc->task_refs);

	sc->sc_fw_err = false;
	generation = ++sc->sc_generation;

	err = iwx_preinit(sc);
	if (err)
		goto fail;

	/* The interface was stopped: no native SAE session is in use. */
	iwx_sae_select(sc);

	err = iwx_start_hw(sc);
	if (err) {
		printf("%s: could not initialize hardware\n", device_xname(sc->sc_dev));
		goto fail;
	}

	err = iwx_init_hw(sc);
	if (err) {
		iwx_fw_err_report(sc);
		iwx_init_abort(sc);
		if (generation == sc->sc_generation)
			iwx_stop_device(sc);
		return err;
	}

#if defined(IWX_HT)
	if (sc->sc_nvm.sku_cap_11n_enable)
		iwx_setup_ht_rates(sc);
	if (sc->sc_nvm.sku_cap_11ac_enable)
		iwx_setup_vht_rates(sc);
#endif

	ifp->if_flags &= ~IFF_OACTIVE;
	ifp->if_flags |= IFF_RUNNING;
	timeout_del(&sc->sc_restart_to);

	if (ic->ic_opmode == IEEE80211_M_MONITOR) {
		ic->ic_bss->ni_chan = ic->ic_ibss_chan;
		ieee80211_new_state(ic, IEEE80211_S_RUN, -1);
		return 0;
	}

	ieee80211_begin_scan(ic, 0);

	/*
	 * ieee80211_begin_scan() ends up scheduling iwx_newstate_task().
	 * Wait until the transition to SCAN state has completed.
	 */
	do {
		err = tsleep_nsec(&ic->ic_state, PCATCH, "iwxinit",
		    SEC_TO_NSEC(1));
		if (generation != sc->sc_generation)
			return ENXIO;
		if (err) {
			iwx_stop(ifp, 1);
			return err;
		}
	} while (ic->ic_state != IEEE80211_S_SCAN);

	return 0;
fail:
	iwx_fw_err_report(sc);
	iwx_init_abort(sc);
	return err;
}

void
iwx_start(struct ifnet *ifp)
{
	struct iwx_softc *sc = ifp->if_softc;
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_node *ni;
	struct ether_header *eh;
	struct mbuf *m;

	if (!(ifp->if_flags & IFF_RUNNING) || (ifp->if_flags & IFF_OACTIVE))
		return;

	for (;;) {
		/* why isn't this done per-queue? */
		if (sc->qfullmsk != 0) {
			ifp->if_flags |= IFF_OACTIVE;
			break;
		}

		/* Don't queue additional frames while flushing Tx queues. */
		if ((sc->sc_flags & IWX_FLAG_TXFLUSH) || sc->sc_sae_replacing)
			break;

		/* need to send management frames even if we're not RUNning */
		IF_DEQUEUE(&ic->ic_mgtq, m);
		if (m) {
			ni = M_GETCTX(m, struct ieee80211_node *);
			M_CLEARCTX(m);
			if (iwx_ht_tx_drop((sc->sc_flags &
			    IWX_FLAG_STA_ACTIVE) != 0)) {
				m_freem(m);
				ieee80211_release_node(ic, ni);
				if_statinc(ifp, if_oerrors);
				continue;
			}
			m = iwx_ht_tx_assoc(sc, m, ni);
			goto sendit;
		}

		/*
		 * No data once another state is requested: during a join
		 * ic_bss is the new BSS already, which has no key yet, while
		 * the firmware still talks to the old one.
		 */
		if (ic->ic_state != IEEE80211_S_RUN ||
		    sc->ns_nstate != IEEE80211_S_RUN)
			break;

		IFQ_DEQUEUE(&ifp->if_snd, m);
		if (m == NULL)
			break;

		if ((size_t)m->m_len < sizeof (*eh) &&
		    (m = m_pullup(m, sizeof (*eh))) == NULL) {
			if_statinc(ifp, if_oerrors);
			continue;
		}

		eh = mtod(m, struct ether_header *);
		ni = ieee80211_find_txnode(ic, eh->ether_dhost);
		if (ni == NULL) {
			m_freem(m);
			if_statinc(ifp, if_oerrors);
			continue;
		}

		bpf_mtap(ifp, m, BPF_D_OUT);

		if ((m = ieee80211_encap(ic, m, ni)) == NULL) {
			ieee80211_free_node(ni);
			if_statinc(ifp, if_oerrors);
			continue;
		}

 sendit:
#if NBPFILTER > 0
		if (ic->ic_rawbpf != NULL)
			bpf_mtap(ic->ic_rawbpf, m, BPF_DIRECTION_OUT);
#endif
		if (iwx_tx(sc, m, ni) != 0) {
			ieee80211_release_node(ic, ni);
			if_statinc(ifp, if_oerrors);
			continue;
		}

		if (ifp->if_flags & IFF_UP)
			ifp->if_timer = 1;
	}

	return;
}
#if defined(IWX_HT) /* iwx_mfp_leave_done */

void
iwx_mfp_leave_done(struct ieee80211com *ic, struct ieee80211_node *ni)
{
	struct iwx_softc *sc = ic->ic_softc;
	struct ifnet *ifp = IC2IFP(&sc->sc_ic);

	if ((ifp->if_flags & IFF_RUNNING) &&
	    ic->ic_state == IEEE80211_S_RUN &&
	    (ni->ni_flags & IEEE80211_NODE_MFP)) {
		sc->deauth_sent = 1;
		wakeup(&sc->deauth_sent);
	}
}
#endif /* IWX_HT */
#if defined(IWX_HT) /* iwx_mfp_leave */

void
iwx_mfp_leave(struct iwx_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_node *ni = (void *)ic->ic_bss;

	ic->ic_xflags |= IEEE80211_F_TX_MGMT_ONLY;
	sc->deauth_sent = 0;

	ni->ni_unref_cb = iwx_mfp_leave_done;
	ni->ni_unref_arg = NULL;
	ni->ni_unref_arg_size = 0;

	/*
	 * Send an authenticated deauth frame in order to let our AP know we
	 * are leaving. This allows our AP to tear down MFP state cleanly.
	 * Otherwise we would remain locked out of this AP until a timeout
	 * of stale MFP state occurs at the AP, which might take a while.
	 */
	if (IEEE80211_SEND_MGMT(ic, ni, IEEE80211_FC0_SUBTYPE_DEAUTH,
	    IEEE80211_REASON_AUTH_LEAVE) != 0) {
		ni->ni_unref_cb = NULL;
		return;
	}

	if (tsleep_nsec(&sc->deauth_sent, 0, "iwxlv", MSEC_TO_NSEC(500)) != 0)
		ni->ni_unref_cb = NULL;
}
#endif /* IWX_HT */

void
iwx_stop(struct ifnet *ifp, int disable __unused)
{
	struct iwx_softc *sc = ifp->if_softc;
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_node *in = (void *)ic->ic_bss;
	int i, s = splnet();

	rw_assert_wrlock(&sc->ioctl_rwl);
	iwx_fw_err_report(sc);
	/* As in iwx_newstate(): the frame needs the key of the session. */
	if (ieee80211_sae_active(ic) && iwx_leave_send(sc, 1))
		sc->sc_leave_sent = 1;
	ieee80211_sae_retire(ic);

	sc->sc_flags |= IWX_FLAG_SHUTDOWN; /* Disallow new tasks. */

	/* Cancel scheduled tasks and let any stale tasks finish up. */
	task_del(sc->sc_initq, &sc->init_task);
	iwx_del_task(sc, sc->sc_nswq, &sc->newstate_task);
#if defined(IWX_HT)
	iwx_del_task(sc, sc->sc_systq, &sc->ba_task);
	iwx_del_task(sc, sc->sc_systq, &sc->setkey_task);
	iwx_del_task(sc, sc->sc_systq, &sc->bgscan_done_task);
#endif
	iwx_del_task(sc, sc->sc_systq, &sc->mac_ctxt_task);
	iwx_del_task(sc, sc->sc_systq, &sc->phy_ctxt_task);
	iwx_del_task(sc, sc->sc_systq, &sc->csa_task);
	iwx_del_task(sc, sc->sc_systq, &sc->scan_assoc_task);
	iwx_csa_clear(sc);
	iwx_del_task(sc, sc->sc_systq, &sc->sc_ba_task);
	iwx_del_task(sc, sc->sc_systq, &sc->sc_txq_task);
	iwx_del_task(sc, sc->sc_systq, &sc->mcc_task);
	KASSERT(sc->task_refs.r_refs >= 1);
	refcnt_finalize(&sc->task_refs, "iwxstop");

#if defined(IWX_HT)
	if (ic->ic_opmode == IEEE80211_M_STA &&
	    ic->ic_state == IEEE80211_S_RUN &&
	    (ic->ic_bss->ni_flags & IEEE80211_NODE_MFP))
		iwx_mfp_leave(sc);
#endif
	/* The interface goes down: the station leaves by its own decision. */
	iwx_leave_notify(sc, 1);
	iwx_stop_device(sc);
	iwx_sae_forget(sc);
	sc->sc_sae_rx_pending = false;
	wakeup(&sc->sc_sae_rx_pending);

	/* Reset soft state. */

	sc->sc_generation++;
	for (i = 0; i < (int)nitems(sc->sc_cmd_resp_pkt); i++) {
		iwx_free(sc->sc_cmd_resp_pkt[i], M_DEVBUF, sc->sc_cmd_resp_len[i]);
		sc->sc_cmd_resp_pkt[i] = NULL;
		sc->sc_cmd_resp_len[i] = 0;
	}
	ifp->if_flags &= ~IFF_RUNNING;
	ifp->if_flags &= ~IFF_OACTIVE;
	/* A restart by the driver must not begin with a full queue. */
	IFQ_PURGE(&ifp->if_snd);

	in->in_phyctxt = NULL;
	in->in_flags = 0;
	IEEE80211_ADDR_COPY(in->in_macaddr, etheranyaddr);

	sc->sc_flags &= ~(IWX_FLAG_SCANNING | IWX_FLAG_BGSCAN);
	timeout_del(&sc->sc_scan_assoc_to);
	sc->sc_flags &= ~IWX_FLAG_MAC_ACTIVE;
	sc->sc_flags &= ~IWX_FLAG_BINDING_ACTIVE;
	sc->sc_flags &= ~IWX_FLAG_STA_ACTIVE;
	sc->sc_flags &= ~IWX_FLAG_TE_ACTIVE;
	sc->sc_flags &= ~IWX_FLAG_HW_ERR;
	sc->sc_hot = false;
	sc->sc_flags &= ~IWX_FLAG_SHUTDOWN;
	sc->sc_flags &= ~IWX_FLAG_TXFLUSH;
	sc->sc_flags &= ~IWX_FLAG_PHY_ACTIVE;

	memset(sc->aggqid, 0, sizeof(sc->aggqid));
	iwx_ba_reset(sc, 0);	/* the firmware is gone: just drop */
	sc->sc_txq_want = 0;

	sc->sc_newstate(ic, IEEE80211_S_INIT, -1);
	sc->ns_nstate = IEEE80211_S_INIT;
	sc->sc_leave_sent = 0;

	/* No firmware context is left, so no node owns any. */
	iwx_bss_disown(sc, 0);
	sc->sc_fw_assoc = 0;

#if defined(IWX_HT)
	for (i = 0; i < nitems(sc->sc_rxba_data); i++) {
		struct iwx_rxba_data *rxba = &sc->sc_rxba_data[i];
		iwx_clear_reorder_buffer(sc, rxba);
	}
#endif
	memset(sc->sc_tx_timer, 0, sizeof(sc->sc_tx_timer));
	ifp->if_timer = 0;

	splx(s);
}

void
iwx_watchdog(struct ifnet *ifp)
{
	struct iwx_softc *sc = ifp->if_softc;
	struct ieee80211com *ic = &sc->sc_ic;
	int i;

	ifp->if_timer = 0;

	/*
	 * We maintain a separate timer for each Tx queue because
	 * Tx aggregation queues can get "stuck" while other queues
	 * keep working. The Linux driver uses a similar workaround.
	 */
	for (i = 0; i < (int)nitems(sc->sc_tx_timer); i++) {
		if (sc->sc_tx_timer[i] > 0) {
			if (--sc->sc_tx_timer[i] == 0) {
				struct iwx_tx_ring *ring = &sc->txq[i];
				int j, held = 0;

				/*
				 * Slots that still hold a frame.  Fewer than
				 * the count: the count itself is wrong.
				 */
				for (j = 0; j < IWX_TX_RING_COUNT; j++)
					held += ring->data[j].m != NULL;
				printf("%s: device timeout: TX queue %d keeps "
				    "%d frames in %d slots (read %d, write "
				    "%d), full mask 0x%x, send queue %d; "
				    "restarting\n",
				    device_xname(sc->sc_dev), i, ring->queued,
				    held, ring->tail_hw, ring->cur_hw,
				    sc->qfullmsk, ifp->if_snd.ifq_len);
				if (ifp->if_flags & IFF_DEBUG) {
					iwx_nic_error(sc);
					iwx_dump_driver_status(sc);
				}
				if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) == 0)
					task_add(sc->sc_initq, &sc->init_task);
				if_statinc(ifp, if_oerrors);
				return;
			}
			ifp->if_timer = 1;
		}
	}

	ieee80211_watchdog(ic);
}

int
iwx_ioctl(struct ifnet *ifp, u_long cmd, void *data)
{
	struct iwx_softc *sc = ifp->if_softc;
	struct ieee80211com *ic = &sc->sc_ic;
	enum ieee80211_state nstate;
	int s, err = 0, generation = sc->sc_generation;
	/*
	 * NetBSD re-enters if_ioctl from the same thread (for example
	 * SIOCINITIFADDR from in6_ifattach() while SIOCSIFFLAGS brings the
	 * interface up), so only take the lock when we do not own it yet.
	 */
	const bool locked = !rw_write_held(&sc->ioctl_rwl);

	/*
	 * Prevent processes from entering this function while another
	 * process is tsleep'ing in it.
	 */
	if (locked) {
		rw_enter_write(&sc->ioctl_rwl);
		if (generation != sc->sc_generation) {
			rw_exit(&sc->ioctl_rwl);
			return ENXIO;
		}
	}
	s = splnet();

	switch (cmd) {
	case SIOCSIFADDR:
		ifp->if_flags |= IFF_UP;
		/* FALLTHROUGH */
	case SIOCSIFFLAGS:
		err = ifioctl_common(ifp, cmd, data);
		if (err)
			break;
		if (ifp->if_flags & IFF_UP) {
			if (!(ifp->if_flags & IFF_RUNNING)) {
				/* Force reload of firmware image from disk. */
				sc->sc_fw.fw_status = IWX_FW_STATUS_NONE;
				err = iwx_init(ifp);
				/* A try that is pending keeps its time. */
				if (err && !timeout_pending(&sc->sc_restart_to))
					iwx_restart_later(sc, err, 0);
			}
		} else {
			timeout_del(&sc->sc_restart_to);
			sc->sc_restart_tries = 0;
			if (ifp->if_flags & IFF_RUNNING)
				iwx_stop(ifp, 1);
		}
		break;

	case SIOCS80211POWER:
		err = ieee80211_ioctl(ic, cmd, data);
		if (err != ENETRESET)
			break;
		if (ic->ic_state == IEEE80211_S_RUN) {
			if (ic->ic_flags & IEEE80211_F_PMGTON)
				err = iwx_set_pslevel(sc, 0, 3, 0);
			else	/* back to CAM */
				err = iwx_set_pslevel(sc, 0, 0, 0);
		} else {
			/* Defer until transition to IEEE80211_S_RUN. */
			err = 0;
		}
		break;

	case SIOCADDMULTI:
	case SIOCDELMULTI: {
		const struct sockaddr *sa = ifreq_getaddr(cmd,
		    (struct ifreq *)data);
		err = (cmd == SIOCADDMULTI) ?
		    ether_addmulti(sa, &sc->sc_ec) :
		    ether_delmulti(sa, &sc->sc_ec);
		if (err == ENETRESET)
			err = 0;
		break;
	}

	case SIOCS80211:
		if (iwx_scan_assoc_req(sc, cmd, data, &err))
			break;
		nstate = sc->ns_nstate;
		err = ieee80211_ioctl(ic, cmd, data);
		if (nstate != IEEE80211_S_INIT)
			iwx_leave_finish(sc);
		break;

	default:
		err = ieee80211_ioctl(ic, cmd, data);
	}

	if (err == ENETRESET) {
		err = 0;
		if ((ifp->if_flags & (IFF_UP | IFF_RUNNING)) ==
		    (IFF_UP | IFF_RUNNING)) {
			/*
			 * wpa_supplicant changes the desired SSID before every
			 * scan.  While not associated, restart the scan instead
			 * of reloading the firmware; a full reset is only needed
			 * once a BSS is joined.
			 */
			if (ic->ic_opmode == IEEE80211_M_STA &&
			    ic->ic_state != IEEE80211_S_RUN &&
			    ic->ic_state != IEEE80211_S_ASSOC &&
			    ic->ic_state != IEEE80211_S_AUTH) {
				ieee80211_new_state(ic, IEEE80211_S_SCAN, -1);
			} else {
				iwx_stop(ifp, 1);
				err = iwx_init(ifp);
				if (err)
					iwx_restart_later(sc, err, 0);
			}
		}
	}

	splx(s);
	if (locked)
		rw_exit(&sc->ioctl_rwl);

	return err;
}

/*
 * Note: This structure is read from the device with IO accesses,
 * and the reading already does the endian conversion. As it is
 * read with uint32_t-sized accesses, any members with a different size
 * need to be ordered correctly though!
 */
struct iwx_error_event_table {
	uint32_t valid;		/* (nonzero) valid, (0) log is empty */
	uint32_t error_id;		/* type of error */
	uint32_t trm_hw_status0;	/* TRM HW status */
	uint32_t trm_hw_status1;	/* TRM HW status */
	uint32_t blink2;		/* branch link */
	uint32_t ilink1;		/* interrupt link */
	uint32_t ilink2;		/* interrupt link */
	uint32_t data1;		/* error-specific data */
	uint32_t data2;		/* error-specific data */
	uint32_t data3;		/* error-specific data */
	uint32_t bcon_time;		/* beacon timer */
	uint32_t tsf_low;		/* network timestamp function timer */
	uint32_t tsf_hi;		/* network timestamp function timer */
	uint32_t gp1;		/* GP1 timer register */
	uint32_t gp2;		/* GP2 timer register */
	uint32_t fw_rev_type;	/* firmware revision type */
	uint32_t major;		/* uCode version major */
	uint32_t minor;		/* uCode version minor */
	uint32_t hw_ver;		/* HW Silicon version */
	uint32_t brd_ver;		/* HW board version */
	uint32_t log_pc;		/* log program counter */
	uint32_t frame_ptr;		/* frame pointer */
	uint32_t stack_ptr;		/* stack pointer */
	uint32_t hcmd;		/* last host command header */
	uint32_t isr0;		/* isr status register LMPM_NIC_ISR0:
				 * rxtx_flag */
	uint32_t isr1;		/* isr status register LMPM_NIC_ISR1:
				 * host_flag */
	uint32_t isr2;		/* isr status register LMPM_NIC_ISR2:
				 * enc_flag */
	uint32_t isr3;		/* isr status register LMPM_NIC_ISR3:
				 * time_flag */
	uint32_t isr4;		/* isr status register LMPM_NIC_ISR4:
				 * wico interrupt */
	uint32_t last_cmd_id;	/* last HCMD id handled by the firmware */
	uint32_t wait_event;		/* wait event() caller address */
	uint32_t l2p_control;	/* L2pControlField */
	uint32_t l2p_duration;	/* L2pDurationField */
	uint32_t l2p_mhvalid;	/* L2pMhValidBits */
	uint32_t l2p_addr_match;	/* L2pAddrMatchStat */
	uint32_t lmpm_pmg_sel;	/* indicate which clocks are turned on
				 * (LMPM_PMG_SEL) */
	uint32_t u_timestamp;	/* indicate when the date and time of the
				 * compilation */
	uint32_t flow_handler;	/* FH read/write pointers, RX credit */
} __packed /* LOG_ERROR_TABLE_API_S_VER_3 */;

/*
 * UMAC error struct - relevant starting from family 8000 chip.
 * Note: This structure is read from the device with IO accesses,
 * and the reading already does the endian conversion. As it is
 * read with u32-sized accesses, any members with a different size
 * need to be ordered correctly though!
 */
struct iwx_umac_error_event_table {
	uint32_t valid;		/* (nonzero) valid, (0) log is empty */
	uint32_t error_id;	/* type of error */
	uint32_t blink1;	/* branch link */
	uint32_t blink2;	/* branch link */
	uint32_t ilink1;	/* interrupt link */
	uint32_t ilink2;	/* interrupt link */
	uint32_t data1;		/* error-specific data */
	uint32_t data2;		/* error-specific data */
	uint32_t data3;		/* error-specific data */
	uint32_t umac_major;
	uint32_t umac_minor;
	uint32_t frame_pointer;	/* core register 27*/
	uint32_t stack_pointer;	/* core register 28 */
	uint32_t cmd_header;	/* latest host cmd sent to UMAC */
	uint32_t nic_isr_pref;	/* ISR status register */
} __packed;

#define ERROR_START_OFFSET  (1 * sizeof(uint32_t))
#define ERROR_ELEM_SIZE     (7 * sizeof(uint32_t))

void
iwx_nic_umac_error(struct iwx_softc *sc)
{
	struct iwx_umac_error_event_table table;
	uint32_t base;
	uint32_t min_base = 0x400000;

	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_BZ)
		min_base = 0xD0000;

	base = sc->sc_uc.uc_umac_error_event_table;
	if (base < min_base) {
		printf("%s: Invalid error log pointer 0x%08x\n",
		    device_xname(sc->sc_dev), base);
		return;
	}

	if (iwx_read_mem(sc, base, &table, sizeof(table)/sizeof(uint32_t))) {
		printf("%s: reading errlog failed\n", device_xname(sc->sc_dev));
		return;
	}

	if (ERROR_START_OFFSET <= table.valid * ERROR_ELEM_SIZE) {
		printf("%s: Start UMAC Error Log Dump:\n", device_xname(sc->sc_dev));
		printf("%s: Status: 0x%x, count: %u\n", device_xname(sc->sc_dev),
			sc->sc_flags, table.valid);
	}

	printf("%s: 0x%08X | %s\n", device_xname(sc->sc_dev), table.error_id,
		iwx_desc_lookup(table.error_id));
	printf("%s: 0x%08X | umac branchlink1\n", device_xname(sc->sc_dev), table.blink1);
	printf("%s: 0x%08X | umac branchlink2\n", device_xname(sc->sc_dev), table.blink2);
	printf("%s: 0x%08X | umac interruptlink1\n", device_xname(sc->sc_dev), table.ilink1);
	printf("%s: 0x%08X | umac interruptlink2\n", device_xname(sc->sc_dev), table.ilink2);
	printf("%s: 0x%08X | umac data1\n", device_xname(sc->sc_dev), table.data1);
	printf("%s: 0x%08X | umac data2\n", device_xname(sc->sc_dev), table.data2);
	printf("%s: 0x%08X | umac data3\n", device_xname(sc->sc_dev), table.data3);
	printf("%s: 0x%08X | umac major\n", device_xname(sc->sc_dev), table.umac_major);
	printf("%s: 0x%08X | umac minor\n", device_xname(sc->sc_dev), table.umac_minor);
	printf("%s: 0x%08X | frame pointer\n", device_xname(sc->sc_dev),
	    table.frame_pointer);
	printf("%s: 0x%08X | stack pointer\n", device_xname(sc->sc_dev),
	    table.stack_pointer);
	printf("%s: 0x%08X | last host cmd\n", device_xname(sc->sc_dev), table.cmd_header);
	printf("%s: 0x%08X | isr status reg\n", device_xname(sc->sc_dev),
	    table.nic_isr_pref);
}

#define IWX_FW_SYSASSERT_CPU_MASK 0xf0000000
static struct {
	const char *name;
	uint8_t num;
} advanced_lookup[] = {
	{ "NMI_INTERRUPT_WDG", 0x34 },
	{ "SYSASSERT", 0x35 },
	{ "UCODE_VERSION_MISMATCH", 0x37 },
	{ "BAD_COMMAND", 0x38 },
	{ "BAD_COMMAND", 0x39 },
	{ "NMI_INTERRUPT_DATA_ACTION_PT", 0x3C },
	{ "FATAL_ERROR", 0x3D },
	{ "NMI_TRM_HW_ERR", 0x46 },
	{ "NMI_INTERRUPT_TRM", 0x4C },
	{ "NMI_INTERRUPT_BREAK_POINT", 0x54 },
	{ "NMI_INTERRUPT_WDG_RXF_FULL", 0x5C },
	{ "NMI_INTERRUPT_WDG_NO_RBD_RXF_FULL", 0x64 },
	{ "NMI_INTERRUPT_HOST", 0x66 },
	{ "NMI_INTERRUPT_LMAC_FATAL", 0x70 },
	{ "NMI_INTERRUPT_UMAC_FATAL", 0x71 },
	{ "NMI_INTERRUPT_OTHER_LMAC_FATAL", 0x73 },
	{ "NMI_INTERRUPT_ACTION_PT", 0x7C },
	{ "NMI_INTERRUPT_UNKNOWN", 0x84 },
	{ "NMI_INTERRUPT_INST_ACTION_PT", 0x86 },
	{ "ADVANCED_SYSASSERT", 0 },
};

const char *
iwx_desc_lookup(uint32_t num)
{
	int i;

	for (i = 0; i < (int)nitems(advanced_lookup) - 1; i++)
		if (advanced_lookup[i].num ==
		    (num & ~IWX_FW_SYSASSERT_CPU_MASK))
			return advanced_lookup[i].name;

	/* No entry matches 'num', so it is the last: ADVANCED_SYSASSERT */
	return advanced_lookup[i].name;
}

/*
 * Support for dumping the error log seemed like a good idea ...
 * but it's mostly hex junk and the only sensible thing is the
 * hw/ucode revision (which we know anyway).  Since it's here,
 * I'll just leave it in, just in case e.g. the Intel guys want to
 * help us decipher some "ADVANCED_SYSASSERT" later.
 */
void
iwx_nic_error(struct iwx_softc *sc)
{
	struct iwx_error_event_table table;
	uint32_t base;
	uint32_t min_base = 0x400000;

	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_BZ)
		min_base = 0xD0000;

	printf("%s: dumping device error log\n", device_xname(sc->sc_dev));
	base = sc->sc_uc.uc_lmac_error_event_table[0];
	if (base < min_base) {
		printf("%s: Invalid error log pointer 0x%08x\n",
		    device_xname(sc->sc_dev), base);
		return;
	}

	if (iwx_read_mem(sc, base, &table, sizeof(table)/sizeof(uint32_t))) {
		printf("%s: reading errlog failed\n", device_xname(sc->sc_dev));
		return;
	}

	if (!table.valid) {
		printf("%s: errlog not found, skipping\n", device_xname(sc->sc_dev));
		return;
	}

	if (ERROR_START_OFFSET <= table.valid * ERROR_ELEM_SIZE) {
		printf("%s: Start Error Log Dump:\n", device_xname(sc->sc_dev));
		printf("%s: Status: 0x%x, count: %u\n", device_xname(sc->sc_dev),
		    sc->sc_flags, table.valid);
	}

	printf("%s: 0x%08X | %-28s\n", device_xname(sc->sc_dev), table.error_id,
	    iwx_desc_lookup(table.error_id));
	printf("%s: %08X | trm_hw_status0\n", device_xname(sc->sc_dev),
	    table.trm_hw_status0);
	printf("%s: %08X | trm_hw_status1\n", device_xname(sc->sc_dev),
	    table.trm_hw_status1);
	printf("%s: %08X | branchlink2\n", device_xname(sc->sc_dev), table.blink2);
	printf("%s: %08X | interruptlink1\n", device_xname(sc->sc_dev), table.ilink1);
	printf("%s: %08X | interruptlink2\n", device_xname(sc->sc_dev), table.ilink2);
	printf("%s: %08X | data1\n", device_xname(sc->sc_dev), table.data1);
	printf("%s: %08X | data2\n", device_xname(sc->sc_dev), table.data2);
	printf("%s: %08X | data3\n", device_xname(sc->sc_dev), table.data3);
	printf("%s: %08X | beacon time\n", device_xname(sc->sc_dev), table.bcon_time);
	printf("%s: %08X | tsf low\n", device_xname(sc->sc_dev), table.tsf_low);
	printf("%s: %08X | tsf hi\n", device_xname(sc->sc_dev), table.tsf_hi);
	printf("%s: %08X | time gp1\n", device_xname(sc->sc_dev), table.gp1);
	printf("%s: %08X | time gp2\n", device_xname(sc->sc_dev), table.gp2);
	printf("%s: %08X | uCode revision type\n", device_xname(sc->sc_dev),
	    table.fw_rev_type);
	printf("%s: %08X | uCode version major\n", device_xname(sc->sc_dev),
	    table.major);
	printf("%s: %08X | uCode version minor\n", device_xname(sc->sc_dev),
	    table.minor);
	printf("%s: %08X | hw version\n", device_xname(sc->sc_dev), table.hw_ver);
	printf("%s: %08X | board version\n", device_xname(sc->sc_dev), table.brd_ver);
	printf("%s: %08X | hcmd\n", device_xname(sc->sc_dev), table.hcmd);
	printf("%s: %08X | isr0\n", device_xname(sc->sc_dev), table.isr0);
	printf("%s: %08X | isr1\n", device_xname(sc->sc_dev), table.isr1);
	printf("%s: %08X | isr2\n", device_xname(sc->sc_dev), table.isr2);
	printf("%s: %08X | isr3\n", device_xname(sc->sc_dev), table.isr3);
	printf("%s: %08X | isr4\n", device_xname(sc->sc_dev), table.isr4);
	printf("%s: %08X | last cmd Id\n", device_xname(sc->sc_dev), table.last_cmd_id);
	printf("%s: %08X | wait_event\n", device_xname(sc->sc_dev), table.wait_event);
	printf("%s: %08X | l2p_control\n", device_xname(sc->sc_dev), table.l2p_control);
	printf("%s: %08X | l2p_duration\n", device_xname(sc->sc_dev), table.l2p_duration);
	printf("%s: %08X | l2p_mhvalid\n", device_xname(sc->sc_dev), table.l2p_mhvalid);
	printf("%s: %08X | l2p_addr_match\n", device_xname(sc->sc_dev), table.l2p_addr_match);
	printf("%s: %08X | lmpm_pmg_sel\n", device_xname(sc->sc_dev), table.lmpm_pmg_sel);
	printf("%s: %08X | timestamp\n", device_xname(sc->sc_dev), table.u_timestamp);
	printf("%s: %08X | flow_handler\n", device_xname(sc->sc_dev), table.flow_handler);

	if (sc->sc_uc.uc_umac_error_event_table)
		iwx_nic_umac_error(sc);
}

/* Not an empty log, and not what a dead or sleeping device reads as. */
static bool
iwx_errlog_valid(uint32_t count)
{
	return count != 0 && count != 0xffffffff &&
	    (count & 0xfffffff0) != 0xa5a5a5a0;
}

/*
 * The cause of a firmware error in a line or two, without IFF_DEBUG.  Call
 * it before the device is stopped: the log of the firmware is gone then.
 */
void
iwx_fw_err_report(struct iwx_softc *sc)
{
	struct iwx_error_event_table lmac;
	struct iwx_umac_error_event_table umac;
	uint32_t base, min_base = 0x400000;

	if (!sc->sc_fw_err)
		return;
	sc->sc_fw_err = false;

	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_BZ)
		min_base = 0xD0000;

	base = sc->sc_uc.uc_lmac_error_event_table[0];
	if (base >= min_base) {
		if (iwx_read_mem(sc, base, &lmac,
		    sizeof(lmac) / sizeof(uint32_t)))
			return;
		if (iwx_errlog_valid(lmac.valid))
			printf("%s: firmware error 0x%08x (%s), data "
			    "0x%08x 0x%08x 0x%08x, last command 0x%08x\n",
			    device_xname(sc->sc_dev), lmac.error_id,
			    iwx_desc_lookup(lmac.error_id), lmac.data1,
			    lmac.data2, lmac.data3, lmac.last_cmd_id);
	}

	base = sc->sc_uc.uc_umac_error_event_table;
	if (base >= min_base) {
		if (iwx_read_mem(sc, base, &umac,
		    sizeof(umac) / sizeof(uint32_t)))
			return;
		if (iwx_errlog_valid(umac.valid))
			printf("%s: firmware UMAC error 0x%08x (%s), data "
			    "0x%08x 0x%08x 0x%08x, last command 0x%08x\n",
			    device_xname(sc->sc_dev), umac.error_id,
			    iwx_desc_lookup(umac.error_id), umac.data1,
			    umac.data2, umac.data3, umac.cmd_header);
	}
}

void
iwx_dump_driver_status(struct iwx_softc *sc)
{
	int i;

	printf("driver status:\n");
	for (i = 0; i < (int)nitems(sc->txq); i++) {
		struct iwx_tx_ring *ring = &sc->txq[i];
		printf("  tx ring %2d: qid=%-2d cur=%-3d "
		    "cur_hw=%-3d queued=%-3d\n",
		    i, ring->qid, ring->cur, ring->cur_hw,
		    ring->queued);
	}
	printf("  rx ring: cur=%d\n", sc->rxq.cur);
	printf("  802.11 state %s\n",
	    ieee80211_state_name[sc->sc_ic.ic_state]);
}

#define SYNC_RESP_STRUCT(_var_, _pkt_)					\
do {									\
	bus_dmamap_sync(sc->sc_dmat, data->map, sizeof(*(_pkt_)),	\
	    sizeof(*(_var_)), BUS_DMASYNC_POSTREAD);			\
	_var_ = (void *)((_pkt_)+1);					\
} while (/*CONSTCOND*/0)

#define SYNC_RESP_PTR(_ptr_, _len_, _pkt_)				\
do {									\
	bus_dmamap_sync(sc->sc_dmat, data->map, sizeof(*(_pkt_)),	\
	    sizeof(len), BUS_DMASYNC_POSTREAD);				\
	_ptr_ = (void *)((_pkt_)+1);					\
} while (/*CONSTCOND*/0)

int
iwx_rx_pkt_valid(struct iwx_rx_packet *pkt)
{
	int qid, idx, code;

	qid = pkt->hdr.qid & ~0x80;
	idx = pkt->hdr.idx;
	code = IWX_WIDE_ID(pkt->hdr.flags, pkt->hdr.code);

	return (!(qid == 0 && idx == 0 && code == 0) &&
	    pkt->len_n_flags != htole32(IWX_FH_RSCSR_FRAME_INVALID));
}

void
iwx_rx_pkt(struct iwx_softc *sc, struct iwx_rx_data *data)
{
	struct ifnet *ifp = IC2IFP(&sc->sc_ic);
	struct iwx_rx_packet *pkt, *nextpkt;
	uint32_t offset = 0, nextoff = 0, nmpdu = 0, len;
	struct mbuf *m0, *m;
	const size_t minsz = sizeof(pkt->len_n_flags) + sizeof(pkt->hdr);
	int qid, idx, code, handled = 1;

	bus_dmamap_sync(sc->sc_dmat, data->map, 0, IWX_RBUF_SIZE,
	    BUS_DMASYNC_POSTREAD);

	m0 = data->m;
	while (m0 && offset + minsz < IWX_RBUF_SIZE) {
		pkt = (struct iwx_rx_packet *)(m0->m_data + offset);
		qid = pkt->hdr.qid;
		idx = pkt->hdr.idx;

		code = IWX_WIDE_ID(pkt->hdr.flags, pkt->hdr.code);

		if (!iwx_rx_pkt_valid(pkt))
			break;

		/*
		 * XXX Intel inside (tm)
		 * Any commands in the LONG_GROUP could actually be in the
		 * LEGACY group. Firmware API versions >= 50 reject commands
		 * in group 0, forcing us to use this hack.
		 */
		if (iwx_cmd_groupid(code) == IWX_LONG_GROUP) {
			struct iwx_tx_ring *ring = &sc->txq[qid];
			struct iwx_tx_data *txdata = &ring->data[idx];
			if (txdata->flags & IWX_TXDATA_FLAG_CMD_IS_NARROW)
				code = iwx_cmd_opcode(code);
		}

		len = sizeof(pkt->len_n_flags) + iwx_rx_packet_len(pkt);
		if (len < minsz || len > (IWX_RBUF_SIZE - offset))
			break;

		if (code == IWX_REPLY_RX_MPDU_CMD && ++nmpdu == 1) {
			/* Take mbuf m0 off the RX ring. */
			if (iwx_rx_addbuf(sc, IWX_RBUF_SIZE, sc->rxq.cur)) {
				if_statinc(ifp, if_ierrors);
				break;
			}
			KASSERT(data->m != m0);
		}

		switch (code) {
		case IWX_REPLY_RX_PHY_CMD:
			iwx_rx_rx_phy_cmd(sc, pkt, data);
			break;

		case IWX_REPLY_RX_MPDU_CMD: {
			size_t maxlen = iwx_rx_packet_payload_len(pkt);
			nextoff = offset +
			    roundup(len, IWX_FH_RSCSR_FRAME_ALIGN);
			nextpkt = (struct iwx_rx_packet *)
			    (m0->m_data + nextoff);
			/* AX210 devices ship only one packet per Rx buffer. */
			if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210 ||
			    nextoff + minsz >= IWX_RBUF_SIZE ||
			    !iwx_rx_pkt_valid(nextpkt)) {
				/* No need to copy last frame in buffer. */
				if (offset > 0)
					m_adj(m0, offset);
				iwx_rx_mpdu_mq(sc, m0, pkt->data, maxlen);
				m0 = NULL; /* stack owns m0 now; abort loop */
			} else {
				/*
				 * Create an mbuf which points to the current
				 * packet. Always copy from offset zero to
				 * preserve m_pkthdr.
				 */
				m = m_copym(m0, 0, M_COPYALL, M_DONTWAIT);
				if (m == NULL) {
					if_statinc(ifp, if_ierrors);
					m_freem(m0);
					m0 = NULL;
					break;
				}
				m_adj(m, offset);
				iwx_rx_mpdu_mq(sc, m, pkt->data, maxlen);
			}
 			break;
		}

		case IWX_BAR_FRAME_RELEASE: {
			struct iwx_bar_frame_release *rel;

			SYNC_RESP_STRUCT(rel, pkt);
			if (iwx_rx_packet_payload_len(pkt) < sizeof(*rel))
				break;
			iwx_ba_frame_release(sc,
			    (le32toh(rel->ba_info) &
			    IWX_BAR_FRAME_RELEASE_BAID_MASK) >>
			    IWX_BAR_FRAME_RELEASE_BAID_SHIFT,
			    le32toh(rel->ba_info) &
			    IWX_BAR_FRAME_RELEASE_NSSN_MASK);
			break;
		}

		case IWX_FRAME_RELEASE: {
			struct iwx_frame_release *rel;

			SYNC_RESP_STRUCT(rel, pkt);
			if (iwx_rx_packet_payload_len(pkt) < sizeof(*rel))
				break;
			iwx_ba_frame_release(sc, rel->baid,
			    le16toh(rel->nssn) & 0xfff);
			break;
		}

		case IWX_BA_NOTIF:
			iwx_rx_ba_notif(sc, pkt);
			break;

		case IWX_TX_CMD:
			iwx_rx_tx_cmd(sc, pkt, data);
			break;


		case IWX_MISSED_BEACONS_NOTIFICATION:
		case IWX_WIDE_ID(IWX_MAC_CONF_GROUP, IWX_MISSED_BEACONS_NOTIF):
			iwx_rx_bmiss(sc, pkt, data);
			break;

		case IWX_MFUART_LOAD_NOTIFICATION:
			break;

		case IWX_ALIVE: {
			struct iwx_alive_resp_v4 *resp4;
			struct iwx_alive_resp_v5 *resp5;
			struct iwx_alive_resp_v6 *resp6;
			int notif_ver;

			notif_ver = iwx_lookup_notif_ver(sc,
			    IWX_LEGACY_GROUP, IWX_ALIVE);
			DPRINTF(("%s: firmware alive version %d\n", __func__, notif_ver));
			sc->sc_uc.uc_ok = 0;

			/*
			 * For v5 and above, we can check the version, for older
			 * versions we need to check the size.
			 */
			if (notif_ver == 6 || notif_ver == 7) {
				SYNC_RESP_STRUCT(resp6, pkt);
				if (iwx_rx_packet_payload_len(pkt) !=
				    sizeof(*resp6)) {
					sc->sc_uc.uc_intr = 1;
					wakeup(&sc->sc_uc);
					break;
				}
				sc->sc_uc.uc_lmac_error_event_table[0] = le32toh(
				    resp6->lmac_data[0].dbg_ptrs.error_event_table_ptr);
				sc->sc_uc.uc_lmac_error_event_table[1] = le32toh(
				    resp6->lmac_data[1].dbg_ptrs.error_event_table_ptr);
				sc->sc_uc.uc_log_event_table = le32toh(
				    resp6->lmac_data[0].dbg_ptrs.log_event_table_ptr);
				sc->sc_uc.uc_umac_error_event_table = le32toh(
				    resp6->umac_data.dbg_ptrs.error_info_addr);
				sc->sc_sku_id[0] =
				    le32toh(resp6->sku_id.data[0]);
				sc->sc_sku_id[1] =
				    le32toh(resp6->sku_id.data[1]);
				sc->sc_sku_id[2] =
				    le32toh(resp6->sku_id.data[2]);
				if (resp6->status == IWX_ALIVE_STATUS_OK)
					sc->sc_uc.uc_ok = 1;
			 } else if (notif_ver == 5) {
				SYNC_RESP_STRUCT(resp5, pkt);
				if (iwx_rx_packet_payload_len(pkt) !=
				    sizeof(*resp5)) {
					sc->sc_uc.uc_intr = 1;
					wakeup(&sc->sc_uc);
					break;
				}
				sc->sc_uc.uc_lmac_error_event_table[0] = le32toh(
				    resp5->lmac_data[0].dbg_ptrs.error_event_table_ptr);
				sc->sc_uc.uc_lmac_error_event_table[1] = le32toh(
				    resp5->lmac_data[1].dbg_ptrs.error_event_table_ptr);
				sc->sc_uc.uc_log_event_table = le32toh(
				    resp5->lmac_data[0].dbg_ptrs.log_event_table_ptr);
				sc->sc_uc.uc_umac_error_event_table = le32toh(
				    resp5->umac_data.dbg_ptrs.error_info_addr);
				sc->sc_sku_id[0] =
				    le32toh(resp5->sku_id.data[0]);
				sc->sc_sku_id[1] =
				    le32toh(resp5->sku_id.data[1]);
				sc->sc_sku_id[2] =
				    le32toh(resp5->sku_id.data[2]);
				if (resp5->status == IWX_ALIVE_STATUS_OK)
					sc->sc_uc.uc_ok = 1;
			} else if (iwx_rx_packet_payload_len(pkt) == sizeof(*resp4)) {
				SYNC_RESP_STRUCT(resp4, pkt);
				sc->sc_uc.uc_lmac_error_event_table[0] = le32toh(
				    resp4->lmac_data[0].dbg_ptrs.error_event_table_ptr);
				sc->sc_uc.uc_lmac_error_event_table[1] = le32toh(
				    resp4->lmac_data[1].dbg_ptrs.error_event_table_ptr);
				sc->sc_uc.uc_log_event_table = le32toh(
				    resp4->lmac_data[0].dbg_ptrs.log_event_table_ptr);
				sc->sc_uc.uc_umac_error_event_table = le32toh(
				    resp4->umac_data.dbg_ptrs.error_info_addr);
				if (resp4->status == IWX_ALIVE_STATUS_OK)
					sc->sc_uc.uc_ok = 1;
			}

			sc->sc_uc.uc_intr = 1;
			wakeup(&sc->sc_uc);
			break;
		}

		case IWX_WIDE_ID(IWX_DATA_PATH_GROUP, IWX_RX_QUEUES_NOTIFICATION):
			iwx_sae_rx_synced(sc, pkt);
			break;

		case IWX_STATISTICS_NOTIFICATION: {
			struct iwx_notif_statistics *stats;
			SYNC_RESP_STRUCT(stats, pkt);
			memcpy(&sc->sc_stats, stats, sizeof(sc->sc_stats));
			sc->sc_noise = iwx_get_noise(&stats->rx.general);
			break;
		}

		case IWX_DTS_MEASUREMENT_NOTIFICATION:
		case IWX_WIDE_ID(IWX_PHY_OPS_GROUP,
				 IWX_DTS_MEASUREMENT_NOTIF_WIDE):
		case IWX_WIDE_ID(IWX_PHY_OPS_GROUP,
				 IWX_TEMP_REPORTING_THRESHOLDS_CMD):
			break;

		case IWX_WIDE_ID(IWX_PHY_OPS_GROUP,
		    IWX_CT_KILL_NOTIFICATION): {
			struct iwx_ct_kill_notif *notif;
			SYNC_RESP_STRUCT(notif, pkt);
			printf("%s: device at critical temperature (%u degC), "
			    "stopping device\n",
			    device_xname(sc->sc_dev), le16toh(notif->temperature));
			ieee80211_sae_retire(&sc->sc_ic);
			sc->sc_flags |= IWX_FLAG_HW_ERR;
			sc->sc_hot = true;
			task_add(sc->sc_initq, &sc->init_task);
			break;
		}

		case IWX_WIDE_ID(IWX_DATA_PATH_GROUP,
		    IWX_SCD_QUEUE_CONFIG_CMD):
		case IWX_WIDE_ID(IWX_DATA_PATH_GROUP,
		    IWX_RX_BAID_ALLOCATION_CONFIG_CMD):
		case IWX_WIDE_ID(IWX_DATA_PATH_GROUP,
		    IWX_SEC_KEY_CMD):
		case IWX_WIDE_ID(IWX_DATA_PATH_GROUP,
		    IWX_TRIGGER_RX_QUEUES_NOTIF_CMD):
		case IWX_WIDE_ID(IWX_MAC_CONF_GROUP,
		    IWX_SESSION_PROTECTION_CMD):
		case IWX_WIDE_ID(IWX_MAC_CONF_GROUP,
		    IWX_MAC_CONFIG_CMD):
		case IWX_WIDE_ID(IWX_MAC_CONF_GROUP,
		    IWX_LINK_CONFIG_CMD):
		case IWX_WIDE_ID(IWX_MAC_CONF_GROUP,
		    IWX_STA_CONFIG_CMD):
		case IWX_WIDE_ID(IWX_MAC_CONF_GROUP,
		    IWX_STA_REMOVE_CMD):
		case IWX_WIDE_ID(IWX_REGULATORY_AND_NVM_GROUP,
		    IWX_NVM_GET_INFO):
		case IWX_ADD_STA_KEY:
		case IWX_MGMT_MCAST_KEY:
		case IWX_PHY_CONFIGURATION_CMD:
		case IWX_TX_ANT_CONFIGURATION_CMD:
		case IWX_ADD_STA:
		case IWX_MAC_CONTEXT_CMD:
		case IWX_REPLY_SF_CFG_CMD:
		case IWX_POWER_TABLE_CMD:
		case IWX_LTR_CONFIG:
		case IWX_PHY_CONTEXT_CMD:
		case IWX_BINDING_CONTEXT_CMD:
		case IWX_WIDE_ID(IWX_LONG_GROUP, IWX_SCAN_CFG_CMD):
		case IWX_WIDE_ID(IWX_LONG_GROUP, IWX_SCAN_REQ_UMAC):
		case IWX_WIDE_ID(IWX_LONG_GROUP, IWX_SCAN_ABORT_UMAC):
		case IWX_REPLY_BEACON_FILTERING_CMD:
		case IWX_MAC_PM_POWER_TABLE:
		case IWX_TIME_QUOTA_CMD:
		case IWX_REMOVE_STA:
		case IWX_TXPATH_FLUSH:
		case IWX_BT_CONFIG:
		case IWX_MCC_UPDATE_CMD:
		case IWX_TIME_EVENT_CMD:
		case IWX_STATISTICS_CMD:
		case IWX_SCD_QUEUE_CFG: {
			size_t pkt_len;

			if (sc->sc_cmd_resp_pkt[idx] == NULL)
				break;

			bus_dmamap_sync(sc->sc_dmat, data->map, 0,
			    sizeof(*pkt), BUS_DMASYNC_POSTREAD);

			pkt_len = sizeof(pkt->len_n_flags) +
			    iwx_rx_packet_len(pkt);

			if ((pkt->hdr.flags & IWX_CMD_FAILED_MSK) ||
			    pkt_len < sizeof(*pkt) ||
			    pkt_len > sc->sc_cmd_resp_len[idx]) {
				iwx_free(sc->sc_cmd_resp_pkt[idx], M_DEVBUF,
				    sc->sc_cmd_resp_len[idx]);
				sc->sc_cmd_resp_pkt[idx] = NULL;
				break;
			}

			bus_dmamap_sync(sc->sc_dmat, data->map, sizeof(*pkt),
			    pkt_len - sizeof(*pkt), BUS_DMASYNC_POSTREAD);
			memcpy(sc->sc_cmd_resp_pkt[idx], pkt, pkt_len);
			break;
		}

		case IWX_INIT_COMPLETE_NOTIF:
			sc->sc_init_complete |= IWX_INIT_COMPLETE;
			wakeup(&sc->sc_init_complete);
			break;

		case IWX_SCAN_COMPLETE_UMAC: {
			struct iwx_umac_scan_complete *notif;
			SYNC_RESP_STRUCT(notif, pkt);
			iwx_endscan(sc);
			break;
		}

		case IWX_SCAN_ITERATION_COMPLETE_UMAC: {
			struct iwx_umac_scan_iter_complete_notif *notif;
			SYNC_RESP_STRUCT(notif, pkt);
			/*
			 * A scan while associated ends with the scan itself:
			 * a late end of an earlier one must not end it.
			 */
			if ((sc->sc_flags & IWX_FLAG_BGSCAN) == 0)
				iwx_endscan(sc);
			break;
		}

		case IWX_MCC_CHUB_UPDATE_CMD: {
			struct iwx_mcc_chub_notif *notif;
			SYNC_RESP_STRUCT(notif, pkt);
			iwx_mcc_update(sc, notif);
			break;
		}

		case IWX_REPLY_ERROR: {
			struct iwx_error_resp *resp;
			SYNC_RESP_STRUCT(resp, pkt);
			printf("%s: firmware error 0x%x, cmd 0x%x\n",
				device_xname(sc->sc_dev), le32toh(resp->error_type),
				resp->cmd_id);
			break;
		}

		case IWX_TIME_EVENT_NOTIFICATION: {
			struct iwx_time_event_notif *notif;
			uint32_t action;
			SYNC_RESP_STRUCT(notif, pkt);

			if (sc->sc_time_event_uid != le32toh(notif->unique_id))
				break;
			action = le32toh(notif->action);
			if (action & IWX_TE_V2_NOTIF_HOST_EVENT_END)
				sc->sc_flags &= ~IWX_FLAG_TE_ACTIVE;
			break;
		}

		case IWX_PSM_UAPSD_AP_MISBEHAVING_NOTIFICATION: {
			struct ieee80211com *ic = &sc->sc_ic;
			struct ifnet *mifp = ic->ic_ifp;
			struct ieee80211_node *ni = ic->ic_bss;
			struct iwx_uapsd_misbehaving_ap_notif *notif;

			SYNC_RESP_STRUCT(notif, pkt);

			if (ni == NULL ||
			    (ni->ni_flags & IEEE80211_NODE_UAPSD) == 0)
				break;

			if (mifp->if_flags & IFF_DEBUG)
				printf("%s: firmware reported uAPSD "
				    "misbehaving AP on sta %u, disabling "
				    "uAPSD\n", ifp->if_xname,
				    le32toh(notif->sta_id));

			ni->ni_flags &= ~IEEE80211_NODE_UAPSD;

			if (ic->ic_flags & IEEE80211_F_PMGTON)
				(void)iwx_set_pslevel(sc, 0, 3, 1);
			break;
		}

		case IWX_WIDE_ID(IWX_MAC_CONF_GROUP,
		    IWX_SESSION_PROTECTION_NOTIF): {
			struct iwx_session_prot_notif *notif;
			uint32_t status, start, conf_id;

			SYNC_RESP_STRUCT(notif, pkt);

			status = le32toh(notif->status);
			start = le32toh(notif->start);
			conf_id = le32toh(notif->conf_id);
			/* Check for end of successful PROTECT_CONF_ASSOC. */
			if (status == 1 && start == 0 &&
			    conf_id == IWX_SESSION_PROTECT_CONF_ASSOC)
				sc->sc_flags &= ~IWX_FLAG_TE_ACTIVE;
			break;
		}

		case IWX_WIDE_ID(IWX_MAC_CONF_GROUP,
		    IWX_CHANNEL_SWITCH_START_NOTIF): {
			if (sc->sc_ic.ic_opmode != IEEE80211_M_STA ||
			    sc->sc_ic.ic_state != IEEE80211_S_RUN)
				break;

			if (ifp->if_flags & IFF_DEBUG)
				printf("%s: firmware channel switch "
				    "notification 0x%x\n",
				    device_xname(sc->sc_dev), code);

			/* Follows the AP, or restarts the interface. */
			iwx_add_task(sc, sc->sc_systq, &sc->csa_task);
			break;
		}

		case IWX_WIDE_ID(IWX_MAC_CONF_GROUP,
		    IWX_CHANNEL_SWITCH_ERROR_NOTIF): {
			uint32_t csa_err;

			if (sc->sc_ic.ic_opmode != IEEE80211_M_STA ||
			    sc->sc_ic.ic_state != IEEE80211_S_RUN)
				break;

			/* Without the mask assume the worst. */
			csa_err = IWX_CS_ERR_COUNT_ERROR;
			if (iwx_rx_packet_payload_len(pkt) >=
			    sizeof(struct iwx_channel_switch_error_notif)) {
				struct iwx_channel_switch_error_notif *notif;

				SYNC_RESP_STRUCT(notif, pkt);
				csa_err = le32toh(notif->csa_err_mask);
			}
			/* As in Linux, a long TX block alone is harmless. */
			if ((csa_err & (IWX_CS_ERR_COUNT_ERROR |
			    IWX_CS_ERR_LONG_DELAY_AFTER_CS |
			    IWX_CS_ERR_TX_BLOCK_TIMER_EXPIRED)) == 0) {
				printf("%s: firmware channel switch warning "
				    "0x%x\n", device_xname(sc->sc_dev),
				    csa_err);
				break;
			}
			printf("%s: the firmware reports a failed channel "
			    "switch (0x%x), restarting\n",
			    device_xname(sc->sc_dev), csa_err);
			iwx_csa_clear(sc);
			if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) == 0)
				task_add(sc->sc_initq, &sc->init_task);
			break;
		}

		case IWX_WIDE_ID(IWX_SYSTEM_GROUP,
		    IWX_FSEQ_VER_MISMATCH_NOTIFICATION):
		    break;

		/*
		 * Firmware versions 21 and 22 generate some DEBUG_LOG_MSG
		 * messages. Just ignore them for now.
		 */
		case IWX_DEBUG_LOG_MSG:
			break;

		case IWX_MCAST_FILTER_CMD:
			break;

		case IWX_WIDE_ID(IWX_DATA_PATH_GROUP, IWX_DQA_ENABLE_CMD):
			break;

		case IWX_WIDE_ID(IWX_SYSTEM_GROUP, IWX_SOC_CONFIGURATION_CMD):
			break;

		case IWX_WIDE_ID(IWX_SYSTEM_GROUP, IWX_INIT_EXTENDED_CFG_CMD):
			break;

		case IWX_WIDE_ID(IWX_REGULATORY_AND_NVM_GROUP,
		    IWX_NVM_ACCESS_COMPLETE):
			break;

		case IWX_WIDE_ID(IWX_DATA_PATH_GROUP, IWX_RX_NO_DATA_NOTIF):
			break; /* happens in monitor mode; ignore for now */

		case IWX_WIDE_ID(IWX_DATA_PATH_GROUP, IWX_TLC_MNG_CONFIG_CMD):
			break;

		case IWX_WIDE_ID(IWX_DATA_PATH_GROUP,
		    IWX_TLC_MNG_UPDATE_NOTIF): {
			struct iwx_tlc_update_notif *notif;
			SYNC_RESP_STRUCT(notif, pkt);
			if (iwx_rx_packet_payload_len(pkt) == sizeof(*notif) &&
			    notif->sta_id == IWX_STATION_ID &&
			    (le32toh(notif->flags) & IWX_TLC_NOTIF_FLAG_RATE) &&
			    le32toh(notif->rate) != sc->sc_tlc_rate) {
				char rb[48];

				sc->sc_tlc_rate = le32toh(notif->rate);
				iwx_dbg_rate(sc, sc->sc_tlc_rate, rb, sizeof(rb));
				printf("%s: firmware TX rate %s\n",
				    device_xname(sc->sc_dev), rb);
			}
			break;
		}

		case IWX_WIDE_ID(IWX_DATA_PATH_GROUP, IWX_RLC_CONFIG_CMD):
			break;

		/*
		 * Ignore for now. The Linux driver only acts on this request
		 * with 160Mhz channels in 11ax mode.
		 */
		case IWX_WIDE_ID(IWX_DATA_PATH_GROUP,
		    IWX_THERMAL_DUAL_CHAIN_REQUEST):
			DPRINTF(("%s: thermal dual-chain request received\n",
			    device_xname(sc->sc_dev)));
			break;

		/* undocumented notification from iwx-ty-a0-gf-a0-77 image */
		case IWX_WIDE_ID(IWX_DATA_PATH_GROUP, 0xf8):
			break;

		/* undocumented notification from iwx-bz-b0-gf-a0-92 image */
		case IWX_WIDE_ID(IWX_SYSTEM_GROUP, 0xfc):
			break;

		case IWX_WIDE_ID(IWX_REGULATORY_AND_NVM_GROUP,
		    IWX_PNVM_INIT_COMPLETE):
			sc->sc_init_complete |= IWX_PNVM_COMPLETE;
			wakeup(&sc->sc_init_complete);
			break;

		case IWX_WIDE_ID(IWX_SYSTEM_GROUP, IWX_SYSTEM_STATISTICS_CMD):
			break;
	
		case IWX_WIDE_ID(IWX_SYSTEM_GROUP,
		    IWX_SYSTEM_STATISTICS_END_NOTIF): {
			struct iwx_system_statistics_end_notif *notif;
			SYNC_RESP_STRUCT(notif, pkt);
			sc->sc_system_stats_cleared = 1;
			wakeup(&sc->sc_system_stats_cleared);
			break;
		}
	
		case IWX_WIDE_ID(IWX_STATISTICS_GROUP,
		    IWX_STATISTICS_OPER_NOTIF): {
			struct iwx_system_statistics_notif_oper *notif;
			SYNC_RESP_STRUCT(notif, pkt);
			break;
		}

		case IWX_WIDE_ID(IWX_STATISTICS_GROUP,
		    IWX_STATISTICS_OPER_PART1_NOTIF): {
			struct iwx_system_statistics_part1_notif_oper *notif;
			SYNC_RESP_STRUCT(notif, pkt);
			break;
		}

		case IWX_WIDE_ID(IWX_BT_COEX_GROUP, IWX_PROFILE_NOTIF):
			break;

		default:
			handled = 0;
			printf("%s: unhandled firmware response 0x%x/0x%x "
			    "rx ring %d[%d]\n",
			    device_xname(sc->sc_dev), code, pkt->len_n_flags,
			    (qid & ~0x80), idx);
			break;
		}

		/*
		 * uCode sets bit 0x80 when it originates the notification,
		 * i.e. when the notification is not a direct response to a
		 * command sent by the driver.
		 * For example, uCode issues IWX_REPLY_RX when it sends a
		 * received frame to the driver.
		 */
		if (handled && !(qid & (1 << 7))) {
			iwx_cmd_done(sc, qid, idx, code);
		}

		offset += roundup(len, IWX_FH_RSCSR_FRAME_ALIGN);

		/* AX210 devices ship only one packet per Rx buffer. */
		if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210)
			break;
	}

	if (m0 && m0 != data->m)
		m_freem(m0);
}

void
iwx_notif_intr(struct iwx_softc *sc)
{
	uint16_t hw;

	bus_dmamap_sync(sc->sc_dmat, sc->rxq.stat_dma.map,
	    0, sc->rxq.stat_dma.size, BUS_DMASYNC_POSTREAD);

	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210) {
		uint16_t *status = sc->rxq.stat_dma.vaddr;
		hw = le16toh(*status) & 0xfff;
	} else
		hw = le16toh(sc->rxq.stat->closed_rb_num) & 0xfff;
	hw &= (IWX_RX_MQ_RING_COUNT - 1);
	while (sc->rxq.cur != hw) {
		struct iwx_rx_data *data = &sc->rxq.data[sc->rxq.cur];
		iwx_rx_pkt(sc, data);
		sc->rxq.cur = (sc->rxq.cur + 1) % IWX_RX_MQ_RING_COUNT;
	}

	/*
	 * Tell the firmware what we have processed.
	 * Seems like the hardware gets upset unless we align the write by 8??
	 */
	hw = (hw == 0) ? IWX_RX_MQ_RING_COUNT - 1 : hw - 1;
	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_BZ) {
		IWX_WRITE(sc, IWX_HBUS_TARG_WRPTR,
		    (hw & ~7) | IWX_HBUS_TARG_WRPTR_RX_Q(0));
	} else
		IWX_WRITE(sc, IWX_RFH_Q0_FRBDCB_WIDX_TRG, hw & ~7);
}

int
iwx_intr_soft(struct iwx_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ifnet *ifp = IC2IFP(ic);
	uint32_t r1;
	int handled = 0, r2, rv = 0;

	if (sc->sc_flags & IWX_FLAG_USE_ICT) {
		uint32_t *ict = sc->ict_dma.vaddr;
		int tmp;

		tmp = htole32(ict[sc->ict_cur]);
		if (!tmp)
			goto out_ena;

		/*
		 * ok, there was something.  keep plowing until we have all.
		 */
		r1 = r2 = 0;
		while (tmp) {
			r1 |= tmp;
			ict[sc->ict_cur] = 0;
			sc->ict_cur = (sc->ict_cur+1) % IWX_ICT_COUNT;
			tmp = htole32(ict[sc->ict_cur]);
		}

		/* this is where the fun begins.  don't ask */
		if (r1 == 0xffffffff)
			r1 = 0;

		/* i am not expected to understand this */
		if (r1 & 0xc0000)
			r1 |= 0x8000;
		r1 = (0xff & r1) | ((0xff00 & r1) << 16);
	} else {
		r1 = IWX_READ(sc, IWX_CSR_INT);
		if (r1 == 0xffffffff || (r1 & 0xfffffff0) == 0xa5a5a5a0)
			goto out;
		r2 = IWX_READ(sc, IWX_CSR_FH_INT_STATUS);
	}
	if (r1 == 0 && r2 == 0) {
		goto out_ena;
	}

	IWX_WRITE(sc, IWX_CSR_INT, r1 | ~sc->sc_intmask);

	/* RF-kill may coalesce with a fatal cause and take its early exit. */
	if (r1 & (IWX_CSR_INT_BIT_RF_KILL | IWX_CSR_INT_BIT_SW_ERR |
	    IWX_CSR_INT_BIT_HW_ERR))
		ieee80211_sae_retire(ic);

	if (r1 & IWX_CSR_INT_BIT_ALIVE) {
		int i;

		/* Firmware has now configured the RFH. */
		for (i = 0; i < IWX_RX_MQ_RING_COUNT; i++)
			iwx_update_rx_desc(sc, &sc->rxq, i);
		IWX_WRITE(sc, IWX_RFH_Q0_FRBDCB_WIDX_TRG, 8);
	}

	handled |= (r1 & (IWX_CSR_INT_BIT_ALIVE /*| IWX_CSR_INT_BIT_SCD*/));

	if (r1 & IWX_CSR_INT_BIT_RF_KILL) {
		iwx_check_rfkill(sc);
		task_add(sc->sc_initq, &sc->init_task);
		rv = 1;
		goto out_ena;
	}

	if (r1 & IWX_CSR_INT_BIT_SW_ERR) {
		if (ifp->if_flags & IFF_DEBUG) {
			iwx_nic_error(sc);
			iwx_dump_driver_status(sc);
		}
		printf("%s: fatal firmware error\n", device_xname(sc->sc_dev));
		if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) == 0) {
			sc->sc_fw_err = true;
			task_add(sc->sc_initq, &sc->init_task);
		}
		rv = 1;
		goto out;

	}

	if (r1 & IWX_CSR_INT_BIT_HW_ERR) {
		printf("%s: hardware error, stopping device \n", device_xname(sc->sc_dev));
		if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) == 0) {
			sc->sc_flags |= IWX_FLAG_HW_ERR;
			task_add(sc->sc_initq, &sc->init_task);
		}
		rv = 1;
		goto out;
	}

	/* firmware chunk loaded */
	if (r1 & IWX_CSR_INT_BIT_FH_TX) {
		IWX_WRITE(sc, IWX_CSR_FH_INT_STATUS, IWX_CSR_FH_INT_TX_MASK);
		handled |= IWX_CSR_INT_BIT_FH_TX;

		sc->sc_fw_chunk_done = 1;
		wakeup(&sc->sc_fw);
	}

	if (r1 & (IWX_CSR_INT_BIT_FH_RX | IWX_CSR_INT_BIT_SW_RX |
	    IWX_CSR_INT_BIT_RX_PERIODIC)) {
		if (r1 & (IWX_CSR_INT_BIT_FH_RX | IWX_CSR_INT_BIT_SW_RX)) {
			handled |= (IWX_CSR_INT_BIT_FH_RX | IWX_CSR_INT_BIT_SW_RX);
			IWX_WRITE(sc, IWX_CSR_FH_INT_STATUS, IWX_CSR_FH_INT_RX_MASK);
		}
		if (r1 & IWX_CSR_INT_BIT_RX_PERIODIC) {
			handled |= IWX_CSR_INT_BIT_RX_PERIODIC;
			IWX_WRITE(sc, IWX_CSR_INT, IWX_CSR_INT_BIT_RX_PERIODIC);
		}

		/* Disable periodic interrupt; we use it as just a one-shot. */
		IWX_WRITE_1(sc, IWX_CSR_INT_PERIODIC_REG, IWX_CSR_INT_PERIODIC_DIS);

		/*
		 * Enable periodic interrupt in 8 msec only if we received
		 * real RX interrupt (instead of just periodic int), to catch
		 * any dangling Rx interrupt.  If it was just the periodic
		 * interrupt, there was no dangling Rx activity, and no need
		 * to extend the periodic interrupt; one-shot is enough.
		 */
		if (r1 & (IWX_CSR_INT_BIT_FH_RX | IWX_CSR_INT_BIT_SW_RX))
			IWX_WRITE_1(sc, IWX_CSR_INT_PERIODIC_REG,
			    IWX_CSR_INT_PERIODIC_ENA);

		iwx_notif_intr(sc);
	}

	rv = (handled != 0);

 out_ena:
	iwx_restore_interrupts(sc);
 out:
	return rv;
}

int
iwx_intr_msix_soft(struct iwx_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ifnet *ifp = IC2IFP(ic);
	uint32_t inta_fh, inta_hw;
	int vector = 0;

	inta_fh = IWX_READ(sc, IWX_CSR_MSIX_FH_INT_CAUSES_AD);
	inta_hw = IWX_READ(sc, IWX_CSR_MSIX_HW_INT_CAUSES_AD);
	IWX_WRITE(sc, IWX_CSR_MSIX_FH_INT_CAUSES_AD, inta_fh);
	IWX_WRITE(sc, IWX_CSR_MSIX_HW_INT_CAUSES_AD, inta_hw);
	inta_fh &= sc->sc_fh_mask;
	inta_hw &= sc->sc_hw_mask;

	/* Fatal and RF-kill causes fence native RX before coalesced RX work. */
	if ((inta_fh & IWX_MSIX_FH_INT_CAUSES_FH_ERR) ||
	    (inta_hw & (IWX_MSIX_HW_INT_CAUSES_REG_TOP_FATAL_ERR |
	    IWX_MSIX_HW_INT_CAUSES_REG_SW_ERR |
	    IWX_MSIX_HW_INT_CAUSES_REG_SW_ERR_V2 |
	    IWX_MSIX_HW_INT_CAUSES_REG_HW_ERR |
	    IWX_MSIX_HW_INT_CAUSES_REG_RF_KILL)))
		ieee80211_sae_retire(ic);

	if (inta_fh & IWX_MSIX_FH_INT_CAUSES_Q0 ||
	    inta_fh & IWX_MSIX_FH_INT_CAUSES_Q1) {
		iwx_notif_intr(sc);
	}

	/* firmware chunk loaded */
	if (inta_fh & IWX_MSIX_FH_INT_CAUSES_D2S_CH0_NUM) {
		sc->sc_fw_chunk_done = 1;
		wakeup(&sc->sc_fw);
	}

	if (inta_hw & IWX_MSIX_HW_INT_CAUSES_REG_TOP_FATAL_ERR) {
		printf("%s: fatal hardware error\n", device_xname(sc->sc_dev));
		if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) == 0)
			task_add(sc->sc_initq, &sc->init_task);
		return 1;
	}

	if ((inta_fh & IWX_MSIX_FH_INT_CAUSES_FH_ERR) ||
	    (inta_hw & IWX_MSIX_HW_INT_CAUSES_REG_SW_ERR) ||
	    (inta_hw & IWX_MSIX_HW_INT_CAUSES_REG_SW_ERR_V2)) {
		if (ifp->if_flags & IFF_DEBUG) {
			iwx_nic_error(sc);
			iwx_dump_driver_status(sc);
		}
		printf("%s: fatal firmware error\n", device_xname(sc->sc_dev));
		if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) == 0) {
			sc->sc_fw_err = true;
			task_add(sc->sc_initq, &sc->init_task);
		}
		return 1;
	}

	if (inta_hw & IWX_MSIX_HW_INT_CAUSES_REG_RF_KILL) {
		iwx_check_rfkill(sc);
		task_add(sc->sc_initq, &sc->init_task);
	}

	if (inta_hw & IWX_MSIX_HW_INT_CAUSES_REG_HW_ERR) {
		printf("%s: hardware error, stopping device \n", device_xname(sc->sc_dev));
		if ((sc->sc_flags & IWX_FLAG_SHUTDOWN) == 0) {
			sc->sc_flags |= IWX_FLAG_HW_ERR;
			task_add(sc->sc_initq, &sc->init_task);
		}
		return 1;
	}

	if (inta_hw & IWX_MSIX_HW_INT_CAUSES_REG_ALIVE) {
		int i;

		/* Firmware has now configured the RFH. */
		for (i = 0; i < IWX_RX_MQ_RING_COUNT; i++)
			iwx_update_rx_desc(sc, &sc->rxq, i);
		if (sc->sc_device_family >= IWX_DEVICE_FAMILY_BZ) {
			IWX_WRITE(sc, IWX_HBUS_TARG_WRPTR,
			    8 | IWX_HBUS_TARG_WRPTR_RX_Q(0));
		} else
			IWX_WRITE(sc, IWX_RFH_Q0_FRBDCB_WIDX_TRG, 8);
	}

	/*
	 * Before sending the interrupt the HW disables it to prevent
	 * a nested interrupt. This is done by writing 1 to the corresponding
	 * bit in the mask register. After handling the interrupt, it should be
	 * re-enabled by clearing this bit. This register is defined as
	 * write 1 clear (W1C) register, meaning that it's being clear
	 * by writing 1 to the bit.
	 */
	IWX_WRITE(sc, IWX_CSR_MSIX_AUTOMASK_ST_AD, 1 << vector);
	return 1;
}

/*
 * Interrupt handling.  net80211 asserts that ieee80211_input() does not run
 * in hard interrupt context, so the hard handlers only silence the device and
 * hand the work to a soft interrupt.  The MSI-X vector stays masked by the
 * hardware until iwx_intr_msix_soft() writes IWX_CSR_MSIX_AUTOMASK_ST_AD.
 * The legacy handler leaves IWX_CSR_INT_MASK at zero until
 * iwx_restore_interrupts() runs in iwx_intr_soft().
 */
int
iwx_intr(void *arg)
{
	struct iwx_softc *sc = arg;

	IWX_WRITE(sc, IWX_CSR_INT_MASK, 0);
	softint_schedule(sc->sc_soft_ih);
	return 1;
}

int
iwx_intr_msix(void *arg)
{
	struct iwx_softc *sc = arg;

	softint_schedule(sc->sc_soft_ih);
	return 1;
}

void
iwx_softintr(void *arg)
{
	struct iwx_softc *sc = arg;

	if (sc->sc_msix)
		iwx_intr_msix_soft(sc);
	else
		iwx_intr_soft(sc);
}

typedef void *iwx_match_t;

static const uint16_t iwx_products[] = {
	PCI_PRODUCT_INTEL_WL_22500_1,
	PCI_PRODUCT_INTEL_WL_22500_2,
	PCI_PRODUCT_INTEL_WL_22500_3,
	PCI_PRODUCT_INTEL_WL_22500_4,
	PCI_PRODUCT_INTEL_WL_22500_5,
	PCI_PRODUCT_INTEL_WL_22500_6,
	PCI_PRODUCT_INTEL_WL_22500_7,
	PCI_PRODUCT_INTEL_WL_22500_8,
	PCI_PRODUCT_INTEL_WL_22500_9,
	PCI_PRODUCT_INTEL_WL_22500_10,
	PCI_PRODUCT_INTEL_WL_22500_11,
	PCI_PRODUCT_INTEL_WL_22500_12,
	PCI_PRODUCT_INTEL_WL_22500_13,
	PCI_PRODUCT_INTEL_WL_22500_14,
	PCI_PRODUCT_INTEL_WL_22500_15,
	PCI_PRODUCT_INTEL_WL_22500_16,
	PCI_PRODUCT_INTEL_WL_22500_17,
	PCI_PRODUCT_INTEL_WL_22500_18,
	PCI_PRODUCT_INTEL_WIFI7,	/* BE200: GL MAC with FM radio */
};

int
iwx_match(struct device *parent, cfdata_t match __unused, void *aux)
{
	struct pci_attach_args *pa = aux;
	size_t i;

	if (PCI_VENDOR(pa->pa_id) != PCI_VENDOR_INTEL)
		return 0;

	for (i = 0; i < nitems(iwx_products); i++)
		if (PCI_PRODUCT(pa->pa_id) == iwx_products[i])
			return 1;

	return 0;
}

/*
 * The device info table below contains device-specific config overrides.
 * The most important parameter derived from this table is the name of the
 * firmware image to load.
 *
 * The Linux iwlwifi driver uses an "old" and a "new" device info table.
 * The "old" table matches devices based on PCI vendor/product IDs only.
 * The "new" table extends this with various device parameters derived
 * from MAC type, and RF type.
 *
 * In iwlwifi "old" and "new" tables share the same array, where "old"
 * entries contain dummy values for data defined only for "new" entries.
 * As of 2022, Linux developers are still in the process of moving entries
 * from "old" to "new" style and it looks like this effort has stalled in
 * in some work-in-progress state for quite a while. Linux commits moving
 * entries from "old" to "new" have at times been reverted due to regressions.
 * Part of this complexity comes from iwlwifi supporting both iwm(4) and iwx(4)
 * devices in the same driver.
 *
 * Our table below contains mostly "new" entries declared in iwlwifi
 * with the _IWL_DEV_INFO() macro (with a leading underscore).
 * Other devices are matched based on PCI vendor/product ID as usual,
 * unless matching specific PCI subsystem vendor/product IDs is required.
 *
 * Some "old"-style entries are required to identify the firmware image to use.
 * Others might be used to print a specific marketing name into Linux dmesg,
 * but we can't be sure whether the corresponding devices would be matched
 * correctly in the absence of their entries. So we include them just in case.
 */

struct iwx_dev_info {
	uint16_t device;
	uint16_t subdevice;
	uint16_t mac_type;
	uint16_t rf_type;
	uint8_t mac_step;
	uint8_t rf_id;
	uint8_t no_160;
	uint8_t cores;
	uint8_t cdb;
	uint8_t jacket;
	const struct iwx_device_cfg *cfg;
};

#define _IWX_DEV_INFO(_device, _subdevice, _mac_type, _mac_step, _rf_type, \
		      _rf_id, _no_160, _cores, _cdb, _jacket, _cfg) \
	{ .device = (_device), .subdevice = (_subdevice), .cfg = &(_cfg),  \
	  .mac_type = _mac_type, .rf_type = _rf_type,	   \
	  .no_160 = _no_160, .cores = _cores, .rf_id = _rf_id,		   \
	  .mac_step = _mac_step, .cdb = _cdb, .jacket = _jacket }

#define IWX_DEV_INFO(_device, _subdevice, _cfg) \
	_IWX_DEV_INFO(_device, _subdevice, IWX_CFG_ANY, IWX_CFG_ANY,	   \
		      IWX_CFG_ANY, IWX_CFG_ANY, IWX_CFG_ANY, IWX_CFG_ANY,  \
		      IWX_CFG_ANY, IWX_CFG_ANY, _cfg)

/*
 * When adding entries to this table keep in mind that entries must
 * be listed in the same order as in the Linux driver. Code walks this
 * table backwards and uses the first matching entry it finds.
 * Device firmware must be available in fw_update(8).
 */
static const struct iwx_dev_info iwx_dev_info_table[] = {
	/* So with HR */
	IWX_DEV_INFO(0x2725, 0x0090, iwx_2ax_cfg_so_gf_a0),
	IWX_DEV_INFO(0x2725, 0x0020, iwx_2ax_cfg_ty_gf_a0),
	IWX_DEV_INFO(0x2725, 0x2020, iwx_2ax_cfg_ty_gf_a0),
	IWX_DEV_INFO(0x2725, 0x0024, iwx_2ax_cfg_ty_gf_a0),
	IWX_DEV_INFO(0x2725, 0x0310, iwx_2ax_cfg_ty_gf_a0),
	IWX_DEV_INFO(0x2725, 0x0510, iwx_2ax_cfg_ty_gf_a0),
	IWX_DEV_INFO(0x2725, 0x0A10, iwx_2ax_cfg_ty_gf_a0),
	IWX_DEV_INFO(0x2725, 0xE020, iwx_2ax_cfg_ty_gf_a0),
	IWX_DEV_INFO(0x2725, 0xE024, iwx_2ax_cfg_ty_gf_a0),
	IWX_DEV_INFO(0x2725, 0x4020, iwx_2ax_cfg_ty_gf_a0),
	IWX_DEV_INFO(0x2725, 0x6020, iwx_2ax_cfg_ty_gf_a0),
	IWX_DEV_INFO(0x2725, 0x6024, iwx_2ax_cfg_ty_gf_a0),
	IWX_DEV_INFO(0x2725, 0x1673, iwx_2ax_cfg_ty_gf_a0), /* killer_1675w */
	IWX_DEV_INFO(0x2725, 0x1674, iwx_2ax_cfg_ty_gf_a0), /* killer_1675x */
	IWX_DEV_INFO(0x51f0, 0x1691, iwx_2ax_cfg_so_gf4_a0), /* killer_1690s */
	IWX_DEV_INFO(0x51f0, 0x1692, iwx_2ax_cfg_so_gf4_a0), /* killer_1690i */
	IWX_DEV_INFO(0x51f1, 0x1691, iwx_2ax_cfg_so_gf4_a0),
	IWX_DEV_INFO(0x51f1, 0x1692, iwx_2ax_cfg_so_gf4_a0),
	IWX_DEV_INFO(0x54f0, 0x1691, iwx_2ax_cfg_so_gf4_a0), /* killer_1690s */
	IWX_DEV_INFO(0x54f0, 0x1692, iwx_2ax_cfg_so_gf4_a0), /* killer_1690i */
	IWX_DEV_INFO(0x7a70, 0x0090, iwx_2ax_cfg_so_gf_a0_long),
	IWX_DEV_INFO(0x7a70, 0x0098, iwx_2ax_cfg_so_gf_a0_long),
	IWX_DEV_INFO(0x7a70, 0x00b0, iwx_2ax_cfg_so_gf4_a0_long),
	IWX_DEV_INFO(0x7a70, 0x0310, iwx_2ax_cfg_so_gf_a0_long),
	IWX_DEV_INFO(0x7a70, 0x0510, iwx_2ax_cfg_so_gf_a0_long),
	IWX_DEV_INFO(0x7a70, 0x0a10, iwx_2ax_cfg_so_gf_a0_long),
	IWX_DEV_INFO(0x7af0, 0x0090, iwx_2ax_cfg_so_gf_a0),
	IWX_DEV_INFO(0x7af0, 0x0098, iwx_2ax_cfg_so_gf_a0),
	IWX_DEV_INFO(0x7af0, 0x00b0, iwx_2ax_cfg_so_gf4_a0),
	IWX_DEV_INFO(0x7a70, 0x1691, iwx_2ax_cfg_so_gf4_a0), /* killer_1690s */
	IWX_DEV_INFO(0x7a70, 0x1692, iwx_2ax_cfg_so_gf4_a0), /* killer_1690i */
	IWX_DEV_INFO(0x7af0, 0x0310, iwx_2ax_cfg_so_gf_a0),
	IWX_DEV_INFO(0x7af0, 0x0510, iwx_2ax_cfg_so_gf_a0),
	IWX_DEV_INFO(0x7af0, 0x0a10, iwx_2ax_cfg_so_gf_a0),
	IWX_DEV_INFO(0x7f70, 0x1691, iwx_2ax_cfg_so_gf4_a0), /* killer_1690s */
	IWX_DEV_INFO(0x7f70, 0x1692, iwx_2ax_cfg_so_gf4_a0), /* killer_1690i */

	/* So with GF2 */
	IWX_DEV_INFO(0x2726, 0x1671, iwx_2ax_cfg_so_gf_a0), /* killer_1675s */
	IWX_DEV_INFO(0x2726, 0x1672, iwx_2ax_cfg_so_gf_a0), /* killer_1675i */
	IWX_DEV_INFO(0x51f0, 0x1671, iwx_2ax_cfg_so_gf_a0), /* killer_1675s */
	IWX_DEV_INFO(0x51f0, 0x1672, iwx_2ax_cfg_so_gf_a0), /* killer_1675i */
	IWX_DEV_INFO(0x54f0, 0x1671, iwx_2ax_cfg_so_gf_a0), /* killer_1675s */
	IWX_DEV_INFO(0x54f0, 0x1672, iwx_2ax_cfg_so_gf_a0), /* killer_1675i */
	IWX_DEV_INFO(0x7a70, 0x1671, iwx_2ax_cfg_so_gf_a0), /* killer_1675s */
	IWX_DEV_INFO(0x7a70, 0x1672, iwx_2ax_cfg_so_gf_a0), /* killer_1675i */
	IWX_DEV_INFO(0x7af0, 0x1671, iwx_2ax_cfg_so_gf_a0), /* killer_1675s */
	IWX_DEV_INFO(0x7af0, 0x1672, iwx_2ax_cfg_so_gf_a0), /* killer_1675i */
	IWX_DEV_INFO(0x7f70, 0x1671, iwx_2ax_cfg_so_gf_a0), /* killer_1675s */
	IWX_DEV_INFO(0x7f70, 0x1672, iwx_2ax_cfg_so_gf_a0), /* killer_1675i */

	/* MA with GF2 */
	IWX_DEV_INFO(0x7e40, 0x1671, iwx_cfg_ma_b0_gf_a0), /* killer_1675s */
	IWX_DEV_INFO(0x7e40, 0x1672, iwx_cfg_ma_b0_gf_a0), /* killer_1675i */

	/* Qu with Jf, C step */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_QU, IWX_SILICON_C_STEP,
		      IWX_CFG_RF_TYPE_JF1, IWX_CFG_RF_ID_JF1,
		      IWX_CFG_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_9560_qu_c0_jf_b0_cfg), /* 9461_160 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_QU, IWX_SILICON_C_STEP,
		      IWX_CFG_RF_TYPE_JF1, IWX_CFG_RF_ID_JF1,
		      IWX_CFG_NO_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_9560_qu_c0_jf_b0_cfg), /* iwl9461 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_QU, IWX_SILICON_C_STEP,
		      IWX_CFG_RF_TYPE_JF1, IWX_CFG_RF_ID_JF1_DIV,
		      IWX_CFG_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_9560_qu_c0_jf_b0_cfg), /* 9462_160 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_QU, IWX_SILICON_C_STEP,
		      IWX_CFG_RF_TYPE_JF1, IWX_CFG_RF_ID_JF1_DIV,
		      IWX_CFG_NO_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_9560_qu_c0_jf_b0_cfg), /* 9462 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_QU, IWX_SILICON_C_STEP,
		      IWX_CFG_RF_TYPE_JF2, IWX_CFG_RF_ID_JF,
		      IWX_CFG_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_9560_qu_c0_jf_b0_cfg), /* 9560_160 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_QU, IWX_SILICON_C_STEP,
		      IWX_CFG_RF_TYPE_JF2, IWX_CFG_RF_ID_JF,
		      IWX_CFG_NO_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_9560_qu_c0_jf_b0_cfg), /* 9560 */
	_IWX_DEV_INFO(IWX_CFG_ANY, 0x1551,
		      IWX_CFG_MAC_TYPE_QU, IWX_SILICON_C_STEP,
		      IWX_CFG_RF_TYPE_JF2, IWX_CFG_RF_ID_JF,
		      IWX_CFG_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY,
		      iwx_9560_qu_c0_jf_b0_cfg), /* 9560_killer_1550s */
	_IWX_DEV_INFO(IWX_CFG_ANY, 0x1552,
		      IWX_CFG_MAC_TYPE_QU, IWX_SILICON_C_STEP,
		      IWX_CFG_RF_TYPE_JF2, IWX_CFG_RF_ID_JF,
		      IWX_CFG_NO_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY,
		      iwx_9560_qu_c0_jf_b0_cfg), /* 9560_killer_1550i */

	/* QuZ with Jf */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_QUZ, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_JF2, IWX_CFG_RF_ID_JF,
		      IWX_CFG_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_9560_quz_a0_jf_b0_cfg), /* 9461_160 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_QUZ, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_JF2, IWX_CFG_RF_ID_JF,
		      IWX_CFG_NO_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_9560_quz_a0_jf_b0_cfg), /* 9461 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_QUZ, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_JF1, IWX_CFG_RF_ID_JF1_DIV,
		      IWX_CFG_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_9560_quz_a0_jf_b0_cfg), /* 9462_160 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_QUZ, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_JF1, IWX_CFG_RF_ID_JF1_DIV,
		      IWX_CFG_NO_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_9560_quz_a0_jf_b0_cfg), /* 9462 */
	_IWX_DEV_INFO(IWX_CFG_ANY, 0x1551,
		      IWX_CFG_MAC_TYPE_QUZ, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_JF2, IWX_CFG_RF_ID_JF,
		      IWX_CFG_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY,
		      iwx_9560_quz_a0_jf_b0_cfg), /* killer_1550s */
	_IWX_DEV_INFO(IWX_CFG_ANY, 0x1552,
		      IWX_CFG_MAC_TYPE_QUZ, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_JF2, IWX_CFG_RF_ID_JF,
		      IWX_CFG_NO_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY,
		      iwx_9560_quz_a0_jf_b0_cfg), /* 9560_killer_1550i */

	/* Qu with Hr, B step */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_QU, IWX_SILICON_B_STEP,
		      IWX_CFG_RF_TYPE_HR1, IWX_CFG_ANY,
		      IWX_CFG_ANY, IWX_CFG_ANY, IWX_CFG_NO_CDB, IWX_CFG_ANY,
		      iwx_qu_b0_hr1_b0), /* AX101 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_QU, IWX_SILICON_B_STEP,
		      IWX_CFG_RF_TYPE_HR2, IWX_CFG_ANY,
		      IWX_CFG_NO_160, IWX_CFG_ANY, IWX_CFG_NO_CDB, IWX_CFG_ANY,
		      iwx_qu_b0_hr_b0), /* AX203 */

	/* Qu with Hr, C step */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_QU, IWX_SILICON_C_STEP,
		      IWX_CFG_RF_TYPE_HR1, IWX_CFG_ANY,
		      IWX_CFG_ANY, IWX_CFG_ANY, IWX_CFG_NO_CDB, IWX_CFG_ANY,
		      iwx_qu_c0_hr1_b0), /* AX101 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_QU, IWX_SILICON_C_STEP,
		      IWX_CFG_RF_TYPE_HR2, IWX_CFG_ANY,
		      IWX_CFG_NO_160, IWX_CFG_ANY, IWX_CFG_NO_CDB, IWX_CFG_ANY,
		      iwx_qu_c0_hr_b0), /* AX203 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_QU, IWX_SILICON_C_STEP,
		      IWX_CFG_RF_TYPE_HR2, IWX_CFG_ANY,
		      IWX_CFG_160, IWX_CFG_ANY, IWX_CFG_NO_CDB, IWX_CFG_ANY,
		      iwx_qu_c0_hr_b0), /* AX201 */

	/* QuZ with Hr */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_QUZ, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_HR1, IWX_CFG_ANY,
		      IWX_CFG_ANY, IWX_CFG_ANY, IWX_CFG_NO_CDB, IWX_CFG_ANY,
		      iwx_quz_a0_hr1_b0), /* AX101 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_QUZ, IWX_SILICON_B_STEP,
		      IWX_CFG_RF_TYPE_HR2, IWX_CFG_ANY,
		      IWX_CFG_NO_160, IWX_CFG_ANY, IWX_CFG_NO_CDB, IWX_CFG_ANY,
		      iwx_cfg_quz_a0_hr_b0), /* AX203 */

	/* SoF with JF2 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_SOF, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_JF2, IWX_CFG_RF_ID_JF,
		      IWX_CFG_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_2ax_cfg_so_jf_b0), /* 9560_160 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_SOF, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_JF2, IWX_CFG_RF_ID_JF,
		      IWX_CFG_NO_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_2ax_cfg_so_jf_b0), /* 9560 */

	/* SoF with JF */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_SOF, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_JF1, IWX_CFG_RF_ID_JF1,
		      IWX_CFG_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_2ax_cfg_so_jf_b0), /* 9461_160 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_SOF, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_JF1, IWX_CFG_RF_ID_JF1_DIV,
		      IWX_CFG_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_2ax_cfg_so_jf_b0), /* 9462_160 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_SOF, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_JF1, IWX_CFG_RF_ID_JF1,
		      IWX_CFG_NO_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_2ax_cfg_so_jf_b0), /* 9461_name */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_SOF, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_JF1, IWX_CFG_RF_ID_JF1_DIV,
		      IWX_CFG_NO_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_2ax_cfg_so_jf_b0), /* 9462 */

	/* So with Hr */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_SO, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_HR2, IWX_CFG_ANY,
		      IWX_CFG_NO_160, IWX_CFG_ANY, IWX_CFG_NO_CDB, IWX_CFG_ANY,
		      iwx_cfg_so_a0_hr_b0), /* AX203 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_SO, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_HR1, IWX_CFG_ANY,
		      IWX_CFG_NO_160, IWX_CFG_ANY, IWX_CFG_NO_CDB, IWX_CFG_ANY,
		      iwx_cfg_so_a0_hr_b0), /* ax101 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_SO, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_HR2, IWX_CFG_ANY,
		      IWX_CFG_160, IWX_CFG_ANY, IWX_CFG_NO_CDB, IWX_CFG_ANY,
		      iwx_cfg_so_a0_hr_b0), /* ax201 */

	/* So-F with Hr */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_SOF, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_HR2, IWX_CFG_ANY,
		      IWX_CFG_NO_160, IWX_CFG_ANY, IWX_CFG_NO_CDB, IWX_CFG_ANY,
		      iwx_cfg_so_a0_hr_b0), /* AX203 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_SOF, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_HR1, IWX_CFG_ANY,
		      IWX_CFG_NO_160, IWX_CFG_ANY, IWX_CFG_NO_CDB, IWX_CFG_ANY,
		      iwx_cfg_so_a0_hr_b0), /* AX101 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_SOF, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_HR2, IWX_CFG_ANY,
		      IWX_CFG_160, IWX_CFG_ANY, IWX_CFG_NO_CDB, IWX_CFG_ANY,
		      iwx_cfg_so_a0_hr_b0), /* AX201 */

	/* So-F with GF */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_SOF, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_GF, IWX_CFG_ANY,
		      IWX_CFG_160, IWX_CFG_ANY, IWX_CFG_NO_CDB, IWX_CFG_ANY,
		      iwx_2ax_cfg_so_gf_a0), /* AX211 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_SOF, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_GF, IWX_CFG_ANY,
		      IWX_CFG_160, IWX_CFG_ANY, IWX_CFG_CDB, IWX_CFG_ANY,
		      iwx_2ax_cfg_so_gf4_a0), /* AX411 */

	/* So with GF */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_SO, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_GF, IWX_CFG_ANY,
		      IWX_CFG_160, IWX_CFG_ANY, IWX_CFG_NO_CDB, IWX_CFG_ANY,
		      iwx_2ax_cfg_so_gf_a0), /* AX211 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_SO, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_GF, IWX_CFG_ANY,
		      IWX_CFG_160, IWX_CFG_ANY, IWX_CFG_CDB, IWX_CFG_ANY,
		      iwx_2ax_cfg_so_gf4_a0), /* AX411 */

	/* So with JF2 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_SO, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_JF2, IWX_CFG_RF_ID_JF,
		      IWX_CFG_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_2ax_cfg_so_jf_b0), /* 9560_160 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_SO, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_JF2, IWX_CFG_RF_ID_JF,
		      IWX_CFG_NO_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_2ax_cfg_so_jf_b0), /* 9560 */

	/* So with JF */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_SO, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_JF1, IWX_CFG_RF_ID_JF1,
		      IWX_CFG_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_2ax_cfg_so_jf_b0), /* 9461_160 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_SO, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_JF1, IWX_CFG_RF_ID_JF1_DIV,
		      IWX_CFG_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_2ax_cfg_so_jf_b0), /* 9462_160 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_SO, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_JF1, IWX_CFG_RF_ID_JF1,
		      IWX_CFG_NO_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_2ax_cfg_so_jf_b0), /* iwl9461 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_SO, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_JF1, IWX_CFG_RF_ID_JF1_DIV,
		      IWX_CFG_NO_160, IWX_CFG_CORES_BT, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_2ax_cfg_so_jf_b0), /* 9462 */

	/* Ma */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_MA, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_HR2, IWX_CFG_ANY,
		      IWX_CFG_ANY, IWX_CFG_ANY, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_cfg_ma_b0_hr_b0), /* ax201 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_MA, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_GF, IWX_CFG_ANY,
		      IWX_CFG_ANY, IWX_CFG_ANY, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_cfg_ma_b0_gf_a0), /* ax211 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_MA, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_GF, IWX_CFG_ANY,
		      IWX_CFG_ANY, IWX_CFG_ANY, IWX_CFG_CDB,
		      IWX_CFG_ANY, iwx_cfg_ma_b0_gf4_a0), /* ax211 */
	_IWX_DEV_INFO(IWX_CFG_ANY, IWX_CFG_ANY,
		      IWX_CFG_MAC_TYPE_MA, IWX_CFG_ANY,
		      IWX_CFG_RF_TYPE_FM, IWX_CFG_ANY,
		      IWX_CFG_ANY, IWX_CFG_ANY, IWX_CFG_NO_CDB,
		      IWX_CFG_ANY, iwx_cfg_ma_a0_fm_a0), /* ax231 */
};

int
iwx_preinit(struct iwx_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ifnet *ifp = IC2IFP(ic);
	int err;

	err = iwx_prepare_card_hw(sc);
	if (err) {
		printf("%s: could not initialize hardware\n", device_xname(sc->sc_dev));
		return err;
	}

	if (sc->attached) {
		/* Update MAC in case the upper layers changed it. */
		IEEE80211_ADDR_COPY(sc->sc_ic.ic_myaddr, CLLADDR(ifp->if_sadl));
		return 0;
	}

	err = iwx_start_hw(sc);
	if (err) {
		printf("%s: could not initialize hardware\n", device_xname(sc->sc_dev));
		return err;
	}

	err = iwx_run_init_mvm_ucode(sc, 1);
	if (err)
		iwx_fw_err_report(sc);
	iwx_stop_device(sc);
	if (err)
		return err;

	/* Print version info and MAC address on first successful fw load. */
	sc->attached = 1;
	if (sc->sc_pnvm_ver) {
		printf("%s: hw rev 0x%x, fw %s, pnvm %08x, "
		    "address %s\n",
		    device_xname(sc->sc_dev), sc->sc_hw_rev & IWX_CSR_HW_REV_TYPE_MSK,
		    sc->sc_fwver, sc->sc_pnvm_ver,
		    ether_sprintf(sc->sc_nvm.hw_addr));
	} else {
		printf("%s: hw rev 0x%x, fw %s, address %s\n",
		    device_xname(sc->sc_dev), sc->sc_hw_rev & IWX_CSR_HW_REV_TYPE_MSK,
		    sc->sc_fwver, ether_sprintf(sc->sc_nvm.hw_addr));
	}

#if defined(IWX_HT)
	if (sc->sc_nvm.sku_cap_11n_enable)
		iwx_setup_ht_rates(sc);
	if (sc->sc_nvm.sku_cap_11ac_enable)
		iwx_setup_vht_rates(sc);
#endif

	/* not all hardware can do 5GHz band */
	if (!sc->sc_nvm.sku_cap_band_52GHz_enable)
		memset(&ic->ic_sup_rates[IEEE80211_MODE_11A], 0,
		    sizeof(ic->ic_sup_rates[IEEE80211_MODE_11A]));


	return 0;
}

/*
 * Attach the interface once the firmware has reported the MAC address and
 * the channel map (NVM): ieee80211_ifattach() derives the supported modes
 * from ic_channels and the link address from ic_myaddr.  Same order as
 * iwm_config_complete().
 */
static void
iwx_config_complete(struct iwx_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ifnet *ifp = &sc->sc_ec.ec_if;
	int i;

	(void)i;
	if_initialize(ifp);
	ieee80211_ifattach(ic);
	/*
	 * NetBSD's ieee80211_ifattach() no longer turns WME on for
	 * C_WME drivers (#if 0); without it no WMM element is sent and
	 * the AP gives no QoS, which HT expects.
	 */
	if (ic->ic_caps & IEEE80211_C_WME)
		ic->ic_flags |= IEEE80211_F_WME;
	/* Use common softint-based if_input */
	ifp->if_percpuq = if_percpuq_create(ifp);
	if_register(ifp);

#if defined(IWX_HT)
	for (i = 0; i < nitems(sc->sc_rxba_data); i++) {
		struct iwx_rxba_data *rxba = &sc->sc_rxba_data[i];
		rxba->baid = IWX_RX_REORDER_DATA_INVALID_BAID;
		rxba->sc = sc;
		timeout_set(&rxba->session_timer, iwx_rx_ba_session_expired,
		    rxba);
		for (j = 0; j < nitems(rxba->entries); j++)
			ml_init(&rxba->entries[j].frames);
	}
#endif
	task_set(&sc->init_task, iwx_init_task, sc);
	task_set(&sc->restart_task, iwx_restart_task, sc);
	timeout_set(&sc->sc_restart_to, iwx_restart_timeout, sc);
	task_set(&sc->newstate_task, iwx_newstate_task, sc);
	task_set(&sc->mac_ctxt_task, iwx_mac_ctxt_task, sc);
	task_set(&sc->phy_ctxt_task, iwx_phy_ctxt_task, sc);
	task_set(&sc->mcc_task, iwx_mcc_task, sc);
	task_set(&sc->csa_task, iwx_csa_task, sc);
	task_set(&sc->scan_assoc_task, iwx_scan_assoc_task, sc);
	timeout_set(&sc->sc_csa_to, iwx_csa_timeout, sc);
	timeout_set(&sc->sc_scan_assoc_to, iwx_scan_assoc_timeout, sc);
	task_set(&sc->sc_ba_task, iwx_ba_task, sc);
	task_set(&sc->sc_txq_task, iwx_txq_task, sc);
#if defined(IWX_HT)
	task_set(&sc->ba_task, iwx_ba_task, sc);
	task_set(&sc->setkey_task, iwx_setkey_task, sc);
	task_set(&sc->bgscan_done_task, iwx_bgscan_done_task, sc);
#endif

	ic->ic_node_alloc = iwx_node_alloc;
#if defined(IWX_HT)
	ic->ic_bgscan_start = iwx_bgscan;
	ic->ic_bgscan_done = iwx_bgscan_done;
	ic->ic_set_key = iwx_set_key;
	ic->ic_delete_key = iwx_delete_key;
#endif

	/* Override 802.11 state transition machine. */
	sc->sc_newstate = ic->ic_newstate;
	ic->ic_newstate = iwx_newstate;
	sc->sc_recv_mgmt = ic->ic_recv_mgmt;
	ic->ic_recv_mgmt = iwx_recv_mgmt;
	iwx_sae_select(sc);
	sc->sc_ns_sae_serial = ieee80211_sae_serial(ic);
	ic->ic_updateslot = iwx_updateslot;
#if defined(IWX_HT)
	ic->ic_ampdu_rx_start = iwx_ampdu_rx_start;
	ic->ic_ampdu_rx_stop = iwx_ampdu_rx_stop;
	ic->ic_ampdu_tx_start = iwx_ampdu_tx_start;
	ic->ic_ampdu_tx_stop = NULL;
#endif

	mutex_init(&sc->sc_media_mtx, MUTEX_DEFAULT, IPL_SOFTNET);
	ieee80211_media_init_with_lock(ic, iwx_media_change,
	    iwx_media_status, &sc->sc_media_mtx);

	if (pmf_device_register(sc->sc_dev, NULL, NULL))
		pmf_class_network_register(sc->sc_dev, ifp);
	else
		printf("%s: couldn't establish power handler\n",
		    device_xname(sc->sc_dev));
}

void
iwx_attach_hook(struct device *self)
{
	struct iwx_softc *sc = device_private(self);

	KASSERT(!cold);

	if (iwx_preinit(sc) == 0)
		iwx_config_complete(sc);
}

const struct iwx_device_cfg *
iwx_find_device_cfg(struct iwx_softc *sc)
{
	pcireg_t sreg;
	pci_product_id_t sdev_id;
	uint16_t mac_type, rf_type;
	uint8_t mac_step, cdb, jacket, rf_id, no_160, cores;
	int i;

	sreg = pci_conf_read(sc->sc_pct, sc->sc_pcitag, PCI_SUBSYS_ID_REG);
	sdev_id = PCI_PRODUCT(sreg);
	mac_type = IWX_CSR_HW_REV_TYPE(sc->sc_hw_rev);
	mac_step = IWX_CSR_HW_REV_STEP(sc->sc_hw_rev << 2);
	rf_type = IWX_CSR_HW_RFID_TYPE(sc->sc_hw_rf_id);
	cdb = IWX_CSR_HW_RFID_IS_CDB(sc->sc_hw_rf_id);
	jacket = IWX_CSR_HW_RFID_IS_JACKET(sc->sc_hw_rf_id);

	rf_id = IWX_SUBDEVICE_RF_ID(sdev_id);
	no_160 = IWX_SUBDEVICE_NO_160(sdev_id);
	cores = IWX_SUBDEVICE_CORES(sdev_id);

	for (i = nitems(iwx_dev_info_table) - 1; i >= 0; i--) {
		const struct iwx_dev_info *dev_info = &iwx_dev_info_table[i];

		if (dev_info->device != (uint16_t)IWX_CFG_ANY &&
		    dev_info->device != sc->sc_pid)
			continue;

		if (dev_info->subdevice != (uint16_t)IWX_CFG_ANY &&
		    dev_info->subdevice != sdev_id)
			continue;

		if (dev_info->mac_type != (uint16_t)IWX_CFG_ANY &&
		    dev_info->mac_type != mac_type)
			continue;

		if (dev_info->mac_step != (uint8_t)IWX_CFG_ANY &&
		    dev_info->mac_step != mac_step)
			continue;

		if (dev_info->rf_type != (uint16_t)IWX_CFG_ANY &&
		    dev_info->rf_type != rf_type)
			continue;

		if (dev_info->cdb != (uint8_t)IWX_CFG_ANY &&
		    dev_info->cdb != cdb)
			continue;

		if (dev_info->jacket != (uint8_t)IWX_CFG_ANY &&
		    dev_info->jacket != jacket)
			continue;

		if (dev_info->rf_id != (uint8_t)IWX_CFG_ANY &&
		    dev_info->rf_id != rf_id)
			continue;

		if (dev_info->no_160 != (uint8_t)IWX_CFG_ANY &&
		    dev_info->no_160 != no_160)
			continue;

		if (dev_info->cores != (uint8_t)IWX_CFG_ANY &&
		    dev_info->cores != cores)
			continue;

		return dev_info->cfg;
	}

	return NULL;
}

void
iwx_get_crf_id(struct iwx_softc *sc)
{
	uint32_t val = 0;
	uint8_t step;

	/* Enable access to peripheral registers */
	val = iwx_read_umac_prph_unlocked(sc, IWX_WFPM_CTRL_REG);
	val |= IWX_WFPM_AUX_CTL_AUX_IF_MAC_OWNER_MSK;
	iwx_write_umac_prph_unlocked(sc, IWX_WFPM_CTRL_REG, val);

	/* Read crf info */
	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210)
		sc->sc_hw_crf_id = iwx_read_prph_unlocked(sc, IWX_SD_REG_VER_GEN2);
	else
		sc->sc_hw_crf_id = iwx_read_prph_unlocked(sc, IWX_SD_REG_VER);

	/* Read cnv info */
	sc->sc_hw_cnv_id = iwx_read_prph_unlocked(sc, IWX_CNVI_AUX_MISC_CHIP);

	/* For BZ-W, take B step also when A step is indicated */
	if (IWX_CSR_HW_REV_TYPE(sc->sc_hw_rev) == IWX_CFG_MAC_TYPE_BZ_W)
		step = IWX_SILICON_B_STEP;

	/* In BZ, the MAC step must be read from the CNVI aux register */
	if (IWX_CSR_HW_REV_TYPE(sc->sc_hw_rev) == IWX_CFG_MAC_TYPE_BZ) {
		step = IWX_CNVI_AUX_MISC_CHIP_MAC_STEP(sc->sc_hw_cnv_id);

		/* For BZ-U, take B step also when A step is indicated */
		if (IWX_CNVI_AUX_MISC_CHIP_PROD_TYPE(sc->sc_hw_cnv_id) ==
		    IWX_CNVI_AUX_MISC_CHIP_PROD_TYPE_BZ_U &&
		    step == IWX_SILICON_A_STEP)
			step = IWX_SILICON_B_STEP;
	}

	if (IWX_CSR_HW_REV_TYPE(sc->sc_hw_rev) == IWX_CFG_MAC_TYPE_BZ ||
	    IWX_CSR_HW_REV_TYPE(sc->sc_hw_rev) == IWX_CFG_MAC_TYPE_BZ_W)
		sc->sc_hw_rev |= step;

	DPRINTF(("%s: Detected crf-id 0x%x, cnv-id 0x%x\n", device_xname(sc->sc_dev),
	    sc->sc_hw_crf_id, sc->sc_hw_cnv_id));
}

void
iwx_attach(struct device *parent, struct device *self, void *aux)
{
	struct iwx_softc *sc = device_private(self);
	struct pci_attach_args *pa = aux;
	pcireg_t reg, memtype;
	char intrbuf[PCI_INTRSTR_LEN];
	struct ieee80211com *ic = &sc->sc_ic;
	struct ifnet *ifp = &sc->sc_ec.ec_if;
	const char *intrstr;
	const struct iwx_device_cfg *cfg;
	int err;
	int txq_i, i;
	size_t ctxt_info_size;

	sc->sc_dev = self;
	sc->sc_pid = PCI_PRODUCT(pa->pa_id);
	sc->sc_pct = pa->pa_pc;
	sc->sc_pcitag = pa->pa_tag;
	sc->sc_dmat = pa->pa_dmat;

	rw_init(&sc->ioctl_rwl);

	err = pci_get_capability(sc->sc_pct, sc->sc_pcitag,
	    PCI_CAP_PCIEXPRESS, &sc->sc_cap_off, NULL);
	if (err == 0) {
		printf("%s: PCIe capability structure not found!\n",
		    device_xname(sc->sc_dev));
		return;
	}

	/*
	 * We disable the RETRY_TIMEOUT register (0x41) to keep
	 * PCI Tx retries from interfering with C3 CPU state.
	 */
	reg = pci_conf_read(sc->sc_pct, sc->sc_pcitag, 0x40);
	pci_conf_write(sc->sc_pct, sc->sc_pcitag, 0x40, reg & ~0xff00);

	/* Enable bus-mastering: NetBSD leaves it to the driver (cf. iwm). */
	reg = pci_conf_read(sc->sc_pct, sc->sc_pcitag, PCI_COMMAND_STATUS_REG);
	reg |= PCI_COMMAND_MASTER_ENABLE;
	pci_conf_write(sc->sc_pct, sc->sc_pcitag, PCI_COMMAND_STATUS_REG, reg);

	memtype = pci_mapreg_type(pa->pa_pc, pa->pa_tag, PCI_MAPREG_START);
	err = pci_mapreg_map(pa, PCI_MAPREG_START, memtype, 0,
	    &sc->sc_st, &sc->sc_sh, NULL, &sc->sc_sz);
	if (err) {
		printf("%s: can't map mem space\n", device_xname(sc->sc_dev));
		return;
	}

	/*
	 * Install the interrupt handler.  Prefer one MSI-X vector with all
	 * causes mapped to it (the OpenBSD configuration, required in practice
	 * by BZ-family devices), then MSI, then INTx.
	 */
	{
		int counts[PCI_INTR_TYPE_SIZE] = {
			[PCI_INTR_TYPE_INTX] = 1,
			[PCI_INTR_TYPE_MSI] = 1,
			[PCI_INTR_TYPE_MSIX] = 1,
		};
		err = pci_intr_alloc(pa, &sc->sc_pihp, counts,
		    PCI_INTR_TYPE_MSIX);
	}
	if (err) {
		printf("%s: can't allocate interrupt\n",
		    device_xname(sc->sc_dev));
		return;
	}
	reg = pci_conf_read(sc->sc_pct, sc->sc_pcitag, PCI_COMMAND_STATUS_REG);
	if (pci_intr_type(sc->sc_pct, sc->sc_pihp[0]) == PCI_INTR_TYPE_INTX)
		reg &= ~PCI_COMMAND_INTERRUPT_DISABLE;
	else
		reg |= PCI_COMMAND_INTERRUPT_DISABLE;
	pci_conf_write(sc->sc_pct, sc->sc_pcitag, PCI_COMMAND_STATUS_REG, reg);
	intrstr = pci_intr_string(sc->sc_pct, sc->sc_pihp[0], intrbuf,
	    sizeof(intrbuf));
	sc->sc_msix = (pci_intr_type(sc->sc_pct, sc->sc_pihp[0]) ==
	    PCI_INTR_TYPE_MSIX);
	/*
	 * No SOFTINT_MPSAFE: as in OpenBSD, the driver has no lock of its
	 * own.  The kernel lock keeps the TX completion away from
	 * iwx_start(), the tasks and the callouts on other CPUs.
	 */
	sc->sc_soft_ih = softint_establish(SOFTINT_NET, iwx_softintr, sc);
	if (sc->sc_soft_ih == NULL) {
		printf("%s: can't establish soft interrupt\n",
		    device_xname(sc->sc_dev));
		return;
	}
	sc->sc_ih = pci_intr_establish_xname(sc->sc_pct, sc->sc_pihp[0],
	    IPL_NET, sc->sc_msix ? iwx_intr_msix : iwx_intr, sc,
	    device_xname(sc->sc_dev));
	if (sc->sc_ih == NULL) {
		printf("%s: can't establish interrupt",
		    device_xname(sc->sc_dev));
		if (intrstr != NULL)
			printf(" at %s", intrstr);
		printf("\n");
		return;
	}
	printf("%s: interrupting at %s\n", device_xname(sc->sc_dev), intrstr);

	/* Clear pending interrupts. */
	IWX_WRITE(sc, IWX_CSR_INT_MASK, 0);
	IWX_WRITE(sc, IWX_CSR_INT, ~0);
	IWX_WRITE(sc, IWX_CSR_FH_INT_STATUS, ~0);

	sc->sc_hw_rev = IWX_READ(sc, IWX_CSR_HW_REV);
	sc->sc_hw_rf_id = IWX_READ(sc, IWX_CSR_HW_RF_ID);

	/*
	 * In the 8000 HW family the format of the 4 bytes of CSR_HW_REV have
	 * changed, and now the revision step also includes bit 0-1 (no more
	 * "dash" value). To keep hw_rev backwards compatible - we'll store it
	 * in the old format.
	 */
	sc->sc_hw_rev = (sc->sc_hw_rev & 0xfff0) |
			(IWX_CSR_HW_REV_STEP(sc->sc_hw_rev << 2) << 2);

	switch (PCI_PRODUCT(pa->pa_id)) {
	case PCI_PRODUCT_INTEL_WL_22500_1:
		sc->sc_fwname = IWX_CC_A_FW;
		sc->sc_device_family = IWX_DEVICE_FAMILY_22000;
		sc->sc_integrated = 0;
		sc->sc_ltr_delay = IWX_SOC_FLAGS_LTR_APPLY_DELAY_NONE;
		sc->sc_low_latency_xtal = 0;
		sc->sc_xtal_latency = 0;
		sc->sc_tx_with_siso_diversity = 0;
		sc->sc_uhb_supported = 0;
		break;
	case PCI_PRODUCT_INTEL_WL_22500_2:
	case PCI_PRODUCT_INTEL_WL_22500_5:
		/* These devices should be QuZ only. */
		if (sc->sc_hw_rev != IWX_CSR_HW_REV_TYPE_QUZ) {
			printf("%s: unsupported AX201 adapter\n", device_xname(sc->sc_dev));
			return;
		}
		sc->sc_fwname = IWX_QUZ_A_HR_B_FW;
		sc->sc_device_family = IWX_DEVICE_FAMILY_22000;
		sc->sc_integrated = 1;
		sc->sc_ltr_delay = IWX_SOC_FLAGS_LTR_APPLY_DELAY_200;
		sc->sc_low_latency_xtal = 0;
		sc->sc_xtal_latency = 500;
		sc->sc_tx_with_siso_diversity = 0;
		sc->sc_uhb_supported = 0;
		break;
	case PCI_PRODUCT_INTEL_WL_22500_3:
		if (sc->sc_hw_rev == IWX_CSR_HW_REV_TYPE_QU_C0)
			sc->sc_fwname = IWX_QU_C_HR_B_FW;
		else if (sc->sc_hw_rev == IWX_CSR_HW_REV_TYPE_QUZ) {
			uint32_t rf_id = IWX_CSR_HW_RFID_TYPE(sc->sc_hw_rf_id);
			if (rf_id == IWX_CFG_RF_TYPE_JF1 ||
			    rf_id == IWX_CFG_RF_TYPE_JF2)
				sc->sc_fwname = IWX_QUZ_A_JF_B_FW;
			else
				sc->sc_fwname = IWX_QUZ_A_HR_B_FW;
		} else
			sc->sc_fwname = IWX_QU_B_HR_B_FW;
		sc->sc_device_family = IWX_DEVICE_FAMILY_22000;
		sc->sc_integrated = 1;
		sc->sc_ltr_delay = IWX_SOC_FLAGS_LTR_APPLY_DELAY_200;
		sc->sc_low_latency_xtal = 0;
		sc->sc_xtal_latency = 500;
		sc->sc_tx_with_siso_diversity = 0;
		sc->sc_uhb_supported = 0;
		break;
	case PCI_PRODUCT_INTEL_WL_22500_4:
	case PCI_PRODUCT_INTEL_WL_22500_7:
	case PCI_PRODUCT_INTEL_WL_22500_8:
		if (sc->sc_hw_rev == IWX_CSR_HW_REV_TYPE_QU_C0)
			sc->sc_fwname = IWX_QU_C_HR_B_FW;
		else if (sc->sc_hw_rev == IWX_CSR_HW_REV_TYPE_QUZ)
			sc->sc_fwname = IWX_QUZ_A_HR_B_FW;
		else
			sc->sc_fwname = IWX_QU_B_HR_B_FW;
		sc->sc_device_family = IWX_DEVICE_FAMILY_22000;
		sc->sc_integrated = 1;
		sc->sc_ltr_delay = IWX_SOC_FLAGS_LTR_APPLY_DELAY_1820;
		sc->sc_low_latency_xtal = 0;
		sc->sc_xtal_latency = 1820;
		sc->sc_tx_with_siso_diversity = 0;
		sc->sc_uhb_supported = 0;
		break;
	case PCI_PRODUCT_INTEL_WL_22500_6:
		if (sc->sc_hw_rev == IWX_CSR_HW_REV_TYPE_QU_C0)
			sc->sc_fwname = IWX_QU_C_HR_B_FW;
		else if (sc->sc_hw_rev == IWX_CSR_HW_REV_TYPE_QUZ)
			sc->sc_fwname = IWX_QUZ_A_HR_B_FW;
		else
			sc->sc_fwname = IWX_QU_B_HR_B_FW;
		sc->sc_device_family = IWX_DEVICE_FAMILY_22000;
		sc->sc_integrated = 1;
		sc->sc_ltr_delay = IWX_SOC_FLAGS_LTR_APPLY_DELAY_2500;
		sc->sc_low_latency_xtal = 1;
		sc->sc_xtal_latency = 12000;
		sc->sc_tx_with_siso_diversity = 0;
		sc->sc_uhb_supported = 0;
		break;
	case PCI_PRODUCT_INTEL_WL_22500_9:
	case PCI_PRODUCT_INTEL_WL_22500_10:
	case PCI_PRODUCT_INTEL_WL_22500_11:
	case PCI_PRODUCT_INTEL_WL_22500_13:
	case PCI_PRODUCT_INTEL_WL_22500_15:
	case PCI_PRODUCT_INTEL_WL_22500_16:
		sc->sc_fwname = IWX_SO_A_GF_A_FW;
		sc->sc_pnvm_name = IWX_SO_A_GF_A_PNVM;
		sc->sc_device_family = IWX_DEVICE_FAMILY_AX210;
		sc->sc_integrated = 0;
		sc->sc_ltr_delay = IWX_SOC_FLAGS_LTR_APPLY_DELAY_NONE;
		sc->sc_low_latency_xtal = 0;
		sc->sc_xtal_latency = 0;
		sc->sc_tx_with_siso_diversity = 0;
		sc->sc_uhb_supported = 1;
		break;
	case PCI_PRODUCT_INTEL_WL_22500_12:
	case PCI_PRODUCT_INTEL_WL_22500_17:
		sc->sc_fwname = IWX_SO_A_GF_A_FW;
		sc->sc_pnvm_name = IWX_SO_A_GF_A_PNVM;
		sc->sc_device_family = IWX_DEVICE_FAMILY_AX210;
		sc->sc_integrated = 1;
		sc->sc_ltr_delay = IWX_SOC_FLAGS_LTR_APPLY_DELAY_2500;
		sc->sc_low_latency_xtal = 1;
		sc->sc_xtal_latency = 12000;
		sc->sc_tx_with_siso_diversity = 0;
		sc->sc_uhb_supported = 0;
		sc->sc_imr_enabled = 1;
		break;
	case PCI_PRODUCT_INTEL_WL_22500_14:
		sc->sc_fwname = IWX_MA_B_GF_A_FW;
		sc->sc_pnvm_name = IWX_MA_B_GF_A_PNVM;
		sc->sc_device_family = IWX_DEVICE_FAMILY_AX210;
		sc->sc_integrated = 1;
		sc->sc_ltr_delay = IWX_SOC_FLAGS_LTR_APPLY_DELAY_NONE;
		sc->sc_low_latency_xtal = 0;
		sc->sc_xtal_latency = 0;
		sc->sc_tx_with_siso_diversity = 0;
		sc->sc_uhb_supported = 1;
		break;
	case PCI_PRODUCT_INTEL_WIFI7:
		/* BE200: GL MAC with FM radio, BZ family (Linux iwl_gl_trans_cfg). */
		sc->sc_fwname = "iwx-gl-c0-fm-c0-100";
		sc->sc_pnvm_name = "iwx-gl-c0-fm-c0.pnvm";
		sc->sc_device_family = IWX_DEVICE_FAMILY_BZ;
		sc->sc_integrated = 0;
		sc->sc_ltr_delay = IWX_SOC_FLAGS_LTR_APPLY_DELAY_2500;
		sc->sc_xtal_latency = 12000;
		sc->sc_low_latency_xtal = 0;
		sc->sc_tx_with_siso_diversity = 0;
		sc->sc_uhb_supported = 1;
		break;
	case PCI_PRODUCT_INTEL_WL_22500_18:
		sc->sc_fwname = IWX_BZ_B_GF_A_FW;
		sc->sc_pnvm_name = IWX_BZ_B_GF_A_PNVM;
		sc->sc_device_family = IWX_DEVICE_FAMILY_BZ;
		sc->sc_integrated = 1;
		sc->sc_ltr_delay = IWX_SOC_FLAGS_LTR_APPLY_DELAY_2500;
		sc->sc_xtal_latency = 12000;
		sc->sc_low_latency_xtal = true;
		sc->sc_tx_with_siso_diversity = 0;
		sc->sc_uhb_supported = 1;
		break;
	default:
		printf("%s: unknown adapter type\n", device_xname(sc->sc_dev));
		return;
	}

	cfg = iwx_find_device_cfg(sc);
	if (cfg) {
		sc->sc_fwname = cfg->fw_name;
		sc->sc_pnvm_name = cfg->pnvm_name;
		sc->sc_tx_with_siso_diversity = cfg->tx_with_siso_diversity;
		sc->sc_uhb_supported = cfg->uhb_supported;
		if (cfg->xtal_latency) {
			sc->sc_xtal_latency = cfg->xtal_latency;
			sc->sc_low_latency_xtal = cfg->low_latency_xtal;
		}
	}

	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_BZ)
		sc->mac_addr_from_csr = 0x30;
	else
		sc->mac_addr_from_csr = 0x380;

	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210) {
		sc->sc_umac_prph_offset = 0x300000;
		sc->max_tfd_queue_size = IWX_TFD_QUEUE_SIZE_MAX_GEN3;
	} else
		sc->max_tfd_queue_size = IWX_TFD_QUEUE_SIZE_MAX;

	if (iwx_apm_init(sc) == 0 && iwx_nic_lock(sc)) {
		iwx_get_crf_id(sc);
		iwx_nic_unlock(sc);
		iwx_apm_stop(sc);
	}

	/* Allocate DMA memory for loading firmware. */
	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210)
		ctxt_info_size = sizeof(struct iwx_context_info_gen3);
	else
		ctxt_info_size = sizeof(struct iwx_context_info);
	err = iwx_dma_contig_alloc(sc->sc_dmat, &sc->ctxt_info_dma,
	    ctxt_info_size, 0);
	if (err) {
		printf("%s: could not allocate memory for loading firmware\n",
		    device_xname(sc->sc_dev));
		return;
	}

	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210) {
		err = iwx_dma_contig_alloc(sc->sc_dmat, &sc->prph_scratch_dma,
		    sizeof(struct iwx_prph_scratch), 0);
		if (err) {
			printf("%s: could not allocate prph scratch memory\n",
			    device_xname(sc->sc_dev));
			goto fail1;
		}

		/*
		 * Allocate prph information. The driver doesn't use this.
		 * We use the second half of this page to give the device
		 * some dummy TR/CR tail pointers - which shouldn't be
		 * necessary as we don't use this, but the hardware still
		 * reads/writes there and we can't let it go do that with
		 * a NULL pointer.
		 */
		KASSERT(sizeof(struct iwx_prph_info) < PAGE_SIZE / 2);
		err = iwx_dma_contig_alloc(sc->sc_dmat, &sc->prph_info_dma,
		    PAGE_SIZE, 0);
		if (err) {
			printf("%s: could not allocate prph info memory\n",
			    device_xname(sc->sc_dev));
			goto fail1;
		}
	}

	/* Allocate interrupt cause table (ICT).*/
	err = iwx_dma_contig_alloc(sc->sc_dmat, &sc->ict_dma,
	    IWX_ICT_SIZE, 1<<IWX_ICT_PADDR_SHIFT);
	if (err) {
		printf("%s: could not allocate ICT table\n", device_xname(sc->sc_dev));
		goto fail1;
	}

	for (txq_i = 0; txq_i < (int)nitems(sc->txq); txq_i++) {
		err = iwx_alloc_tx_ring(sc, &sc->txq[txq_i], txq_i);
		if (err) {
			printf("%s: could not allocate TX ring %d\n",
			    device_xname(sc->sc_dev), txq_i);
			goto fail4;
		}
	}

	err = iwx_alloc_rx_ring(sc, &sc->rxq);
	if (err) {
		printf("%s: could not allocate RX ring\n", device_xname(sc->sc_dev));
		goto fail4;
	}

	sc->sc_nswq = taskq_create("iwxns", 1, IPL_NET, 0);
	if (sc->sc_nswq == NULL)
		goto fail4;
	sc->sc_systq = taskq_create("iwxsys", 1, IPL_NET, 0);
	if (sc->sc_systq == NULL)
		goto fail4;
	sc->sc_initq = taskq_create("iwxinit", 1, IPL_NET, 0);
	if (sc->sc_initq == NULL)
		goto fail4;

	ic->ic_ifp = ifp;
	ic->ic_phytype = IEEE80211_T_OFDM;	/* not only, but not used */
	ic->ic_opmode = IEEE80211_M_STA;	/* default to BSS mode */
	ic->ic_state = IEEE80211_S_INIT;

	/* Set device capabilities. */
	ic->ic_caps =
	    IEEE80211_C_WEP |		/* WEP */
	    IEEE80211_C_WPA |		/* 802.11i */
	    IEEE80211_C_SHSLOT |	/* short slot time supported */
	    IEEE80211_C_SHPREAMBLE;	/* short preamble supported */
	sc->sc_ht_mode = atomic_load_relaxed(&iwx_ht_mode);
	if (!iwx_ht_noqos) {
		ic->ic_caps |= IEEE80211_C_WME;	/* HT needs QoS (WMM) */
		ic->ic_wme.wme_update = iwx_wme_update;
	}

	ic->ic_sup_rates[IEEE80211_MODE_11A] = ieee80211_std_rateset_11a;
	ic->ic_sup_rates[IEEE80211_MODE_11B] = ieee80211_std_rateset_11b;
	ic->ic_sup_rates[IEEE80211_MODE_11G] = ieee80211_std_rateset_11g;

	for (i = 0; i < (int)nitems(sc->sc_phyctxt); i++) {
		sc->sc_phyctxt[i].id = i;
		/* 20 MHz legacy operation: no secondary channel, no VHT. */
		sc->sc_phyctxt[i].sco = 0;
		sc->sc_phyctxt[i].vht_chan_width = 0;
	}

	/* IBSS channel undefined for now. */
	ic->ic_ibss_chan = &ic->ic_channels[1];

	ifp->if_softc = sc;
	ifp->if_flags = IFF_BROADCAST | IFF_SIMPLEX | IFF_MULTICAST;
	ifp->if_init = iwx_init;
	ifp->if_stop = iwx_stop;
	ifp->if_ioctl = iwx_ioctl;
	ifp->if_start = iwx_start;
	ifp->if_watchdog = iwx_watchdog;
	IFQ_SET_READY(&ifp->if_snd);
	memcpy(ifp->if_xname, device_xname(sc->sc_dev), IFNAMSIZ);

	/*
	 * We cannot read the MAC address without loading the
	 * firmware from disk. Postpone until mountroot is done.
	 */
	config_mountroot(self, iwx_attach_hook);

	return;

fail4:	while (--txq_i >= 0)
		iwx_free_tx_ring(sc, &sc->txq[txq_i]);
	iwx_free_rx_ring(sc, &sc->rxq);
	if (sc->ict_dma.vaddr != NULL)
		iwx_dma_contig_free(&sc->ict_dma);

fail1:	iwx_dma_contig_free(&sc->ctxt_info_dma);
	iwx_dma_contig_free(&sc->prph_scratch_dma);
	iwx_dma_contig_free(&sc->prph_info_dma);
	return;
}

#if NBPFILTER > 0
void
iwx_radiotap_attach(struct iwx_softc *sc)
{
	bpf_attach2(&sc->sc_ec.ec_if, DLT_IEEE802_11_RADIO,
	    sizeof (struct ieee80211_frame) + IEEE80211_RADIOTAP_HDRLEN);

	sc->sc_rxtap_len = sizeof sc->sc_rxtapu;
	sc->sc_rxtap.wr_ihdr.it_len = htole16(sc->sc_rxtap_len);
	sc->sc_rxtap.wr_ihdr.it_present = htole32(IWX_RX_RADIOTAP_PRESENT);

	sc->sc_txtap_len = sizeof sc->sc_txtapu;
	sc->sc_txtap.wt_ihdr.it_len = htole16(sc->sc_txtap_len);
	sc->sc_txtap.wt_ihdr.it_present = htole32(IWX_TX_RADIOTAP_PRESENT);
}
#endif

#define IWX_RESTART_HOT		120	/* after a critical temperature */
#define IWX_RESTART_FORGET	900	/* a failure this old is another one */

/*
 * The interface should be up, but its start failed or the device reported a
 * hardware error.  Nothing else starts it again: net80211 refuses the scans
 * of wpa_supplicant while the interface is not running.  Try again, less and
 * less often, until it runs or is taken down.  A radio kill switch needs no
 * timer, its interrupt queues init_task.
 */
void
iwx_restart_later(struct iwx_softc *sc, int err, int wait)
{
	static const int delays[] = { 5, 10, 30, 60, 120, 300 };
	struct ifnet *ifp = IC2IFP(&sc->sc_ic);

	if ((ifp->if_flags & (IFF_UP | IFF_RUNNING)) != IFF_UP ||
	    (sc->sc_flags & IWX_FLAG_RFKILL))
		return;

	if (time_uptime - sc->sc_restart_at > IWX_RESTART_FORGET)
		sc->sc_restart_tries = 0;
	sc->sc_restart_at = time_uptime;
	if (wait < delays[sc->sc_restart_tries])
		wait = delays[sc->sc_restart_tries];
	if (sc->sc_restart_tries < (int)nitems(delays) - 1)
		sc->sc_restart_tries++;

	if (err)
		printf("%s: could not start (error %d), next try in %d s\n",
		    device_xname(sc->sc_dev), err, wait);
	else
		printf("%s: stopped after a hardware error, next try in "
		    "%d s\n", device_xname(sc->sc_dev), wait);
	timeout_add_sec(&sc->sc_restart_to, wait);
}

void
iwx_restart_timeout(void *arg)
{
	struct iwx_softc *sc = arg;

	task_add(sc->sc_initq, &sc->restart_task);
}

/* Unlike init_task this never stops a running interface. */
void
iwx_restart_task(void *arg)
{
	struct iwx_softc *sc = arg;
	struct ifnet *ifp = IC2IFP(&sc->sc_ic);
	int err, s = splnet();

	rw_enter_write(&sc->ioctl_rwl);
	if ((ifp->if_flags & (IFF_UP | IFF_RUNNING)) == IFF_UP &&
	    !(sc->sc_flags & IWX_FLAG_RFKILL) &&
	    !timeout_pending(&sc->sc_restart_to)) {
		sc->sc_flags &= ~IWX_FLAG_HW_ERR;
		err = iwx_init(ifp);
		if (err)
			iwx_restart_later(sc, err, 0);
		else
			printf("%s: started again\n",
			    device_xname(sc->sc_dev));
	}
	rw_exit(&sc->ioctl_rwl);
	splx(s);
}

void
iwx_init_task(void *arg1)
{
	struct iwx_softc *sc = arg1;
	struct ifnet *ifp = &sc->sc_ec.ec_if;
	int s = splnet();
	int generation = sc->sc_generation;
	int err, hw_err, hot;

	rw_enter_write(&sc->ioctl_rwl);
	if (generation != sc->sc_generation) {
		rw_exit(&sc->ioctl_rwl);
		splx(s);
		return;
	}

	hw_err = sc->sc_flags & IWX_FLAG_HW_ERR;
	hot = sc->sc_hot;
	if (ifp->if_flags & IFF_RUNNING)
		iwx_stop(ifp, 1);
	else {
		sc->sc_flags &= ~IWX_FLAG_HW_ERR;
		sc->sc_hot = false;
	}

	if (sc->sc_flags & IWX_FLAG_RFKILL) {
		/* The release of the switch starts the interface. */
		timeout_del(&sc->sc_restart_to);
	} else if ((ifp->if_flags & (IFF_UP | IFF_RUNNING)) == IFF_UP &&
	    (hot || !timeout_pending(&sc->sc_restart_to))) {
		/*
		 * With a try pending this is the error of the start that
		 * failed: leave it to that try.
		 */
		if (hw_err)
			iwx_restart_later(sc, 0, hot ? IWX_RESTART_HOT : 0);
		else {
			err = iwx_init(ifp);
			if (err)
				iwx_restart_later(sc, err, 0);
		}
	}

	rw_exit(&sc->ioctl_rwl);
	splx(s);
}

void
iwx_resume(struct iwx_softc *sc)
{
	pcireg_t reg;

	/*
	 * We disable the RETRY_TIMEOUT register (0x41) to keep
	 * PCI Tx retries from interfering with C3 CPU state.
	 */
	reg = pci_conf_read(sc->sc_pct, sc->sc_pcitag, 0x40);
	pci_conf_write(sc->sc_pct, sc->sc_pcitag, 0x40, reg & ~0xff00);

	if (!sc->sc_msix) {
		/* Hardware bug workaround. */
		reg = pci_conf_read(sc->sc_pct, sc->sc_pcitag,
		    PCI_COMMAND_STATUS_REG);
		if (reg & PCI_COMMAND_INTERRUPT_DISABLE)
			reg &= ~PCI_COMMAND_INTERRUPT_DISABLE;
		pci_conf_write(sc->sc_pct, sc->sc_pcitag,
		    PCI_COMMAND_STATUS_REG, reg);
	}

	iwx_disable_interrupts(sc);
}

int
iwx_wakeup(struct iwx_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ifnet *ifp = &sc->sc_ec.ec_if;
	int err;

	rw_enter_write(&sc->ioctl_rwl);

	err = iwx_start_hw(sc);
	if (err) {
		rw_exit(&sc->ioctl_rwl);
		return err;
	}

	err = iwx_init_hw(sc);
	if (err) {
		iwx_stop_device(sc);
		rw_exit(&sc->ioctl_rwl);
		return err;
	}

	refcnt_init(&sc->task_refs);
	ifp->if_flags &= ~IFF_OACTIVE;
	ifp->if_flags |= IFF_RUNNING;

	if (ic->ic_opmode == IEEE80211_M_MONITOR)
		ieee80211_new_state(ic, IEEE80211_S_RUN, -1);
	else
		ieee80211_begin_scan(ic, 0);

	rw_exit(&sc->ioctl_rwl);
	return 0;
}

int
iwx_activate(struct device *self, enum devact act)
{
	struct iwx_softc *sc = device_private(self);
	struct ifnet *ifp = &sc->sc_ec.ec_if;

	switch (act) {
	case DVACT_DEACTIVATE:
		if (ifp->if_flags & IFF_RUNNING) {
			rw_enter_write(&sc->ioctl_rwl);
			iwx_stop(ifp, 0);
			rw_exit(&sc->ioctl_rwl);
		}
		break;
	default:
		return EOPNOTSUPP;
	}

	return 0;
}

CFATTACH_DECL_NEW(iwx, sizeof(struct iwx_softc), iwx_match, iwx_attach,
    NULL, iwx_activate);

MODULE(MODULE_CLASS_DRIVER, if_iwx, "pci");

/* Compat-layer globals. */
const uint8_t iwx_etheranyaddr[ETHER_ADDR_LEN];

#ifdef _MODULE
/* Provided by the module's ioconf.c (built by bsd.kmodule.mk). */
extern struct cfdriver * const cfdriver_ioconf_if_iwx[];
extern const struct cfattachinit cfattach_ioconf_if_iwx[];
extern struct cfdata cfdata_ioconf_if_iwx[];
#endif

/* hw.iwx.ht: the operating mode from the next association on. */
static int
iwx_sysctl_ht(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	int error, mode = atomic_load_relaxed(&iwx_ht_mode);

	node.sysctl_data = &mode;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error != 0 || newp == NULL)
		return error;
	if (!iwx_ht_mode_ok(mode, !iwx_ht_noqos))
		return EINVAL;
	atomic_store_relaxed(&iwx_ht_mode, mode);
	return 0;
}

/* hw.iwx.sae_tx: the native SAE TX profile from the next interface start. */
static int
iwx_sysctl_sae_tx(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	int error, mode = atomic_load_relaxed(&iwx_sae_tx_mode);

	node.sysctl_data = &mode;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error != 0 || newp == NULL)
		return error;
	if (mode < 0 || mode >= (int)__arraycount(iwx_sae_ops))
		return EINVAL;
	atomic_store_relaxed(&iwx_sae_tx_mode, mode);
	return 0;
}

static void
iwx_sysctl_setup(void)
{
	const struct sysctlnode *rnode;
	int error;

	error = sysctl_createv(&iwx_sysctllog, 0, NULL, &rnode,
	    0, CTLTYPE_NODE, "iwx",
	    SYSCTL_DESCR("iwx(4) driver settings"),
	    NULL, 0, NULL, 0, CTL_HW, CTL_CREATE, CTL_EOL);
	if (error == 0)
		error = sysctl_createv(&iwx_sysctllog, 0, &rnode, NULL,
		    CTLFLAG_READWRITE, CTLTYPE_INT, "ht",
		    SYSCTL_DESCR("Operating mode from the next association: "
		    "0 legacy, 1 HT, 2 VHT 80 MHz, 3 VHT 160 MHz, "
		    "4 HE 80 MHz, 5 HE 160 MHz, 6 EHT 80 MHz, 7 EHT 160 MHz"),
		    iwx_sysctl_ht, 0, NULL, 0, CTL_CREATE, CTL_EOL);
	if (error != 0)
		printf("if_iwx: cannot create sysctl hw.iwx.ht (error %d); "
		    "the mode stays %d\n", error, iwx_ht_mode);
	if (error == 0) {
		error = sysctl_createv(&iwx_sysctllog, 0, &rnode, NULL,
		    CTLFLAG_READWRITE, CTLTYPE_INT, "sae_tx",
		    SYSCTL_DESCR("Native SAE pairwise TX from the next "
		    "interface start: 0 software, 1 firmware, "
		    "2 firmware with TX aggregation"),
		    iwx_sysctl_sae_tx, 0, NULL, 0, CTL_CREATE, CTL_EOL);
		if (error != 0)
			printf("if_iwx: cannot create sysctl hw.iwx.sae_tx "
			    "(error %d); the profile stays %d\n", error,
			    iwx_sae_tx_mode);
	}
}

static int
if_iwx_modcmd(modcmd_t cmd, void *opaque)
{
	int error = 0;

	switch (cmd) {
	case MODULE_CMD_INIT:
		if (opaque != NULL) {
			const char *mcc = NULL;

			if (prop_dictionary_get_string((prop_dictionary_t)opaque,
			    "mcc", &mcc) && mcc != NULL && strlen(mcc) == 2 &&
			    isalpha((unsigned char)mcc[0]) &&
			    isalpha((unsigned char)mcc[1])) {
				iwx_mcc[0] = toupper((unsigned char)mcc[0]);
				iwx_mcc[1] = toupper((unsigned char)mcc[1]);
			}
			int32_t ht;
			if (prop_dictionary_get_int32((prop_dictionary_t)opaque,
			    "ht", &ht) && iwx_ht_mode_ok(ht, 1))
				iwx_ht_mode = ht;
		}
		iwx_ht_noqos = iwx_ht_mode == IWX_HT_MODE_LEGACY;
#ifdef _MODULE
		error = config_init_component(cfdriver_ioconf_if_iwx,
		    cfattach_ioconf_if_iwx, cfdata_ioconf_if_iwx);
#endif
		if (error == 0)
			iwx_sysctl_setup();
		return error;
	case MODULE_CMD_FINI:
#ifdef _MODULE
		error = config_fini_component(cfdriver_ioconf_if_iwx,
		    cfattach_ioconf_if_iwx, cfdata_ioconf_if_iwx);
#endif
		if (error == 0)
			sysctl_teardown(&iwx_sysctllog);
		return error;
	default:
		return ENOTTY;
	}
}

