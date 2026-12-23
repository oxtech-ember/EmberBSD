# ESP32-S31 GPSPI controller

`esp_spi.c` implements the normal kernel SPI interface for GPSPI2/3.
Register definitions and sequencing derive from ESP-IDF 6.1 commit
`fff9895c82d744c7237be8847347bdd1b07c6643`, under Apache-2.0.
Board wiring and physical acceptance belong to DevBoards.

The FDT node requires:

- `compatible = "espressif,esp32s31-spi2"` or `"espressif,esp32s31-spi3"`;
- `reg` covering the controller registers;
- `espressif,syscon` referencing the HP clock/reset register bank;
- a fixed XTAL input in `clocks`, named `xtal` in `clock-names`, and
  optionally the 480 MHz PLL, named `pll`;
- `pinctrl-0` routing the selected clock, data and chip-select signals;
- normal SPI child address cells and `spi-max-frequency` properties.

For transmit DMA, the node also has `dmas` with the name `tx` and the controller
interrupt. Without `dmas`, or if a DMA resource is not available, all transfers
use the FIFO.

The driver selects XTAL with upstream divisors of one. If the
`spi-max-frequency` of a device is above XTAL and the PLL can give more than
XTAL, it selects the PLL and its upstream divisors. For example, a limit of
48 MHz gives 48 MHz with the PLL, and 40 MHz without it. Clock/reset registers are changed under the shared syscon lock. It supports SPI
modes 0–3, single-line transmit/receive and dual/quad transmit. GPSPI2
has six hardware chip selects; GPSPI3 has three. Receive is limited to
10 MHz until GPIO input timing compensation is implemented and checked.
Multi-line receive and receive DMA are not implemented.

Reset configures the S31 data-line idle levels to high for MISO, MOSI,
HOLD and WP, matching ESP-IDF's `SPI_LL_MOSI_FREE_LEVEL` initialization.
This is controller-wide idle-level setup, not panel-specific behavior.

The controller advertises `SPI_CAP_3WIRE`. A transfer with
`SPI_XFER_3WIRE` in `st_flags` uses the S31 `USER.SIO` bit to share MOSI
and MISO on the MOSI pin. The generic SPI core accepts this flag only from a controller
that advertises the capability, and requires nonempty, single-line,
half-duplex data chunks. A transmit chunk followed by a receive chunk keeps
chip select asserted between phases. The GPIO matrix must route the MOSI
signal as both output and input; the CO5300 board pinctrl does so. SIO
transfers do not permit full-duplex or dual/quad chunks.

A write of 256 bytes or more from a 4-byte aligned buffer uses DMA when the
node has it. One DMA operation has at most 32 KiB. The calling thread sleeps
until the controller sent the last bit. These transfers use the 64-byte PIO FIFO:

- all reads, and writes that are shorter or not aligned;
- the last one to three bytes of a DMA write;
- 3-wire transfers;
- all transfers after an error in which the DMA channel did not stop.

Chip select remains asserted across
FIFO blocks, DMA operations and chunks, including changes from a single-line command
to a quad data phase. UPDATE and completion waits are bounded. Timeout
resets only the affected controller, restores its configuration and
completes the transfer once with its unconsumed residuals preserved.
Each transaction holds CS for one SPI clock after its final edge, matching
ESP-IDF master's default `cs_hold=1`.

For diagnostics, read `hw.<gpio-instance>.registers` and
`hw.<spi-instance>.registers` with `sysctl`. For example, when the
instances are `esp32s31_gpio0` and `espspi0`:

```sh
sysctl hw.esp32s31_gpio0.registers
sysctl hw.espspi0.registers
```

The GPIO snapshot contains the output latch (`out`), output enable (`en`)
and input (`in`) register pairs, followed by each valid pin's IO_MUX
(`mux`), output matrix selection (`outsel`) and GPIO pin (`pin`) registers.
The SPI snapshot contains the shared clock/reset register (`clkrst`),
controller clock gate (`gate`), command, control, clock, user, user1,
user2, miscellaneous and raw DMA interrupt registers. Values are hexadecimal.
These are best-effort snapshots: hardware can change between reads, and
register values are not measurements of pad voltage.

Host regression (actual driver functions with modeled registers):

```sh
"$HOST_PREFIX/bin/python3.15" sys/arch/riscv/tests/t_espspi_pio.py \
    --source "$OS_SOURCE" --host-prefix "$HOST_PREFIX" --work "$TEST_OUTPUT"
```

The test covers divider bounds, FIFO tails, DMA writes and their failures, mixed widths, chip select,
receive, timeout/reset/retry and completion. It does not establish
physical pin timing, peripheral operation or kernel ABI compatibility;
those require a target kernel build and execution on hardware.
