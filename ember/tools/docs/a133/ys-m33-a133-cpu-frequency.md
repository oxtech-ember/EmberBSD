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

## Rate by load

Do not keep a fixed rate of 1512 MHz. The tablet must stay cool when it is
idle. `EMBER64` has `options CPU_GOVERNOR` for that. It is off at boot.

```sh
sysctl -w machdep.cpufreq.cpu0.target=1512
sysctl -w kern.cpugov.enable=1
```

`target` is the rate under load. `idle` is the rate without load. Its default
is 816 MHz here: the fastest rate at the lowest voltage.

| Node | Meaning |
|---|---|
| `kern.cpugov.enable` | 1: the governor moves the rate. 0: the rate is `target` |
| `machdep.cpufreq.cpu0.idle` | rate without load; 0 keeps `target` |
| `kern.cpugov.up_ms` | busy window that raises the rate (at most 32 clock ticks) |
| `kern.cpugov.hold_ms` | quiet time before the rate drops |
| `kern.cpugov.demand` | 1 while full speed is needed |
| `kern.cpugov.raises` | number of raises since boot |
| `kern.cpugov.input_raises` | raises that input events caused |
| `kern.cpugov.last_raiser` | thread that was busy at the latest raise, or `input` |
| `machdep.cpufreq.cpu0.residency` | time at each rate since boot, `MHz:ms` |
| `kern.cpugov.last_up_us`, `max_up_us` | time from the cause to the applied rate |

A raise needs one of these:

- a CPU was busy for three quarters of the last `up_ms`;
- a program received keyboard, mouse or touch events.

The governor has no timer while the rate is low. An idle CPU has no clock
tick, so it adds no wakeups. Voltage order and the 80 C limit stay in the
`cpufreq` driver.

## Trial result

The same tablet ran a kernel from `12ecc55ce` on 23 December 2026:

- a load raised the rate to 1512 MHz in 9.5 to 10.8 ms (9 of 10 runs; in the
  tenth run the rate was already high);
- the rate returned to 816 MHz after 1.5 s (2.2 s in one run);
- idle for 10 minutes: CPU 45 to 47 C;
- in 60 s of idle the demand was up in 7 samples of 60 (3 raises).

On the same screen of the application, the governor added no interrupts
(283 and 280 per second off, 272 and 275 on).

A kernel from `e9c8e0a6f0` with `CPU_GOVERNOR_DEFAULT_ON` then started the
governor at boot, with no `sysctl` setting:

| Idle state | 816 MHz | 1512 MHz | Raised by |
|---|---|---|---|
| application on its home screen, 120 s | 106.7 s | 11.9 s | `roomy_tablet` 3, `ioflush` 2 |
| application stopped, 120 s | 112.5 s | 6.0 s | `ioflush` 4 (each 30 s) |
| application on its home screen, 600 s | 536 s | 64 s | not recorded |

The CPU stayed at 45 C. The raises are real work and not the measurement.
`max_up_us` was 20.2 ms. That raise belongs to the boot: three boots of
`EMBER64_A133` gave 19.8 to 20.0 ms right after the start (28.9 ms with the
debug kernel). In 100 later loads no raise took more than 10.9 ms. The
application was not checked with a finger.

## Measure

A shell command is itself a load and can raise the demand. `sysctl
machdep.cpufreq.cpu0.current` therefore reports the target rate on an idle
tablet. Read `residency` twice with a long wait between, or use
`ember/tools/cpugov-probe.c`. It stays running and sleeps between samples.
Its `idle` command also names the thread of each raise.

```sh
cc -O2 -o cpugov-probe cpugov-probe.c
```

1. Leave the tablet idle for 10 minutes. Record the temperature.
2. Record `vmstat -i`, run `./cpugov-probe idle 60`, record `vmstat -i`
   again.
3. Run `./cpugov-probe load 10`. It reports the time from the start of the
   load to the target rate, and back to the idle rate.
4. Touch the screen while the application runs. Then record
   `kern.cpugov.last_up_us` and `max_up_us`.

`./cpugov-probe input DEVICE` checks an input device that no program has
open.

## After acceptance

Add this line to the kernel configuration of the accepted board:

```
options 	CPU_GOVERNOR_DEFAULT_ON
```

The governor then runs from boot. Load uses the fastest point of the chip
class, and idle uses the `idle` rate. `kern.cpugov.enable=0` in
`/etc/sysctl.conf` turns it off and keeps `target`.
