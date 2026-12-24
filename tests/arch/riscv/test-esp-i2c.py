#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Run the transfers of the ESP32-S31 I2C driver on a model of the controller."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

HARNESS = r'''
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef unsigned int u_int;
typedef uint16_t i2c_addr_t;
typedef enum { OP_READ = 0, OP_READ_STOP = 1, OP_WRITE = 2, OP_WRITE_STOP = 3 } i2c_op_t;
#define I2C_OP_READ_P(op) (((op) & 2) == 0)
#define I2C_OP_STOP_P(op) (((op) & 1) != 0)
#define I2C_F_POLL 1
#define __BIT(n) (1U << (n))
#define __BITS(hi, lo) ((~0U >> (31 - (hi))) & (~0U << (lo)))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define mstohz(ms) (ms)
#define mutex_enter(m) ((void)(m))
#define mutex_exit(m) ((void)(m))
#define cv_timedwait(cv, m, t) ((void)(cv), (void)(m), (void)(t), assert(!"sleep"), 0)
#define delay(us) ((void)(us))
@DEFS@
struct espi2c_softc { int sc_lock, sc_cv; uint32_t sc_status; u_int sc_ncmd; };

/* The controller, and a slave at 0x55 with an address pointer. */
static uint8_t tx[256], rx[256], mem[256], pointer;
static u_int txn, txo, rxn, rxo, stops, resets;
static uint32_t cmd[8], raw, ena;
static bool held, addressed, reading, first, stuck;

static void model_run(void)
{
	for (u_int i = 0; ; i++) {
		assert(i < 8);
		const uint32_t op = cmd[i] & (7 << 11), n = cmd[i] & 0xff;

		if (stuck)
			return;
		if (op == I2C_CMD_RSTART) {
			held = true;
			addressed = false;
		} else if (op == (I2C_CMD_WRITE & (7 << 11))) {
			assert(held && (cmd[i] & __BIT(8)) != 0 && n != 0);
			for (u_int j = 0; j < n; j++) {
				assert(txo < txn);
				const uint8_t byte = tx[txo++];

				if (!addressed) {
					if (byte >> 1 != 0x55) {
						raw |= I2C_INT_NACK;
						return;
					}
					addressed = first = true;
					reading = byte & 1;
				} else {
					assert(!reading);
					if (first)
						pointer = byte;
					else
						mem[pointer++] = byte;
					first = false;
				}
			}
		} else if (op == I2C_CMD_READ) {
			assert(held && addressed && reading && n != 0);
			/* Only the last byte of a read has no ACK. */
			assert(((cmd[i] & I2C_CMD_NACK) != 0) ==
			    ((cmd[i + 1] & (7 << 11)) == I2C_CMD_STOP));
			for (u_int j = 0; j < n; j++) {
				assert(rxn - rxo < I2C_FIFO_LEN);
				rx[rxn++] = mem[pointer++];
			}
		} else if (op == I2C_CMD_STOP) {
			held = false;
			stops++;
			raw |= I2C_INT_COMPLETE;
			return;
		} else {
			assert(op == I2C_CMD_END);
			raw |= I2C_INT_END;
			return;
		}
	}
}
static uint32_t I2C_READ(struct espi2c_softc *sc, u_int reg)
{
	(void)sc;
	if (reg == I2C_DATA) {
		assert(rxo < rxn);
		return rx[rxo++];
	}
	return reg == I2C_INT_STATUS ? raw & ena : 0;
}
static void I2C_WRITE(struct espi2c_softc *sc, u_int reg, uint32_t val)
{
	(void)sc;
	if (reg == I2C_DATA) {
		tx[txn++] = val;
		assert(txn - txo <= I2C_FIFO_LEN);
	} else if (reg == I2C_FIFO_CONF) {
		if (val & I2C_FIFO_TX_RST)
			txn = txo = 0;
		if (val & I2C_FIFO_RX_RST)
			rxn = rxo = 0;
	} else if (reg >= I2C_COMD(0) && reg < I2C_COMD(8))
		cmd[(reg - I2C_COMD(0)) / 4] = val;
	else if (reg == I2C_INT_CLR)
		raw &= ~val;
	else if (reg == I2C_INT_ENA)
		ena = val;
	else if (reg == I2C_CTR && (val & I2C_CTR_START))
		model_run();
	else if (reg == I2C_CTR && (val & I2C_CTR_FSM_RST)) {
		held = false;
		resets++;
	}
}
@CODE@
int main(void)
{
	struct espi2c_softc sc;
	uint8_t out[200], in[200], reg = 3;

	memset(&sc, 0, sizeof(sc));
	for (u_int i = 0; i < sizeof(out); i++)
		out[i] = i * 7 + 1;
	for (size_t len = 0; len <= 100; len++) {
		memset(mem, 0, sizeof(mem));
		assert(espi2c_exec(&sc, OP_WRITE_STOP, 0x55, &reg, 1, out, len, I2C_F_POLL) == 0);
		assert(!held && memcmp(mem + reg, out, len) == 0 && mem[reg + len] == 0);
		if (len == 0)
			continue;
		memset(in, 0, sizeof(in));
		assert(espi2c_exec(&sc, OP_READ_STOP, 0x55, &reg, 1, in, len, I2C_F_POLL) == 0);
		assert(!held && memcmp(in, out, len) == 0 && in[len] == 0);
	}
	/* A write without a stop, then a read in the same bus transaction. */
	stops = 0;
	assert(espi2c_exec(&sc, OP_WRITE, 0x55, &reg, 1, NULL, 0, I2C_F_POLL) == 0 && held);
	assert(espi2c_exec(&sc, OP_READ_STOP, 0x55, NULL, 0, in, 4, I2C_F_POLL) == 0);
	assert(stops == 1 && !held && memcmp(in, out, 4) == 0);
	/* A missing slave: the driver frees the bus and does not reset it. */
	assert(espi2c_exec(&sc, OP_READ_STOP, 0x20, &reg, 1, in, 4, I2C_F_POLL) == ENXIO);
	assert(!held && resets == 0);
	assert(espi2c_exec(&sc, OP_READ_STOP, 0x55, &reg, 1, in, 4, I2C_F_POLL) == 0);
	/* A bus that does not move: a timeout, a reset, and then normal work. */
	stuck = true;
	assert(espi2c_exec(&sc, OP_WRITE_STOP, 0x55, &reg, 1, out, 4, I2C_F_POLL) == ETIMEDOUT);
	assert(resets == 1);
	stuck = false;
	assert(espi2c_exec(&sc, OP_WRITE_STOP, 0x55, &reg, 1, out, 4, I2C_F_POLL) == 0);
	return 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, required=True)
    parser.add_argument('--clang', type=Path, required=True)
    args = parser.parse_args()
    source = (args.source / 'sys/arch/riscv/espressif/esp_i2c.c').read_text()
    defs = re.search(r'^#define I2C_SCL_LOW_PERIOD.*?(?=^struct )', source, re.M | re.S).group(0)
    code = re.search(r'^static void\nespi2c_command\(.*?(?=^static int\nespi2c_intr\()', source,
                     re.M | re.S).group(0)
    with tempfile.TemporaryDirectory() as directory:
        test, program = Path(directory, 'test.c'), Path(directory, 'test')
        test.write_text(HARNESS.replace('@DEFS@', defs).replace('@CODE@', code))
        subprocess.run([args.clang, '-Wall', '-Wextra', '-Werror', test, '-o', program], check=True)
        subprocess.run([program], check=True)
    print('PASS I2C transfers')


if __name__ == '__main__':
    main()
