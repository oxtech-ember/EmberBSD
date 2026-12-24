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
| Sensor identification, modes, exposure and stream | `dev/i2c/gcmipi.c` |
| Frame grab tool | `ember/tools/video-grab.c` |
| Long stream check, numbers only | `ember/tools/video-stream.c` |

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

`video-grab` writes one brightness image in PGM format. With `-c` it writes a
colour PPM image. It uses memory mapped streaming.

```sh
video-grab -c > frame.ppm
video-grab -c -m 1600x1200 > large.ppm
video-grab -c -b -v > backlit.ppm
```

## Picture size

| Size | Frames each second | Status |
|---|---|---|
| 800x600, default | 30 in the table, 30.14 measured | Tested |
| 1600x1200 | 7 in the table, 8.14 measured | Tested |

`VIDIOC_S_FMT` selects the smallest mode that covers the size. It fails with
`EBUSY` while another size streams. The driver keeps the mode until the module
unloads.

## Exposure

The GC2145 sets its exposure and gain itself. The mode tables turn the
automatic white balance on too. V4L2 controls change the exposure.

| Control | `video-grab` | Meaning |
|---|---|---|
| `V4L2_CID_AUTOGAIN` | `-e` turns it off | Automatic exposure on the sensor |
| `V4L2_CID_BACKLIGHT_COMPENSATION` | `-b` | Measure only the centre of the picture |
| `V4L2_CID_BRIGHTNESS` | `-y` | Luminance that the automatic exposure aims at, 16 to 240 |
| `V4L2_CID_EXPOSURE` | `-e` | Exposure in sensor lines, without automatic exposure |
| `V4L2_CID_GAIN` | `-g` | Global gain register, 4.4 fixed point |

Manual exposure (`-e`) and manual gain (`-g`) are not verified. Use the
automatic exposure. See [Open questions](#open-questions).

`-b` or a larger `-y` are meant for a dark object before a bright ceiling. The
object must be in the centre for `-b`. Neither is verified. While the camera streams, `VIDIOC_G_CTRL`
reads the exposure and the gain from the sensor. `video-grab -v` prints them.

The driver keeps the controls until the module unloads. `video-grab -a`
returns them to the defaults.

The automatic exposure also drives a pre gain and a post gain, registers
`b1` and `b2`. `V4L2_CID_GAIN` does not include them. Without the automatic
exposure the driver writes their reset values, 32 and 64. At each stream stop
the log gives the exposure, the three gains and the measured luminance.

### Open questions

Do not rely on manual exposure or manual gain. The automatic exposure repeats:
its means were 68, 67 and 72 in the run below. The manual controls did not give
a predictable picture.

A run on 25 December 2026 took eight 800x600 frames of one scene. The module
writes `b1` and `b2` in manual mode. The mean is the brightness from 0 to 255.
Dark pixels are below 32. Bright pixels are 224 and above.

| Frame | Setting | Lines read back | Gain `b0`/`b1`/`b2` | Mean | Centre mean | Dark | Bright |
|---|---|---|---|---|---|---|---|
| 1 | automatic | 1284 | 85/53/64 | 68 | 116 | 37 % | 3 % |
| 2 | 25 lines | 25 | 85/32/64 | 74 | 86 | 66 % | 25 % |
| 3 | 100 lines | 100 | 85/32/64 | 111 | 149 | 51 % | 39 % |
| 4 | 400 lines | 400 | 85/32/64 | 100 | 139 | 18 % | 3 % |
| 5 | 100 lines, gain 32 | 100 | 32/32/64 | 138 | 166 | 44 % | 53 % |
| 6 | automatic | 1284 | 85/53/64 | 67 | 115 | 36 % | 3 % |
| 7 | automatic, frame 301 | 1284 | 85/53/64 | 72 | 120 | 33 % | 3 % |
| 8 | 100 lines, frame 301 | 100 | 85/32/64 | 84 | 101 | 26 % | 1 % |

Frames 1 to 6 are the 31st frame of the stream.

- More lines gave a darker picture: 100 lines gave 111, 400 lines gave 100.
- Less gain gave a brighter picture: gain 85 gave 111, gain 32 gave 138.
- One setting did not repeat: frame 3 gave 111, frame 8 gave 84.

Four explanations were written before the run:

| Explanation | Result |
|---|---|
| The automatic exposure uses another exposure than it reports | Not confirmed: the manual means do not rise with the lines |
| A manual write does nothing, or uses other units | Rejected: the means differ by more than 5. This is weak, because one setting did not repeat |
| The automatic exposure uses much less gain | Rejected: its gain is 85/53/64, the manual gain is 85/32/64 |
| The frame comes before the setting, or is not settled | Remains: only its sign appeared, frames 3 and 8 differ |

The cause is not known. All manual exposures of the run are shorter than one
flicker step of 428 lines. The light can then change the mean from frame to
frame. This is a guess.

Next step: take two frames at 428 lines and two at 856 lines, with steady light
and no screen in view. Equal settings must agree within 5. The frames at 856
lines must be brighter than the frames at 428 lines.

The datasheet lists `03` and `04` as read only, but the readback follows the
write. The measured luminance read 4 with automatic frames and 1 with manual
frames, against a target of 123. Do not rely on this value.

The target (`-y`) and the centre measurement (`-b`) showed no clear effect. An
earlier run got means of 71 and 74 with them, against 68 without them. The
automatic frames alone spread from 67 to 72. A highlight limit of the
automatic exposure can explain that. The table leaves bit 7 of page 1 register `0b`,
"fix target", clear. This is not tested.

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
program the scaler. A tablet run showed that the writer then stays inside an
NV12 frame. Each buffer keeps room for a 4:2:2 frame. At the start of a stream
the module fills the space behind the frame. At the stop it reports a writer
that changed this space.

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

GC2145 uses Apache-2.0 mode tables from Espressif, see
`sys/external/apache2/esp-cam-sensor/README`. The modes give YUYV. The
800x600 mode reads the whole sensor area and scales it down.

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

A later run streamed 1600x1200 for 600 seconds at 8.14 frames each second,
with no lost frames and no overflows. It also opened the camera 20 times.

A later run streamed 800x600 for 60 seconds: 1809 frames, 30.14 each second,
no lost or short frames. The longest gap was 34 ms. `video-stream -t 60` gives
these numbers. A 1600x1200 colour frame
had correct colours and orientation.

Not tested: a GC02M1 board, `modunload` and power use.
