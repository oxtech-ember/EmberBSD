#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD contributors (AI-assisted).
"""Exercise piixpm's I2C rescan with two child interfaces."""

import argparse
from pathlib import Path
import subprocess
import tempfile

source = Path(__file__).resolve().parents[2] / "sys/dev/pci/piixpm.c"
driver = source.read_text()
start = driver.index("static int\npiixpm_rescan(")
rescan = driver[start:driver.index("\n}", start) + 2]

fixture = r'''
#include <assert.h>
#include <stddef.h>
#include <string.h>

typedef struct piixpm_softc *device_t;
struct i2c_controller {
        void *ic_cookie, *ic_acquire_bus, *ic_release_bus, *ic_exec;
};
struct i2cbus_attach_args { struct i2c_controller *iba_tag; };
struct piixpm_softc {
        int sc_numbusses;
        struct i2c_controller sc_i2c_tags[2];
        struct { int sda; device_t softc; } sc_busses[2];
        device_t sc_i2c_device[2];
};
struct cfargs { const char *iattr; };
#define CFARGS_NONE ((struct cfargs){ .iattr = NULL })
#define CFARGS(...) ((struct cfargs){ __VA_ARGS__ })
#define device_private(d) (d)
#define ifattr_match(a,b) ((a) == NULL || strcmp(a, b) == 0)
#define PIIXPM_IS_SB800GRP(sc) 0
#define PIIXPM_IS_FCHGRP(sc) 1
#define piixpm_i2c_sb800_acquire_bus NULL
#define piixpm_i2c_sb800_release_bus NULL
#define piixpm_i2c_exec NULL
#define piixpm_iicbus_print NULL
static int init_count, fini_count, probes;
#define iic_tag_init(t) (init_count++)
#define iic_tag_fini(t) (fini_count++)

static device_t
config_found(device_t parent, struct i2cbus_attach_args *iba, void *print,
    struct cfargs args)
{
        /* An unspecified interface fails on the I2C plus watchdog parent. */
        assert(args.iattr != NULL && strcmp(args.iattr, "i2cbus") == 0);
        assert(iba->iba_tag->ic_cookie != NULL);
        return ++probes == 2 ? NULL : parent;
}
''' + rescan + r'''

int
main(void)
{
        struct piixpm_softc dev = { .sc_numbusses = 2 };

        assert(piixpm_rescan(&dev, NULL, NULL) == 0);
        assert(probes == 2 && init_count == 2 && fini_count == 1);
        assert(dev.sc_i2c_device[0] && !dev.sc_i2c_device[1]);
        assert(piixpm_rescan(&dev, "amdfchwdtbus", NULL) == 0);
        assert(probes == 2 && init_count == 2);
        assert(piixpm_rescan(&dev, "i2cbus", NULL) == 0);
        assert(dev.sc_i2c_device[1] && probes == 3 && init_count == 3);
        assert(piixpm_rescan(&dev, NULL, NULL) == 0);
        assert(probes == 3 && fini_count == 1);
        return 0;
}
'''

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--cc", required=True)
args = parser.parse_args()
with tempfile.TemporaryDirectory(prefix="piixpm-rescan-") as tmp:
    exe = Path(tmp) / "test"
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Werror", "-x", "c",
                    "-", "-o", exe], input=fixture, text=True, check=True)
    raise SystemExit(subprocess.run([exe], cwd=tmp).returncode)
