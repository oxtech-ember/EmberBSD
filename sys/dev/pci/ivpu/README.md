# ivpu: Intel NPU 3720 driver

This driver runs the neural processing unit of Intel Arrow Lake (PCI
8086:ad1d). It loads the NPU firmware, gives each process an NPU address
space, and sends jobs to the firmware.

**Status.** The driver builds as a module for amd64. Its tests pass against a
QEMU model of the device. It ran on a real NPU 3720 (Arrow Lake, MSI Vector
17 HX) on 2026-12-20. All stages 0 to 4 passed. The firmware started and
answered the heartbeat. Two compiled networks (YOLO26n-seg, 640x640 input)
ran 40 jobs. The outputs matched the CPU reference. The device did not
restart, and the module unloaded cleanly.

A second run on 2026-12-21 (kernel b552edbab041) repeated all stages and
both networks. Then it tested the automatic mode on the NPU: three cycles
of open, two networks and idle stop, and two processes with two contexts at
the same time. Last, the two networks ran together for 10 minutes: 66480
jobs, outputs equal to the CPU reference, no restart and no driver error.

The hardware runs did not test these parts: a hung job, an MMU fault, system
sleep with open contexts, a run of one hour, and the idle power state (d0i3).
Only the QEMU model tests the first three.

## Scope

The kernel driver manages the device. It does not parse or compile neural
networks. A userland runtime builds the NPU command buffers and submits them.

| Part | Where |
|---|---|
| Buffers, contexts, submit, wait, cancel, timeout, restart, file interface | `ivpu.c`, `ivpu_job.c`, `ivpu_mem.c` |
| Firmware message format (JSM), engine heartbeat | `ivpu_ipc.c` |
| NPU 3720 registers: power, clock, boot, interrupts, doorbells | `ivpu_hw.c`, `ivpureg.h` |
| NPU MMU: page tables, context and stream tables, commands, events | `ivpu_mmu.c` |
| Firmware file checks, boot parameters | `ivpu_fwimage.c`, `ivpu_fw.c` |
| Network loading, command buffers, input and output preparation | userland runtime (not written) |

The driver supports one hardware generation. A second generation needs its own
register file behind the functions of `ivpu_hw.c`. The other files must not
get register access.

The driver is an original implementation. The Linux `ivpu` driver (GPL-2.0)
was read as a description of the hardware behavior. No code was copied. The
firmware interface headers are the MIT files from Intel, see
`sys/external/mit/intel_npu`.

## Contract

### Inputs

A process opens the device. Each open descriptor is one context with its own
NPU address space. The process can:

- create a buffer (`BO_CREATE`), map it (`BO_INFO`, `mmap`), close it
  (`GEM_CLOSE`);
- submit a job (`SUBMIT`): a list of buffer handles, the command offset in the
  first buffer, a priority 0 to 4;
- wait for the first buffer of a job (`BO_WAIT`) with an absolute
  `CLOCK_MONOTONIC` deadline;
- read device properties (`GET_PARAM`) and the driver version (`VERSION`).

The request numbers, structure layouts and the driver name `intel_vpu` are the
ones of Linux `ivpu` with the BSD `ioctl` encoding (`ivpuio.h`). This keeps the
port of the Intel userland driver small.

### Results

`BO_WAIT` returns the job status of the firmware. 0 is success. 256 means the
driver aborted the job. A job never ends with success unless the firmware
reported it.

### Errors

| Error | Meaning |
|---|---|
| `ENODEV` | The firmware is not running |
| `EIO` | The context had a fault, a firmware command failed, or the device is dead |
| `ETIMEDOUT` | A device step or a wait reached its limit |
| `EINVAL` | Bad argument, flag or priority |
| `ENOENT` | Unknown buffer handle |
| `ENOMEM` | No NPU address space or no usable memory |
| `EBUSY` | All 64 contexts or all queue slots are in use, or the module is in use |
| `ENOSPC` | Too many buffers in one context |

The driver keeps the last device error in `hw.ivpu0.last_error`. It never
moves the work to the CPU. The application must show the failure.

### Capabilities

`GET_PARAM` `CAPABILITIES` reports the DMA memory range. It does not report
userland queue management: the driver creates one firmware queue for each
context and priority.

### Memory ownership

The driver wires all buffer pages for the life of the buffer. A buffer stays
until three things are gone: its handle, all jobs that name it, and all waits
on it. A user mapping keeps the pages after that, but the NPU no longer has
them. Firmware memory, messages and queues belong to the driver.

### Completion, cancel and timeout

- The firmware sends a completion message. A kernel thread ends the job and
  wakes the waiters.
- The firmware has no cancel for one job. To cancel, close the descriptor. The
  driver waits 2 s for the jobs. Then it restarts the device.
- The driver checks the engine heartbeat every 2 s while jobs run. A heartbeat
  that does not advance, or a job older than 60 s, restarts the device.
- An MMU fault, a context violation, a firmware watchdog or a bus error
  restarts the device. All jobs end with status 256. The context that faulted
  or violated its context cannot submit again. Its open descriptor gets `EIO`.
  Open a new one.
- If the NPU MMU does not confirm an invalidation, the driver resets the device
  before it releases the pages. Then the kernel thread starts it again.
- After 3 restarts without a successful job, the device stays off.
- If the device reset fails, the driver clears bus mastering, keeps its memory
  and cannot be unloaded. Restart the computer.

### Release

A close unregisters and destroys the queues of the context in the firmware and
then frees the memory. The driver uses hardware scheduling, so it does not send
`SSID_RELEASE`: Linux sends it only with OS scheduling, and the 37XX firmware
rejects it. A module unload is refused while a descriptor is open.

## Activation stages

`modload` does not touch the device: no register read, no interrupt, no DMA.
The operator raises the stage with `hw.ivpu0.stage`. A lower value switches
the device off and then climbs to that value.

| Stage | Action |
|---|---|
| 0 | Off |
| 1 | Power state D0, memory access on, read the clock fuses |
| 2 | Power the NPU islands. No DMA |
| 3 | MSI interrupt, bus mastering, NPU MMU. First DMA |
| 4 | Load the firmware, start it, set up the scheduler. Jobs are possible |

A failed stage switches the device off and returns the error.

### Automatic mode

`sysctl -w hw.ivpu0.auto=1` lets the programs manage the stage. The default
is 0, so a loaded module never starts the device on its own.

- `open` starts the device (stage 4) when it is not running. A failed start
  is the error of `open`: the error of the stage, for example `ENOENT` for a
  missing firmware file. The failure counts like a restart. After 3 failed
  starts or restarts without a good job in between, `open` returns `EIO` and
  does not touch the device. A write to `hw.ivpu0.stage` clears the count.
- After the last `close`, the driver stops the device when it stays unused
  for `hw.ivpu0.idle` milliseconds (default 10000, -1 never). A new `open`
  starts it again with a cold start.
- System sleep stops the device like stage 0. After the wake the driver
  starts it again only when a descriptor is open, or when `auto` is 0 and the
  device ran before. The open contexts keep their buffers and register their
  queues again at the next job, as after a restart.

## DMA and VT-d

The NPU has its own MMU (SMMUv3 type) between the NPU cores and the system
bus. The driver gives it page tables that name only buffers of the driver and
of the open contexts. All NPU addresses go through these tables.

**The driver does not need VT-d and does not enable it.** The Linux driver
also runs without a host IOMMU. Thus the NPU driver changes nothing for other
PCI devices, such as graphics, NVMe or Wi-Fi. VT-d would protect against a
fault of the NPU MMU setup itself. That is a separate task for the whole
system.

Memory is ordinary write-back memory. The NPU translation unit forces
snooping, so the driver needs no cache flushes and no write-combining
mappings. The NPU can address 38 bits.

## Firmware

The driver loads `vpu_37xx_v1.bin` with firmload(9) from
`/libdata/firmware/intel/vpu/`. Intel distributes the file under its own
license in <https://github.com/intel/linux-npu-driver>, directory
`firmware/bin`. The file is not part of this repository.

The file that the driver was written for:

| Property | Value |
|---|---|
| Source revision | `ad10c532ab076ecd89473366a8e488a2944d524b` (release v1.39.1) |
| SHA-256 | `5e9e0460ec72120138adc209abb6dda46ac465172b1fc914039890083055d8aa` |
| Size | 2436260 bytes |
| Boot API, job API | 3.39, 3.43 |

The driver rejects a file with an unknown header, a boot API major version
other than 3, a job API older than 3.24, or an address range outside its
limits.

## Execution path for networks

Two userland paths exist:

1. **Intel ELF loader and a small runtime.** The network is compiled on
   another computer into an NPU blob. The loader from the Intel
   `npu_compiler_elf` project relocates it. A small runtime builds the command
   buffer and submits it.
2. **Level Zero and OpenVINO.** The Intel userland driver (`libze_intel_npu`)
   on the same kernel interface, then OpenVINO on top.

Take path 1 first. It needs one small Intel library and no new framework.
Path 2 needs OpenVINO in Ports and a port of the Intel driver's Linux
assumptions; it gives a standard API and compilation on the computer itself.
Both paths use the same kernel interface.

The runtime of path 1 is
[`ivpu/` in EmberBSD-Runtime](https://github.com/oxtech-ember/EmberBSD-Runtime/tree/main/ivpu).
It ran two networks on the real NPU on 2026-12-20.

## Use

```sh
modload ivpu
(cd /dev && sh MAKEDEV ivpu0)             # /dev/ivpu0, mode 0600
sysctl -w hw.ivpu0.stage=4
sysctl hw.ivpu0
```

`MAKEDEV` asks the kernel for the dynamic major number of the module, so it
makes the node only while the module is loaded. With `devpubd` running, the
node appears when the driver attaches. The manual page is `ivpu(4)`.

Other sysctl values: `auto`, `idle`, `heartbeat`, `firmware`, `last_error`,
`jobs`, `restarts`, and the raw firmware logs `fwlog` and `fwlog_crit` (root
only).

The module is not loaded automatically.

## Tests

- `tests/dev/pci/ivpu/fwimage_test.c`: host test of the firmware file checks.
- `python3 tests/dev/pci/ivpu/dma-lifetime-test.py`: host test of DMA
  mapping retention after a reset failure and release after a successful
  stop. It compiles the driver's lifecycle functions with test replacements
  for the kernel and device operations. Add `--sanitize` to use ASan and
  UBSan with a compatible host compiler.
- `tests/dev/pci/ivpu/qemu/run.sh`: builds a QEMU device that models the NPU
  registers, its MMU and the firmware messages. Then it loads the module in an
  amd64 guest and runs `ivputest`: stages, jobs, argument checks, two
  processes, MMU fault, context violation, hung job, stop with a running job,
  missing firmware, failed firmware start, failed reset, unload and reload.
  With `EXTRA=<directory>` one more guest starts the NPU and runs `run.sh` of
  that directory, for programs from other repositories.

The model is written from the same understanding of the hardware as the
driver. It proves the driver logic, not the register sequences. For a network
job it checks that the NPU can reach the context save area and the inference
descriptor. It computes nothing.

## Open items

- A hardware run of system sleep. The QEMU tests cover the stage logic, not
  the sleep of the MSI.
- A run of one hour on hardware with two cameras.
- Hardware tests of a hung job and of an MMU fault.
- Runtime package in Ports (the firmware package is `sysutils/ivpu-firmware`).
- Power management while idle (d0i3), frequency and temperature reporting.
- Level Zero and OpenVINO.
