/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Copyright (c) 2026 EmberBSD contributors.
 *
 * Registers of the Intel NPU 3720 (Meteor Lake / Arrow Lake).  The Linux
 * ivpu driver is the public description of these registers.
 */

#ifndef _DEV_PCI_IVPU_IVPUREG_H_
#define _DEV_PCI_IVPU_IVPUREG_H_

/* BAR 0: the NPU core ("V" registers).  BAR 4: the buttress. */
#define IVPU_BAR_V		PCI_MAPREG_START
#define IVPU_BAR_B		(PCI_MAPREG_START + 0x10)
#define IVPU_BARV_MIN_SIZE	0x06400000
#define IVPU_BARB_MIN_SIZE	0x1000

/*
 * Buttress.
 */
#define BTRS_INT_STAT		0x0004
#define  BTRS_INT_FREQ_CHANGE	__BIT(0)
#define  BTRS_INT_ATS_ERR	__BIT(1)
#define  BTRS_INT_UFI_ERR	__BIT(2)
#define  BTRS_INT_ALL		(BTRS_INT_FREQ_CHANGE | BTRS_INT_ATS_ERR | \
				 BTRS_INT_UFI_ERR)
#define BTRS_WP_PAYLOAD0	0x0008	/* min 15:0, max 31:16 */
#define BTRS_WP_PAYLOAD1	0x000c	/* target 15:0, EPP 31:16 */
#define BTRS_WP_PAYLOAD2	0x0010	/* config 15:0 */
#define  BTRS_WP_EPP_DEFAULT	0x80
#define BTRS_WP_CMD		0x0014
#define  BTRS_WP_CMD_SEND	__BIT(0)
#define BTRS_FMIN_FUSE		0x0024
#define  BTRS_FMIN_MIN		__BITS(7,0)
#define  BTRS_FMIN_PN		__BITS(15,8)
#define BTRS_FMAX_FUSE		0x0028
#define  BTRS_FMAX_MAX		__BITS(7,0)
#define BTRS_LOCAL_INT_MASK	0x0030
#define BTRS_GLOBAL_INT_MASK	0x0034	/* 1 masks all interrupts */
#define BTRS_PLL_STATUS		0x0040
#define  BTRS_PLL_LOCK		__BIT(1)
#define BTRS_STATUS		0x0044
#define  BTRS_STATUS_READY	__BIT(0)
#define BTRS_IP_RESET		0x0050
#define  BTRS_IP_RESET_TRIGGER	__BIT(0)
#define BTRS_D0I3		0x0060
#define  BTRS_D0I3_BUSY		__BIT(0)
#define  BTRS_D0I3_I3		__BIT(2)
#define BTRS_TELEMETRY_OFFSET	0x0080
#define BTRS_TELEMETRY_SIZE	0x0084
#define BTRS_TELEMETRY_ENABLE	0x0088
#define BTRS_ATS_ERR_LOG	0x00a0
#define BTRS_ATS_ERR_CLEAR	0x00a8
#define BTRS_UFI_ERR_LOG	0x00b0
#define BTRS_UFI_ERR_CLEAR	0x00b4

#define IVPU_PLL_REF_HZ		50000000ULL
#define IVPU_PERF_CLK_HZ	38400000
/* Two tiles, clock ratio 4:3. */
#define IVPU_WP_CONFIG		0x0202
#define IVPU_SKU		0x3630

/*
 * Host subsystem.
 */
#define V_HSS_CLK_SET		0x00000084
#define V_HSS_RST_SET		0x00000094
#define V_HSS_RST_CLR		0x00000098
#define  V_HSS_AON		__BIT(0)
#define  V_HSS_TOP_NOC		__BIT(1)
#define  V_HSS_DSS_MAS		__BIT(10)
#define  V_HSS_MSS_MAS		__BIT(11)
#define  V_HSS_UNITS		(V_HSS_TOP_NOC | V_HSS_DSS_MAS | V_HSS_MSS_MAS)
#define V_HSS_HW_VERSION	0x00000108
#define V_HSS_NOC_QREQN		0x00000154
#define V_HSS_NOC_QACCEPTN	0x00000158
#define V_HSS_NOC_QDENY		0x0000015c
#define  V_NOC_SOCMMIO		__BIT(0)
#define V_TOP_NOC_QREQN		0x00000160
#define V_TOP_NOC_QACCEPTN	0x00000164
#define V_TOP_NOC_QDENY		0x00000168
#define  V_TOP_NOC_BOTH		__BITS(1,0)	/* CPU control, L2 cache */
#define V_FW_SOC_IRQ_EN		0x00000170
#define  V_FW_SOC_IRQ_ALL	__BITS(6,0)

#define V_ICB_STATUS0		0x00010210
#define V_ICB_STATUS1		0x00010214
#define V_ICB_CLEAR0		0x00010220
#define V_ICB_ENABLE0		0x00010240	/* 64-bit */
#define  V_ICB_HOST_IPC		__BIT(4)
#define  V_ICB_MMU_EVTQ		__BIT(5)
#define  V_ICB_MMU_SYNC		__BIT(6)
#define  V_ICB_MMU_GERROR	__BIT(7)
#define  V_ICB_NOC_FIREWALL	__BIT(8)
#define  V_ICB_WDT_MSS		__BIT(30)
#define  V_ICB_WDT_NCE		__BIT(31)
#define  V_ICB0_MASK		(V_ICB_HOST_IPC | V_ICB_MMU_EVTQ | \
				 V_ICB_MMU_SYNC | V_ICB_MMU_GERROR | \
				 V_ICB_NOC_FIREWALL | V_ICB_WDT_MSS | \
				 V_ICB_WDT_NCE)
#define  V_ICB1_MASK		__BITS(2,0)	/* CPU interrupt redirect */

#define V_IPC_RX_ADDR		0x000200f4	/* reading pops one entry */
#define V_IPC_RX_STAT		0x000200fc
#define  V_IPC_RX_FILL		__BITS(23,16)

#define V_AON_ISO_EN0		0x00030020
#define V_AON_ISLAND_EN0	0x00030024
#define V_AON_TRICKLE_EN0	0x00030028
#define V_AON_ISLAND_STATUS0	0x0003002c
#define  V_AON_MSS_CPU		__BIT(3)
#define V_AON_IDLE_GEN		0x00030200
#define  V_AON_IDLE_GEN_EN	__BIT(0)
#define V_AON_DPU_ACTIVE	0x00030204
#define  V_AON_DPU_ACTIVE_EN	__BIT(0)

#define V_LOADING_ADDRESS_LO	0x00041040
#define  V_LOADING_DONE		__BIT(0)

#define V_TCU_PTW_OVERRIDES	0x00360000
#define  V_TCU_NOSNOOP_EN	__BIT(3)
#define  V_TCU_AW_NOSNOOP	__BIT(4)
#define  V_TCU_AR_NOSNOOP	__BIT(5)
#define V_TBU_MMUSSIDV		0x00360004
#define  V_TBU_MMUSSIDV_ALL	(__BITS(1,0) | __BITS(5,4))	/* TBU 0, 2 */

/* CPU subsystem. */
#define V_CPU_WATCHDOG		0x0602009c
#define V_CPU_WDOG_EN		0x060200a4
#define V_CPU_TIM_SAFE		0x060200a8
#define  V_CPU_TIM_SAFE_KEY	0xf1d0dead
#define V_CPU_IPC_TX		0x060200f0	/* host to NPU */
#define V_CPU_TIM_GEN_CONFIG	0x06021008
#define  V_CPU_WDOG_INT_CLR	__BIT(9)
#define V_CPU_LEON_RT_VEC	0x06010040
#define  V_CPU_LEON_RSTRUN0	__BIT(0)
#define  V_CPU_LEON_RESUME0	__BIT(1)
#define  V_CPU_LEON_RSTVEC	__BITS(31,4)

#define V_DOORBELL(n)		(0x06300000 + (n) * 0x1000)
#define  V_DOORBELL_SET		__BIT(0)

/*
 * The MMU inside the NPU.  It has the register model of an Arm SMMUv3.
 */
#define V_MMU_IDR0		0x00200000
#define V_MMU_IDR1		0x00200004
#define V_MMU_IDR5		0x00200014
#define V_MMU_CR0		0x00200020
#define  V_MMU_CR0_SMMUEN	__BIT(0)
#define  V_MMU_CR0_EVTQEN	__BIT(2)
#define  V_MMU_CR0_CMDQEN	__BIT(3)
#define  V_MMU_CR0_ATSCHK	__BIT(4)
#define V_MMU_CR0ACK		0x00200024
#define V_MMU_CR1		0x00200028
/* Tables and queues: inner shareable, write-back. */
#define  V_MMU_CR1_VALUE	((3 << 10) | (1 << 8) | (1 << 6) | \
				 (3 << 4) | (1 << 2) | (1 << 0))
#define V_MMU_IRQ_CTRL		0x00200050
#define  V_MMU_IRQ_GERROR	__BIT(0)
#define  V_MMU_IRQ_EVTQ		__BIT(2)
#define V_MMU_IRQ_CTRLACK	0x00200054
#define V_MMU_GERROR		0x00200060
#define V_MMU_GERRORN		0x00200064
#define V_MMU_STRTAB_BASE	0x00200080	/* 64-bit */
#define V_MMU_STRTAB_BASE_CFG	0x00200088
#define V_MMU_CMDQ_BASE		0x00200090	/* 64-bit */
#define V_MMU_CMDQ_PROD		0x00200098
#define V_MMU_CMDQ_CONS		0x0020009c
#define  V_MMU_CMDQ_CONS_ERR	__BITS(30,24)
#define V_MMU_EVTQ_BASE		0x002000a0	/* 64-bit */
#define V_MMU_EVTQ_PROD		0x002100a8
#define V_MMU_EVTQ_CONS		0x002100ac

#define  V_MMU_BASE_RA		__BIT(62)	/* read or write allocate */

#endif /* !_DEV_PCI_IVPU_IVPUREG_H_ */
