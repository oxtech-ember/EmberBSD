# Precision Touchpad power transition contracts

Run with GCC 16 and Python 3 on the selected build host:

```sh
CC=/path/to/gcc16 python3 sys/dev/i2c/tests/run-imt.py
CFLAGS='-fsanitize=undefined -fsanitize-undefined-trap-on-error -fno-sanitize-recover=all' \
    CC=/path/to/gcc16 python3 sys/dev/i2c/tests/run-imt.py
CFLAGS=-fanalyzer CC=/path/to/gcc16 python3 sys/dev/i2c/tests/run-imt.py
```

`BUILD_DIR` retains generated sources, preprocessed contexts, and executables
for analysis. Without it, the runner removes its temporary directory.

The first contract compiles every function from the real `imt.c` adapter.
Userland doubles replace kernel includes and external boundaries.
The transport double models feature report reads, writes, and parent resets.
The test exercises the registered PMF callbacks after the parent reset.
It checks mode restoration, polling, open reference ownership, failed restore
and retry, closed devices, input suppression, and stale tap and button release.

The second contract extracts the real report functions and command dispatcher
from `ihidev.c`. The I2C boundary checks acquisition, transfers, and release flags,
including the report identifier mismatch path. Existing report APIs must keep
non-polling behavior. The dispatcher retains its kernel sign-comparison policy.

These tests do not exercise PMF traversal, actual I2C hardware, kernel locking,
wscons queues, or sleep firmware. Check those on a coherent kernel separately.
Compile both drivers against the selected kernel configuration as well.
The contact decoder and pointer policy have separate tests in
`sys/dev/hid/tests/run-hidmt.sh`.

## Review Dev Bots #472: gestures, lifecycle, timer

`run-imt-gesture.sh` (any C23 compiler, no GCC 16) builds the real `imt.c`
adapter together with the real `hid.c` and `hidmt.c`, feeds it reports in the
format of the ELAN 04f3:31fd descriptor and checks: CANCEL on disable,
suspend and resume in the middle of a swipe; gestures or hybrid switched off
and on (candidate and assembler are dropped); a lost report, a frame without
continuation and a silent device (timer); lost `wsmouse_gesture()` events
(END/CANCEL retried, BEGIN lost silences the swipe, UPDATE deltas carried);
`WSMOUSEIO_GGESTURE`; the defaults with all sysctls off (no timer, no
traffic). `imt_doubles.h` is shared with `t_imt.c`.

```sh
CC=clang sh sys/dev/i2c/tests/run-imt-gesture.sh
# red run against the pre-review sources (a checkout of the sys/ tree):
LEGACY_SYS=/path/to/old/sys sh sys/dev/i2c/tests/run-imt-gesture.sh
```

## Random touch sequences (`t_imt_gesture_fuzz.c`)

`run-imt-gesture.sh` also runs random touch sequences through the real
`imt.c`, `hid.c` and `hidmt.c`. The reports use the 347d:7640 descriptor of
`sys/dev/hid/tests/ptp_descriptor.h`: five contacts in one report, no hybrid
frames. The settings are those of a QBOOK15: tapping, two-finger right tap,
three-finger drag, scrolling and gestures on, hybrid off.

Half of the sequences are four-finger swipes in all directions. In some of
them a finger lifts and lands again. The other sequences have one to five
fingers, palms, clicks of the switch, silent gaps and lost lift reports.
The callout runs only when the adapter armed it. A model of the
libopeninput wscons bridge receives the gesture events.

The runner uses three loss rates: 0, 2 and 20 percent of the reports lose
their first `wsmouse_gesture()` or `wsmouse_pinch()` call (a full event
queue). After every sequence all fingers are up and the timer has run out.
Then no swipe or pinch must be open, no button must be down, `hidmt_live()`
must be false and the timer must not be armed. No UPDATE must arrive
outside a gesture. A BEGIN must not arrive over an open gesture of the
other family.

`IMT_FUZZ_SEQUENCES` sets the number of sequences for each loss rate
(default 20000, about two seconds each). The program takes the number of
sequences, the loss rate and a seed as arguments.

These mutants of `imt.c` make the test fail: a lost END that is not
retried, no timer for a pending CANCEL, and no button release when the
silence timer releases a three-finger drag.
