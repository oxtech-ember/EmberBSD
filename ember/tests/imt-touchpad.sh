#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD (AI-assisted).
# Run the host tests of the Precision Touchpad driver: the hidmt contact
# policy (sys/dev/hid/tests) and the imt adapter with its random touch
# sequences (sys/dev/i2c/tests).  CC selects the compiler.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
sys=$here/../../sys
sh "$sys/dev/hid/tests/run-hidmt.sh"
sh "$sys/dev/i2c/tests/run-imt-gesture.sh"
