# YS-M33 A133: first CPU frequency trial

The boot loader leaves the CPU at 1008 MHz. `EMBER64` has
`options SUN50I_A133_CPU_DVFS`, so the kernel can change the rate. It does
not change it at boot. Only `machdep.cpufreq` and thermal throttling do.

One YS-M33 of class `b2` passed this procedure up to 1512 MHz at 1100 mV
on 23 December 2026. The CPU reached 74.5 C in 30 minutes of load with the
application on screen. Run the procedure again for another chip class or
another enclosure.

## Factory limits

| Limit | Value | Source |
|---|---|---|
| CPU cooling starts | 80 C | vendor device tree, `cpu_thermal_zone` |
| Critical temperature | 105 C | same |
| Highest CPU voltage | 1180 mV | vendor operating-point table |

The kernel throttles to 408 MHz at 80 C and returns at 70 C. It has no
shutdown at 105 C.

The top rate depends on the speed class of the chip. Class `a*` stops at
1464 MHz, `b*` at 1512 MHz and `c0` at 1608 MHz. Do not add points or
voltages.

## Kernel

On a tablet that did not pass this procedure, boot the kernel from RAM.
Then a power cycle always returns to the installed system. If the tablet
stops, hold the power button.

## Before the first step

Record the output of these commands:

```sh
dmesg | grep -E 'CPU clock|cpufreq|a133 cpufreq'
sysctl hw.sun50ia100ccu0 machdep.cpufreq
envstat -d sun50ia133ths0
```

Expect `boot rate kept: 1008 MHz`. Stop if the class is not known: the
kernel then offers no point above 1008 MHz.

## Steps

`ember/tools/a133-cpu-step.sh` does one step. It loads all cores with work
that it can verify, records rate, voltage and temperature each 5 seconds,
and returns to the start rate.

1. Run `sh a133-cpu-step.sh 1008 300`. This is the reference under load.
2. Take each value of `machdep.cpufreq.*.available` above 1008, in rising
   order. Run it for 60 seconds. If it passes, run it for 300 seconds.
3. Stop at the first `FAIL`, hang or reset. Do not try a higher value.
4. Run the highest passed value for 1800 seconds with the screen on.

After each step check that the script reports the start rate again, and
that the tablet still answers.

Send back the full output of each step.

## After acceptance

Set the accepted rate in `/etc/sysctl.conf`. Use the node name that
`sysctl machdep.cpufreq` shows:

```
machdep.cpufreq.cpu0.target=1512
```

A fixed point also stays in use when the tablet is idle.
