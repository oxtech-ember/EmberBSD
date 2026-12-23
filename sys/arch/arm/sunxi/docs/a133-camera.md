# A133 camera

The `sun50i_a133_camera` module gives the camera of an A133 tablet to
video(4). No default configuration loads the module. The camera has no power
until a program opens `/dev/video0`. It loses power at the last close.

## Parts

| Part | Location |
|---|---|
| Clocks, resets and the `csi0` function of PE0 | `sun50i_a100_ccu.c`, `sun50i_a100_gpio.c` |
| Resources in the vendor tree | `sun50i_a133_fdt.c` |
| Power, interrupt, buffers, video(4) | `sun50i_a133_camera.c` |
| Receiver, parser and memory writer registers | `sun50i_a133_vin.c` |
| Sensor identification, mode and stream | `dev/i2c/gcmipi.c` |
| Frame grab tool | `ember/tools/video-grab.c` |

The FDT adapter acts only on an `allwinner,sunxi-vin-media` node. It adds
clocks, resets, two pin groups and `ember,i2c-bus` to that node. It enables
TWI2 for the camera bus. It does not power the camera. The module attaches
only if the kernel added these properties.

## Use

```sh
modload sun50i_a133_camera
video-grab -s 8 > frame.pgm
```

The kernel permits `modload` only at securelevel 0 or lower. For a test on a
normal system, add `sun50i_a133_camera` to `/etc/modules.conf`. The boot
scripts read this file before they raise the securelevel. Do not add this line
to a product image.

`MAKEDEV` creates `/dev/video0` with mode 0666. The A133 image profile
installs `/etc/rc.d/a133_private_video`, which sets 0600 at each start. On a
system that the profile did not build, install
`ember/boot/a133-private-video.rc` under that name. A product that needs the
camera without root needs a group of its own and the mode 0660.

`video-grab` writes one brightness image in PGM format. It uses memory mapped
streaming.

## Bring-up build

Set the make variable `A133CAM_DEBUG` when you build the module to add
`hw.a133cam`. A reboot is the only way to replace a module at securelevel 1. These nodes try sensor
and receiver registers without a new module.

| Node | Action |
|---|---|
| `probe` | Power sensor candidate N and keep it on; -1 powers it off |
| `hold` | Keep the camera powered after the last close |
| `regs` | Sensor registers: `RRVV` writes, `RR?` reads, hexadecimal |
| `vin` | Receiver registers while streaming: `r:off:val` or `r:off?` |
| `override` | `r:off:val` list, written at each stream start |
| `result` | Answer of the last read |

`r` is the number of the register block in `enum a133_vin_region`. A bring-up
build starts the stream also without a mode table. Only the superuser can read
or write the nodes. They do not reach the power supplies or the IOMMU.

## Data path

The sensor sends one MIPI CSI-2 data lane. The path is D-PHY 0, CSI-2 port 0,
parser 0, the input selectors and memory writer 0. The image processor and the
scaler are not programmed.

A YUV sensor gives NV12 frames. A raw sensor gives 8-bit Bayer frames. The
memory writer has no packed YUYV output.

The vendor driver makes 4:2:0 chroma with the scaler. This driver does not
program the scaler, and it is not known what the writer then does. Each buffer
therefore has room for a 4:2:2 frame. At the start of a stream the module
fills the space behind the frame. At the stop it reports a writer that changed
this space. Use only the luminance until a tablet shows the result.

The module uses three contiguous buffers. At each frame start the interrupt
handler gives the writer the next buffer. A workqueue copies the complete
frame to video(4).

The module takes the buffers when it loads and keeps them until it unloads.
It never waits for this memory, because the waiting allocator can stop the
whole system. Load the module at boot, while memory is free.

If the load cannot get the memory, the module reports this. `open` then tries
again and returns `ENOMEM`. The try reclaims no memory. Reboot to recover.

## Sensors

The vendor tree lists several sensor candidates on the same pins. The first
open of the device reads the identifier of the front candidate first. Only
GC2145 and GC02M1 are known to the driver.

GC2145 uses an Apache-2.0 mode table from Espressif, see
`sys/external/apache2/esp-cam-sensor/README`. The mode is 1600x1200 YUYV.

GC02M1 has no mode table, because the known tables are under the GPL. The
driver identifies this sensor but gets no frames from it.

`iic_exec(9)` sends no STOP condition for a write that has all its bytes in the
command argument. `gcmipi.c` puts the value in the data argument.

## Origin and status

The register layout and the step order describe the hardware as the Allwinner
vendor kernel drives it. The source is the `sunxi-vin` driver for sun50iw10.
No code was copied.

Tested on a YS-M33 tablet with a GC2145 front camera:

- the sensor gives its identifier on TWI2;
- 1600x1200 NV12 frames arrive at 7 to 8 frames each second, no overflows;
- the console text of a laptop screen in front of the tablet is readable;
- the camera loses power at the last close.

One tablet stopped all programs during a camera check after 1.5 hours of
other use. That module allocated the buffers at the first open and waited for
them. A reading of the code gives this as the probable cause. No trace
confirms it, and the tablet did not test the new allocation.

That module also had 4:2:0 buffers, and no frame was ever captured with them.
The earlier frames came from a bring-up build with 4:2:2 buffers, in the first
minutes after a boot.

Not tested: colour, a GC02M1 board, `modunload`, power use and long runs. The
hardware test used a module without the later changes to the frame number, the
stream stop and the unload, and a kernel without the `video(4)` changes.
