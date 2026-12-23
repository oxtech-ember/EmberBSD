# Kernel code in the internal RAM

The kernel of a Mosaico board runs from PSRAM, behind a small instruction
cache. The option `RISCV_FAST_TEXT` puts the frequent part of the kernel code
into a free part of the internal RAM, where a cache miss does not occur.

| Range | Owner |
|---|---|
| `0x2f000000`–`0x2f030000` | OpenSBI |
| `0x2f030000`–`0x2f050000` | the memory pool of the radio (`esp_wifi_os.c`) |
| `0x2f050000`–`0x2f05f000` | the wire buffers of the display (`display_sram` in the device tree) |
| `0x2f05f000`–`0x2f07afb0` | this code: `RISCV_FAST_TEXT`, `RISCV_FAST_TEXT_SIZE` |
| `0x2f07afb0`–`0x2f080000` | the data of the mask ROM |

`conf/kern.ldscript` links the input sections of `conf/esp32s31.fasttext` to
that address and puts their image after `.text`. `locore.S` copies the image
and maps the memory at its physical address before it starts the MMU. UVM then
gets the pages of the image. The linker stops with an error if the code is too
large.

The option is only for configurations of this chip. QEMU does not have this
memory, so `ESP32S31` does not set the option.

## The list

A line that has no input section any more has no effect: the function goes back
to `.text`. Thus a change of the kernel does not break the list, but the list
can become less useful. To make it again, sample the program counter in the
timer interrupt during a startup and during file operations, and sort the input
sections of `netbsd.map` by samples for each byte. Do not use:

- `locore.o`, which runs before the copy;
- `espwifi.o`, which is one large section;
- the idle loop.

## Measurements

ESP-Mosaico V1.2, kernel with `-Os`, medians of 11 or 22 runs, with the
first 44 KB of the list:

| Operation | PSRAM | Internal RAM |
|---|---|---|
| `getppid` | 1.4 µs | 1.2 µs |
| `fork`, `exit` and `wait` | 1908 µs | 1630 µs |
| `vfork` | 276 µs | 236 µs |
| `open` and `close` | 466 µs | 268 µs |
| `read` of 4 KB from the page cache | 43 µs | 37 µs |
| page fault, new anonymous page | 72 µs | 60 µs |
| page fault, cached file page | 10.8 µs | 8.2 µs |
| `mmap` and `munmap` | 18 µs | 12 µs |

The rc scripts take 3.3 s instead of 3.55 s (means of 9 and 4 startups, with
0.2 s of scatter). The copy-on-write fault did not become faster.
