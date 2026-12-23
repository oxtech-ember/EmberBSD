#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
# Origin: EmberBSD, AI-assisted actual-source SD/MMC DMA regression.
"""Test DMA preparation and SDIO interrupt masks with simulated registers."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess


def span(source, start, end):
    first = source.index(start)
    last = source.index(end, first)
    return source[first:last]

def assemble(source):
    timing = span(source, "enum sunxi_mmc_timing {", "#define SUNXI_MMC_NDESC")
    config_type = span(source, "struct sunxi_mmc_config {", "\n};") + "\n};\n"
    configs = span(source,
        "static const struct sunxi_mmc_config sun4i_a10_mmc_config =",
        "static const struct device_compatible_entry compat_data[] =")
    compatible = span(source,
        "static const struct device_compatible_entry compat_data[] = {",
        "\n};") + "\n};\n"
    dma = span(source,
        "static int\nsunxi_mmc_dma_prepare(",
        "\nstatic void\nsunxi_mmc_dma_complete(")
    if dma.count("sunxi_mmc_dma_prepare") != 1:
        raise SystemExit("expected exactly one complete DMA prepare function")
    irqs = span(source, "static void\nsunxi_mmc_set_cmd_mask(",
                "\nstatic int\nsunxi_mmc_intr(")
    card = source[source.index(
        "static void\nsunxi_mmc_card_enable_intr("):]
    # A source without the poll still builds, so that the checks report it.
    poll = ""
    if "#define SUNXI_MMC_POLL_US" in source:
        poll = span(source, "#define SUNXI_MMC_POLL_US",
                    "\nstatic int\tsunxi_mmc_bus_clock(")
    intr = span(source, "static int\nsunxi_mmc_intr(", "\n}\n") + "\n}\n"
    command = span(source, "static void\nsunxi_mmc_dma_complete(",
                   "static void\nsunxi_mmc_card_enable_intr(")
    return (timing, config_type, configs, compatible, poll, dma, irqs, intr,
            command, card)

def preamble():
    return r'''#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned int u_int;
#define __BIT(n) (1U << (n))
#define __BITS(hi, lo) (((~0U) >> (31U - (hi))) & (~0U << (lo)))
#define __packed __attribute__((__packed__))
#include "sunxi_mmc.h"

typedef void *sdmmc_chipset_handle_t;
typedef struct { int held; } kmutex_t;
static void mutex_enter(kmutex_t *m) { assert(!m->held); m->held = 1; }
static void mutex_exit(kmutex_t *m) { assert(m->held); m->held = 0; }

typedef uint64_t bus_addr_t;
typedef size_t bus_size_t;
typedef struct fake_registers *bus_space_tag_t;
typedef uintptr_t bus_space_handle_t;
typedef void *bus_dma_tag_t;
struct sunxi_mmc_config;
struct bus_dma_segment { bus_addr_t ds_addr; bus_size_t ds_len; };
struct bus_dmamap { int dm_nsegs; struct bus_dma_segment dm_segs[4]; };
typedef struct bus_dmamap *bus_dmamap_t;
struct device_compatible_entry {
	const char *compat;
	const void *data;
};
#define DEVICE_COMPAT_EOL { .compat = NULL, .data = NULL }

struct fake_registers {
	uint32_t words[64];
	unsigned int reads;
	unsigned int writes;
	uint32_t last_write_reg;
	uint32_t last_write_value;
};

struct sdmmc_command {
	bus_dmamap_t c_dmamap;
	void *c_data;
	size_t c_datalen;
	size_t c_blklen;
	int c_resid;
	int c_flags;
	int c_opcode;
	int c_arg;
	int c_error;
	uint32_t c_resp[4];
};
#define SCF_CMD_READ 0x01
#define SCF_ITSDONE 0x02
#define SCF_RSP_PRESENT 0x04
#define SCF_RSP_136 0x08
#define SCF_RSP_CRC 0x10
#define SCF_TOUT_OK 0x20
#define SCF_NO_STOP 0x40
#define SET(v, f) ((v) |= (f))
#define SD_IO_SEND_OP_COND 5
#define SD_IO_RW_DIRECT 52
#define SD_IO_RW_EXTENDED 53
#define KASSERT(e) assert(e)
#define DPRINTF(dev, ...) do { (void)(dev); } while (0)
#define device_printf(dev, ...) ((void)(dev))
struct bintime { long sec; uint64_t frac; };

/* The fixture controller: a command finishes now, late or with an error. */
static struct {
	unsigned int delay_us;		/* Time until the status latches. */
	unsigned int elapsed_us;
	uint32_t rint, idst;		/* Status of the running command. */
	bool running;
	unsigned int sleeps, interrupts, polls, wakeups;
} card;
struct sunxi_mmc_softc;
static void fixture_command(struct fake_registers *, uint32_t);
static void fixture_latch(struct fake_registers *);
static void delay(unsigned int us);
typedef struct { int unused; } kcondvar_t;
static void cv_broadcast(kcondvar_t *cv) { (void)cv; card.wakeups++; }
static int cv_timedwaitbt(kcondvar_t *, kmutex_t *, struct bintime *,
    const struct bintime *);
static void sdmmc_card_intr(void *device) { (void)device; }
#define ISSET(v, f) (((v) & (f)) != 0)
#define BUS_DMASYNC_PREREAD 1
#define BUS_DMASYNC_PREWRITE 2
#define BUS_DMASYNC_POSTREAD 3
#define BUS_DMASYNC_POSTWRITE 4
#define uimin(a, b) ((a) < (bus_size_t)(b) ? (a) : (bus_size_t)(b))
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define htole32(v) __builtin_bswap32((uint32_t)(v))
#else
#define htole32(v) ((uint32_t)(v))
#endif

static unsigned int sync_calls;
static void
bus_dmamap_sync(bus_dma_tag_t tag, bus_dmamap_t map, bus_size_t offset,
    bus_size_t length, int operation)
{
	(void)tag;
	(void)map;
	(void)offset;
	(void)length;
	(void)operation;
	sync_calls++;
}

static void
bus_space_write_4(bus_space_tag_t tag, bus_space_handle_t handle,
    bus_size_t reg, uint32_t value)
{
	(void)handle;
	/* Status registers clear the bits that are written as one. */
	if (reg == SUNXI_MMC_RINT || reg == SUNXI_MMC_IDST)
		tag->words[reg / sizeof(uint32_t)] &= ~value;
	else if (reg / sizeof(uint32_t) < 64)
		tag->words[reg / sizeof(uint32_t)] = value;
	if (reg == SUNXI_MMC_CMD)
		fixture_command(tag, value);
	tag->writes++;
	tag->last_write_reg = (uint32_t)reg;
	tag->last_write_value = value;
}

static uint32_t
bus_space_read_4(bus_space_tag_t tag, bus_space_handle_t handle,
    bus_size_t reg)
{
	(void)handle;
	tag->reads++;
	if (reg == SUNXI_MMC_MINT)
		return tag->words[SUNXI_MMC_RINT / 4] &
		    tag->words[SUNXI_MMC_IMASK / 4];
	if (reg / sizeof(uint32_t) < 64)
		return tag->words[reg / sizeof(uint32_t)];
	return 0;
}

static void
aprint_error_dev(void *device, const char *format, ...)
{
	(void)device;
	(void)format;
}

struct sunxi_mmc_softc {
	void *sc_dev;
	bus_space_tag_t sc_bst;
	uint32_t sc_intr_card;
	kmutex_t sc_intr_lock;
	bus_space_handle_t sc_bsh;
	bus_dma_tag_t sc_dmat;
	const struct sunxi_mmc_config *sc_config;
	bus_dmamap_t sc_idma_map;
	int sc_idma_ndesc;
	void *sc_idma_desc;
	bus_dmamap_t sc_dmabounce_map;
	void *sc_dmabounce_buf;
	size_t sc_dmabounce_buflen;
	bus_size_t sc_idma_size;
	void *sc_sdmmc_dev;
	struct sdmmc_command *sc_curcmd;
	bool sc_wait_dma, sc_wait_cmd, sc_wait_data;
	kcondvar_t sc_intr_cv;
};

#define MMC_WRITE(sc, reg, val) \
	bus_space_write_4((sc)->sc_bst, (sc)->sc_bsh, (reg), (val))
#define MMC_READ(sc, reg) \
	bus_space_read_4((sc)->sc_bst, (sc)->sc_bsh, (reg))
static int sunxi_mmc_update_clock(struct sunxi_mmc_softc *sc) { (void)sc; return 0; }
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=os.environ.get("HOST_CC"),
                        help="Explicit absolute native compiler path")
    parser.add_argument("--cflags", default=os.environ.get("HOST_CFLAGS", ""))
    parser.add_argument("--source", type=Path,
                        help="Override the production sunxi_mmc.c input")
    parser.add_argument("--build-dir", required=True, type=Path,
                        help="Fresh output directory owned by this run")
    args = parser.parse_args()
    if not args.cc or not Path(args.cc).is_absolute():
        parser.error("set HOST_CC or --cc to the selected absolute compiler path")
    owner = Path(__file__).resolve().parent.parent
    source = args.source or owner / "sunxi_mmc.c"
    text = source.read_text()
    # Preserve the production BSD notice in the generated translation unit.
    notice = text[:text.index('#include "opt_sunximmc.h"')]
    tests = Path(__file__).with_name("sunxi-mmc-dma.inc").read_text()
    generated_text = notice + preamble() + "\n".join(assemble(text)) + "\n" + tests
    args.build_dir.mkdir(parents=True, exist_ok=False)
    generated = args.build_dir / "sunxi-mmc-dma-test.c"
    binary = args.build_dir / "sunxi-mmc-dma-test"
    generated.write_text(generated_text)
    command = [args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror"]
    command += shlex.split(args.cflags)
    command += ["-I", str(source.parent), str(generated), "-o", str(binary)]
    subprocess.run(command, check=True, timeout=60)
    subprocess.run([str(binary)], check=True, timeout=10)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
