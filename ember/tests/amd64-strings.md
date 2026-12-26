# Compare amd64 libc string routines

Use the same static executable on an amd64 machine and in a VM.
The test links the integer assembly and the SSE2 routines under private names.
It does not install a library.

## Build

Run this command from the OS source root. Set `sdk` to the native SDK prefix.
Set `tools` to the OS tool directory that contains `bin/nbmake-amd64`.
The wrapper must select an existing amd64 sysroot with `usr/lib/libc.a`.
Set `out` to a writable directory.

```sh
"$sdk/bin/python3.15" ember/tests/amd64-strings.py \
    --host-prefix "$sdk" --tools "$tools" --output "$out/amd64-strings"
```

## Measure

Copy `amd64-strings` to an idle EmberBSD amd64 machine.
Select an available CPU. The example uses CPU 1.
Record the machine model, OS revision and whether a hypervisor or emulator ran the test.

```sh
uname -mrs
sysctl hw.model
schedctl -A 1 ./amd64-strings
```

Repeat the full run on the same CPU. Use `-q` only for a quick functional check.
The test checks results and return values next to inaccessible pages.
It then measures repeated calls on the same warm ASCII buffers.
A successful run prints `DONE` and exits with status zero.

## Read the results

Each `PAIR` row gives the operation, byte count, buffer offsets, calls per sample
and eight elapsed times in nanoseconds. The sample order is A B B A B A A B.
Divide each elapsed time by the call count to obtain nanoseconds per call.

| Row | A | B |
|---|---|---|
| `strlen` | Integer `strlen` | SSE2 `strlen` |
| `strcpy` | Integer `strcpy` | SSE2 `strcpy` |
| `wrapper` | Direct SSE2 `stpcpy` | SSE2 `strcpy` through its wrapper |

The test divides the median time for A by the median time for B at each offset.
Each `RATIO` row gives the length and the median ratios for the three operations
in table order. Values above 1 mean that B took less time.
The summary uses matching offsets 0, 1, 7 and 15.
Use the extra `strcpy` pairs to check different source and destination alignments.
Keep native and emulated results separate.
