#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Give out CLIC slots in different orders: the timer and the radio must get theirs."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

HARNESS = r'''
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef unsigned int u_int;
#define __BIT(n) (1U << (n))
enum { IPL_VM = 1, IPL_NET, IPL_SCHED };
@DEFS@
struct espintmtx_softc {
	uint32_t sc_slots;
	uint8_t sc_sharers[CLIC_SLOT_LAST + 1];
	int sc_ipl[CLIC_SLOT_LAST + 1];
};
@FIND@
static bool take(struct espintmtx_softc *sc, int ipl, bool share)
{
	const u_int slot = espintmtx_find_slot(sc, ipl, share);

	if (slot == 0)
		return false;
	sc->sc_slots |= __BIT(slot);
	if (share) {
		sc->sc_sharers[slot]++;
		sc->sc_ipl[slot] = ipl;
	}
	return true;
}
int main(void)
{
	/* DMA channels and other devices before the timer, and after it. */
	for (int before = 0; before < 40; before++) {
		for (int after = 0; after < 40; after++) {
			struct espintmtx_softc sc;
			bool ok = true;

			memset(&sc, 0, sizeof(sc));
			for (int i = 0; i < before; i++)
				ok &= take(&sc, IPL_VM, true);
			ok &= take(&sc, IPL_SCHED, true);
			for (int i = 0; i < after; i++)
				ok &= take(&sc, IPL_VM, true);
			ok &= take(&sc, IPL_NET, false);
			ok &= take(&sc, IPL_NET, false);
			if (!ok) {
				printf("no slot: %d before, %d after\n",
				    before, after);
				return 1;
			}
		}
	}
	return 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, required=True)
    parser.add_argument('--clang', type=Path, required=True)
    args = parser.parse_args()
    source = (args.source / 'sys/arch/riscv/espressif/esp_intmtx.c').read_text()
    defs = '\n'.join(re.findall(r'^#define\tCLIC_(?:SLOT_FIRST|SLOT_LAST|RESERVED)\b.*$', source, re.M))
    find = re.search(r'^static u_int\nespintmtx_find_slot\(.*?^}', source, re.M | re.S).group(0)
    with tempfile.TemporaryDirectory() as directory:
        code, program = Path(directory, 'test.c'), Path(directory, 'test')
        code.write_text(HARNESS.replace('@DEFS@', defs).replace('@FIND@', find))
        subprocess.run([args.clang, '-Wall', '-Wextra', '-Werror', code, '-o', program], check=True)
        subprocess.run([program], check=True)
    print('PASS CLIC slots')


if __name__ == '__main__':
    main()
