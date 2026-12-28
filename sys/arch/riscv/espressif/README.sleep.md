# ESP32-S31 light sleep

`espsleep` stops the crystal and all PLLs of the chip. The memories, the external RAM
and the registers of the units keep their contents, so the drivers have nothing to
save, and the programs continue where they were.

```sh
sysctl -w machdep.sleep=600	# sleep for 10 minutes, or less; at most 12 hours
sysctl machdep.sleep		# how long the last sleep was, in seconds
sysctl machdep.wakeup		# what ended it: timer or pin
```

A low level at a pin of the property `wakeup-gpios` also ends the sleep. On
ESP-Mosaico these are the touch panel and the orange button. The driver of the pin
gets its interrupt after the sleep.

The command returns after the sleep. In the sleep:

- the radio has no power. The driver takes the Ethernet interfaces down before, and up
  again after. The station needs some seconds to join again.
- the monotonic clock stops, and the time of day does not: the driver adds the time of
  the low-power timer. Its RC oscillator is not accurate, so the driver measures it with
  the crystal between two sleeps.
- the drivers of the chips on the I2C buses suspend them before, and resume them after,
  if they can (`pmf(9)`). On ESP-Mosaico these are the motion sensor and the
  magnetometers.
- the external RAM stops, so no DMA can run. With an open sound or camera the command
  returns `EBUSY` after one second.

The ESP-Mosaico V1.2, on its battery and with a dark screen, needs 9 mA in the
sleep. A camera module adds 4 to 5 mA, also when the camera is off, and a USB adapter
at the console pins about 5 mA. The half sleep of the external RAM gave no measurable
gain, so the driver does not use it.

## What the chip needs

ESP-IDF v6.1 gives the register values. These points were not clear from it:

- The power management unit must not use the crystal as its clock
  (`LPCLK_ROOT_FAST_SEL`), or the chip never wakes up.
- After the sleep, the unit loads the registers for the active state. After a reset,
  they do not turn on the bus to the low-power part (`PMU_HP_CNTL_LP_BUS`) and its
  clock (`PMU_HP_SYSCLK_EN`). Then each read from that part gives 0, and the processor
  waits for its own wakeup without end.
- The external RAM gets its power from a regulator of the chip. That needs the full
  bias current in the sleep, so the bits `PD_CUR` must be 0.
- The external RAM has no clock during the change, so the code and its stack are in
  the internal RAM, and the MMU is off: the page tables are in the external RAM.
- Each PLL needs a calibration after the sleep.

The watchdog of the low-power part resets the chip if it does not wake up 10 seconds
after the last possible moment.
