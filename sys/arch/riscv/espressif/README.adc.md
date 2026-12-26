# ESP32-S31 analog inputs

`espadc` measures voltages with ADC1. Each input is a sensor of `envsys(4)`:

```sh
envstat -d espadc0
```

A program reads the sensor from `/dev/sysmon`, as `envstat` does. Each reading makes
16 conversions and gives their average.

ADC1 has eight channels, and channel n is pin 42 + n. The device tree names the
inputs of a board:

```dts
&adc {
	status = "okay";
	pinctrl-names = "default";
	pinctrl-0 = <&adc_pins>;

	channel@4 {
		reg = <4>;
		label = "GPIO46";
	};
};
```

The pin group turns off the digital input, the output and the pull resistors, and
keeps the pin from `gpio(4)`. ESP-Mosaico has one input, pin 46 of the right slot.
For one more, add the pin 47 to `adc_pins`, and a `channel@5`.

- The range is 0 to 2 V. A higher voltage reads as 2 V. The pins have 3.3 V logic,
  so a voltage above 3.3 V can damage the chip.
- A pin without a connection gives a random voltage.
- The driver uses the line that the factory wrote to the eFuses. Chips with a
  version of the eFuse block below 0.2 do not have it. The line is approximate,
  because ESP-IDF uses it with the bit weights that it measures at the start, and
  the driver uses the weights of the hardware. ESP-Mosaico V1.2 has a
  chip without this line, and nobody has compared its values with a voltmeter yet.
- ADC2 has no driver, because the radio measures its power with it.

The host test is `tests/t_esp32s31_adc.py`.
