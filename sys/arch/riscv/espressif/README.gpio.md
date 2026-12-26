# ESP32-S31 pins for programs

`esp32s31_gpio` gives the free pins of a board to `gpio(4)`. The number of a pin
in `/dev/gpio0` is the number of the chip, which ESP-Mosaico also has on its case.

```sh
gpioctl gpio0 38 1			# the level of the output, before it is on
gpioctl gpio0 38 set in out od pu	# open drain, with a pull-up
gpioctl gpio0 38 0			# connect the pin to GND
gpioctl gpio0 38			# read the pin
gpioctl gpio0 38 set tri		# free the pin again
```

`securelevel` 1, which each multi-user startup selects, does not permit a change of
the configuration. Write these lines without `gpioctl` to `/etc/gpio.conf`, and set
`gpio=YES` in `/etc/rc.conf`. A pin from this file permits reading and writing later.

An open-drain pin with a pull-up and the level 1 is a safe start for the pins of a
slot: it reads what another device gives, and an LED between 3.3 V and the pin is on
at the level 0. The pull-up can turn on an input that is active high, for example of a
relay board: use `set in pd` for its pin, and an external pull-down.

The kernel keeps its own pins. `gpio-reserved-ranges` in the device tree names the
pins with a fixed use on the board, and each driver takes the pins that it needs.
Such a pin has no capabilities, and a change gives `ENODEV` or `EBUSY`. A driver
cannot take a pin that a program uses. `gpioctl unset` does not change the pin, so use
`tri` first.

On ESP-Mosaico these pins are free:

| Slot | Pins |
| --- | --- |
| Right | 5, 10, 11, 38, 47 |
| Left | 4, 12-19, 33, 34, 48, 53, 55, without those that the camera of the kernel configuration uses |

46 at the right is the [analog input](README.adc.md).
`ESP_MOSAICO_SC101IOT` uses all pins of the left slot, but it frees 34 if it does not
find its sensor. 33 and 34 are also the USB port for debugging: the first `set` stops
this port until the next restart.

The signals have 3.3 V, and 5 V can damage the chip. There are no interrupts for
programs.

The host tests are `tests/t_esp32s31_gpio_bus.py` and
`tests/t_esp32s31_gpio_usb.py`, and
`tests/arch/riscv/test-esp32s31-pinctrl.py` of the source tree.
