# ESP32-S31 AXI GDMA controller

The `espressif,esp32s31-axi-gdma` FDT controller has one register range,
`espressif,syscon` referencing the S31 HP clock/reset syscon, three receive
and then three transmit interrupts in channel order, `dma-controller`, and
`#dma-cells = <2>`. The first cell is the hardware peripheral trigger, not a
fixed channel. The second cell is 0 to receive or 1 to transmit. A free channel
of that direction is reserved for each acquisition. CAM0 uses trigger 0, SPI2
uses trigger 1 and SPI3 uses trigger 2. The provider owns the AXI GDMA clock
and address-window registers.

The interrupt controller has few lines and does not take them back. Thus a
channel gets its interrupt line and descriptor memory with its first user, and
keeps them.

The controller accepts one-shot transfers between a device and memory. A
receive request has at most 1024 descriptors, and each bus segment address and
size must be 64-byte aligned. A transmit request has at most 64 descriptors and
needs 4-byte alignment. Unsupported transfer options are rejected. The caller
owns the bus-dma map for the memory and must do the applicable synchronization
before and after a transfer.
A transmit completion means that the channel read all data. The peripheral can
still hold a part of it, so use the peripheral status to find the end.
After the callback, query `fdtbus_dma_result` from deferred thread context;
the result remains available until the next transfer or halt. A completed
transfer must be queried or halted before reusing its channel. Error results
may report zero bytes where the actual partial count cannot be established.
Callers must stop the peripheral from requesting more DMA before halting, and
serialize transfer, result, halt and release for a given channel. The
completion callback should only notify a worker; it must not query, halt, or
release its own channel. A worker uses `fdtbus_dma_halt_checked` before
releasing a channel or destination mapping.
The controller disables interrupts, requests STOP, waits for PARK, drains
callback/result work, resets the channel, and performs post-transfer DMA sync.
Descriptors after a short successful EOF may remain DMA-owned; only the
completed prefix through EOF contributes to the result. On a PARK timeout,
retain the destination mapping and channel; the channel is quarantined from
reuse. This register-level contract follows the IDF DVP stop/restart sequence
and does not claim measurement of external bus transactions beyond the
controller's PARK indication. The legacy void halt cannot report a timeout and
panics if checked halt fails.

Descriptor layout and register sequencing are derived from the ESP-IDF v6.1
sources identified in the implementation. Host tests model MMIO and descriptor
ownership; they do not establish real interrupt timing, bus reachability,
PSRAM coherency, sensor operation, or a captured frame. No board node is
provided by this change.
