# CO5300 SPI framebuffer

`cofb` attaches to the `chipone,co5300` SPI child of an FDT SPI bus. The
controller must support the selected transmit width, retain chip select
throughout a multi-chunk transfer, and support the configured SPI mode 0
frequency. The panel node supplies `width` and `height` (width 1–480 divisible
by 4; height 2–480 and even),
`spi-max-frequency`, a `power-supply` regulator, and a nonempty
`chipone,init-sequence`. A `reset-gpios` GPIO is optional: its logical active
level is asserted for 10 ms and released for 150 ms; without it the driver
sends software reset and waits 80 ms.

`chipone,init-sequence` is a byte stream of records: command, data byte count,
16-bit big-endian delay in milliseconds, then that many data bytes. The whole
stream is checked before any command is sent. The panel-specific commands of the
start, orientation, and pixel format belong in the device tree, not in this
driver. The driver itself sends only the commands for a dark panel (refer to
Brightness). The sequence is at most 1024 bytes, with cumulative delays at most 5000 ms,
and must configure native RGB565.

For ordinary single-line writes, the four-byte command header and parameters
are coalesced into one chunk when the combined packet is at most 64 bytes;
larger writes and multi-line data remain separate chunks.

The optional `spi-tx-bus-width` property selects pixel writes: `1` uses the
CO5300 single-line command/pixel-write opcode `0x02`; `4` uses the existing
four-line pixel-write opcode `0x32` and is the default when the property is
absent. Other values are rejected. Initialization commands always use the
single-line opcode. The single-line pixel path is intended for low-speed
controllers such as GPIO SPI, capped at 100 kHz; a full 480 × 480 RGB565 image
requires at least 37 seconds on the wire at that rate, before command and GPIO
overhead. The opcode assignments follow the CO5300 datasheet, page 20. This
mode is selected by configuration and does not fall back after transfer errors.

The driver only writes to the panel. The SPI core applies `spi-max-frequency` to
all transfers, so a slow status read is not available.

The driver creates a wired, zeroed native-endian RGB565 framebuffer exposed
through genfb/wsdisplay, including its normal mmap and framebuffer information
ioctls. Mappings use the cacheable bus-space attribute to match the wired
kernel RAM mapping. Executable mappings are rejected. UART remains the console.
Drawing can start before the panel is ready. The worker thread first resets and
configures the panel, so its settle delays do not hold up the root mount.
The worker compares pairs of adjacent rows with a shadow buffer. It compares
words in place and copies a pair only when it changed. The shadow buffer has the
byte order of the panel. Thus a window of the full width goes out directly from
it. The worker first collects the pixels of a narrower window in a wire buffer.

While the kernel draws the console, the worker reads all rows 20 times per
second. After one second without a change it reads them 5 times per second.
While a program owns the screen, the worker uses the modified state of the
framebuffer pages. It clears that state before it reads the pixels, and reads
only rows on written pages. Thus a later write marks the page again. The worker
does this at the animation rate, because a scan of a still image reads only page
state. It sends these rows at full width directly from the framebuffer and does
not compare or update the shadow buffer. This uses more time on the bus for a
narrow object, but much less processor time: the shadow buffer does not fit in
the cache, and a wire buffer does.

The optional `sram` property names an `mmio-sram` node for the two wire buffers
(together 64 rows of the panel). Use it for memory that has no cache: then the
SPI driver does no cache operation before a transfer, and the buffers do not
remove the framebuffer from the cache. Without the property, or if the memory is
too small, the buffers are in normal kernel memory.

## Brightness

`WSDISPLAYIO_GETPARAM` and `WSDISPLAYIO_SETPARAM` with
`WSDISPLAYIO_PARAM_BRIGHTNESS` control the brightness of the panel (command
`0x51`, 0 to 255). The value 0 makes the panel dark, and the picture stays in
its memory. The worker sends a new value between two scans, because a window can
be in transfer at the time of the request. Until the first request the panel has
the value from `chipone,init-sequence`, but the driver reports 255. The value
stays after the program closes the display.

A dark panel also sleeps. After the value 0 the worker sends "display off"
(`0x28`) and "sleep in" (`0x10`), and does no more scans. For the next value it
sends "sleep out" (`0x11`), the whole picture, "display on" (`0x29`), and then the
brightness. This adds a pause of 120 ms, or 240 ms while the panel goes to sleep. The
light comes only after the whole picture, thus late on a slow bus. On the ESP-Mosaico
V1.2 a dark panel that is awake needs 5 mA more than a panel that sleeps.

## Pixel processor

If the system has a pixel processor (`wscompositor`, for example `espppa`), a
program can use `WSDISPLAYIO_COMPOSE` to copy and blend pictures without the
CPU. The framebuffer must then be physically contiguous. The driver tries this
first, and uses ordinary memory if there is no such range.

`WSDISPLAYIO_GET_SURFACE` gives memory for the pictures. It follows the
framebuffer in the `mmap(2)` range and has contiguous pieces of 512 KB, at most
eight. This memory is never freed, because the driver does not know who maps it.
Thus each user who can write to the display device can make the kernel keep 4 MB.
A request clears the memory, but a program that only maps it can see the
pictures of an earlier program, as it can see the framebuffer.
After some time of operation a small system has free pages, but no free range of
512 KB. Thus the option `CO5300_SURFACE_KB` reserves the memory during the
start of the kernel. The default is 0. A larger request can still get more
pieces, if there are free ranges.

A request usually draws into a back picture and then copies the changed
rectangles to the framebuffer. The driver does the operations before the first
one with a framebuffer destination immediately. Then it waits for the end of
the current scan, does the other operations, and starts the next scan. The scan
does not start during this time. If the current scan takes longer than one
second, as on a single-line bus, the request fails with `EIO`. Thus the panel gets no incomplete picture, and
a program that draws all the time runs at the rate of the panel. The driver
knows the rectangles, so the worker sends only their columns. It starts a new
window if the unchanged columns take longer than the window commands.

## Scan

After a second without a change, the worker compares all rows with the shadow
buffer, sends the different ones and updates the shadow buffer. It also sends
the rows of the direct scans once more, because the shadow buffer is older than
the panel there. It repeats the comparison once per second to find writes
without a page fault. After a mode change it sends all rows.

After a change, the next scan starts `ceil(hz / 63)` ticks after the start of
the previous scan. This is 16 ms at `hz=1000`, the period of the animations in
the EmberBSD QML runtime: with a longer period two of their frames sometimes go
into one scan. If a scan takes longer, the worker waits one tick. After a
transfer error it waits 50 ms.

The text console gets at most 20 scans each second. A line that scrolls the
screen changes all rows, and at 63 scans each second the startup messages used
much of the processor.

A second thread sends the windows. The worker prepares the next window in one
wire buffer while the panel gets the previous one from the other buffer.

Adjacent changed pairs go to the panel in one window of at most 32 rows. After
a comparison the window has the columns from the first to the last change in all
its rows. A word of the framebuffer holds two pixels, so the column extent is
always even. A pair that the panel did not get yet is dirty. It goes out at full
width, or with the columns that the pixel processor wrote. This applies to the
initial contents and to a retry. A pair becomes clean
only after all three commands succeed. The panel height must be even, because the CO5300 needs
windows with an even number of columns and rows (datasheet pp. 159, 161).
Without the pixel processor there is no atomic frame presentation: concurrent
writes can tear and are observed again on a later scan. On a transfer error the scan stops, logs once,
and retries the dirty rows after 50 ms. The window prepared at that moment does
not go out and stays dirty too.
The framebuffer and shadow use 2 * width * height * 2 bytes, without the
memory for pictures. Each of the two
wire buffers adds 32 rows. The wired framebuffer is page-rounded.

This driver has no detach or panel power-off operation; its threads and shared
regulator remain active for the device lifetime. A shared supply is never
disabled by an error cleanup. On genfb attachment failure its backing memory
is retained, because genfb has no unwind API and may retain references to it.

Host tests cover the driver functions. On an ESP-Mosaico board with a 48 MHz bus
the bus takes 19 ms for a full 480x480 picture. A program that copies a full
picture with the pixel processor all the time gets 37 pictures per second. The
datasheet limits the clock of the four-line interface to 50 MHz.

The protocol opcodes follow Espressif's Apache-2.0
[CO5300 SPI implementation](https://github.com/espressif/esp-iot-solution/blob/8eee17c20da66048faa20c683ffeb80bfa85d723/components/display/lcd/esp_lcd_co5300/esp_lcd_co5300_spi.c).
Read framing follows section 4.3, page 28 of the [CO5300 datasheet](https://dl.espressif.com/AE/esp-iot-solution/CO5300_Datasheet_V0.00.pdf).

`sysctl -n hw.cofb0.status` reports a consistent snapshot of refresh activity.
`rows_changed` counts dirty-row attempts, including retries; `rows_sent` counts
successful sends and `errors` counts failed attempts. `last_error` is the last
nonzero transfer error and remains set after recovery. The 32-bit counters wrap.
One attempt may be in flight between the changed and sent/error increments, so
the snapshot does not always satisfy `rows_changed = rows_sent + errors`.
Successful transfers do not prove that the panel displayed the pixels.
