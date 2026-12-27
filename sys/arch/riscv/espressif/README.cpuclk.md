# ESP32-S31 processor clock

`espcpuclk` gives `cpufreqdt` three rates: 320, 160 and 80 MHz. ESP-Mosaico has the
load governor (`CPU_GOVERNOR`) on: 80 MHz without load, 320 MHz with it, and 320 MHz
at once for a touch.

```sh
sysctl machdep.cpufreq.cpu0		# rates, and the time at each one
sysctl kern.cpugov			# the governor
sysctl -w machdep.cpufreq.cpu0.idle=0	# always 320 MHz
```

The clocks of the memory and of the buses come from this clock, so a lower rate also
slows the DMA and the registers. The system timer, the serial port, the display and
the flash memory have other clocks and do not change.

The delays of the mask ROM count processor cycles. The radio tells the ROM the highest
rate, so a delay is longer at a lower rate, but never too short.

The whole ESP-Mosaico V1.2, on its battery, with the clock on the screen and the radio
in power saving, at a fixed rate:

| Rate | Current |
|---|---|
| 320 MHz | 110 mA |
| 160 MHz | 99 mA |
| 80 MHz | 93 mA |
| 40 MHz, from the crystal | 85 mA |

With the governor, the same board at rest needed 87 mA, and 101 mA with
`idle=0` (two pairs of 40 s, measured later than the table). It spent 86 % of the time
at 80 MHz.

The driver also stops the clocks of the units that no EmberBSD driver uses, and the
sound driver stops its clocks and that of the codec at `close()`. With the governor and
a dark panel, this board needs 87 mA with both and 92 mA without them (three pairs of
24 s, with less charge in the battery than above).

The analog part of the ES8311 codec takes 21 mA from the battery, also in silence. The
driver stops it while nobody has the sound device open: 66 mA for the whole board. The
rest of the board, without the processor, takes about 20 mA of this.

40 MHz is not a rate of the driver yet: the radio is not tested with it.
