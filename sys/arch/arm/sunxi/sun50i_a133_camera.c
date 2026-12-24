/*-
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The EmberBSD Project
 *
 * Camera of Allwinner A133 tablets as a video(4) capture device.
 *
 * This is a loadable module and no default configuration loads it.  The
 * camera has no power until a program opens the video device, and it loses
 * power at the last close.
 *
 * The sensor controls its exposure.  The V4L2 controls turn that off, set a
 * manual exposure and gain, or change what the sensor measures and aims at.
 * video(4) keeps them, and the mode, until the module unloads.
 *
 * The FDT adapter of the kernel gives the camera node of the vendor tree its
 * clocks, resets, pin groups and I2C bus.  The sensor nodes stay as the
 * vendor wrote them; they list candidates, one of which is on the board.
 *
 * Origin: EmberBSD (AI-assisted).
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/bus.h>
#include <sys/conf.h>
#include <sys/device.h>
#include <sys/errno.h>
#include <sys/gpio.h>
#include <sys/intr.h>
#include <sys/kmem.h>
#include <sys/module.h>
#include <sys/mutex.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/workqueue.h>

#include <dev/clk/clk.h>
#include <dev/fdt/fdtvar.h>
#include <dev/ofw/openfirm.h>
#include <dev/video_if.h>

#include <dev/i2c/gcmipi.h>

#include "sun50i_a133_vin.h"

extern struct bus_space arm_generic_bs_tag;
extern struct arm32_bus_dma_tag arm_generic_dma_tag;

/* One buffer is written, one is programmed and one is read. */
#define A133CAM_NBUF		3
#define A133CAM_NSENSOR		3
/* Fill of a buffer behind the frame: the writer must not change it. */
#define A133CAM_GUARD		0xa5

#define A133CAM_VIN_RATE	300000000
#define A133CAM_MCLK_RATE	24000000

enum a133cam_clock {
	CLK_IOMMU,		/* shared with the display, never disabled */
	CLK_MBUS_CSI,
	CLK_MBUS_ISP,
	CLK_BUS,
	CLK_CSI_TOP,
	CLK_CSI_ISP,
	CLK_MCLK,		/* sensor clock */
	CLK_COUNT
};

static const char * const a133cam_clock_names[CLK_COUNT] = {
	[CLK_IOMMU] = "iommu",
	[CLK_MBUS_CSI] = "mbus-csi",
	[CLK_MBUS_ISP] = "mbus-isp",
	[CLK_BUS] = "bus",
	[CLK_CSI_TOP] = "csi-top",
	[CLK_CSI_ISP] = "csi-isp",
	[CLK_MCLK] = "mclk",
};

struct a133cam_buffer {
	bus_dma_segment_t	seg;
	bus_dmamap_t		map;
	void			*kva;
};

struct a133cam_softc {
	device_t		sc_dev;
	device_t		sc_video;
	int			sc_node;	/* camera node */
	int			sc_vinc;	/* writer node */

	kmutex_t		sc_lock;	/* power and stream */
	kmutex_t		sc_intr_lock;	/* state of the handler */

	bus_dma_tag_t		sc_dmat;
	struct a133_vin		sc_vin;
	bus_size_t		sc_reg_size[A133_VIN_NREGION];
	struct clk		*sc_clk[CLK_COUNT];
	struct fdtbus_reset	*sc_rst_bus, *sc_rst_isp;
	i2c_tag_t		sc_i2c;
	void			*sc_ih;
	struct workqueue	*sc_wq;
	struct work		sc_work;

	/* The sensor, known after the first successful identification. */
	const struct gcmipi_sensor *sc_sensor;
	i2c_addr_t		sc_addr;
	u_int			sc_modeno;	/* mode of the sensor */
	struct gcmipi_controls	sc_ctl;
	struct fdtbus_gpio_pin	*sc_power, *sc_pwdn, *sc_reset;

	bool			sc_powered;
	bool			sc_iommu_clock;
	bool			sc_guard_seen;	/* a clean run was reported */
#ifdef A133CAM_DEBUG
	struct sysctllog	*sc_log;
	char			sc_result[512];
	struct {
		u_int		region;
		bus_size_t	offset;
		uint32_t	value;
	}			sc_override[16];
	u_int			sc_noverride;
	bool			sc_open, sc_hold;
	int			sc_probe;	/* powered candidate or -1 */
#endif

	struct a133_vin_mode	sc_mode;
	struct a133cam_buffer	sc_buf[A133CAM_NBUF];
	size_t			sc_buf_size;

	/* Under sc_intr_lock. */
	bool			sc_streaming;
	bool			sc_work_pending;
	bool			sc_bad;		/* the frame lost data */
	u_int			sc_active, sc_next, sc_done;
	u_int			sc_vsyncs, sc_frames, sc_errors;
};

/*
 * Sensor power.  The order and the delays follow what the vendor kernel does
 * for these two sensors.
 */
static void
a133cam_sensor_on(struct a133cam_softc *sc,
    const struct gcmipi_sensor *sensor)
{

	fdtbus_gpio_write_raw(sc->sc_reset, 0);
	fdtbus_gpio_write_raw(sc->sc_pwdn, !sensor->run_level);
	fdtbus_gpio_write_raw(sc->sc_power, 1);
	delay(5000);
	(void)fdtbus_pinctrl_set_config(sc->sc_node, "mclk");
	(void)clk_set_rate(sc->sc_clk[CLK_MCLK], A133CAM_MCLK_RATE);
	(void)clk_enable(sc->sc_clk[CLK_MCLK]);
	delay(5000);
	fdtbus_gpio_write_raw(sc->sc_pwdn, sensor->run_level);
	kpause("a133cam", false, mstohz(10) + 1, NULL);
	fdtbus_gpio_write_raw(sc->sc_reset, 1);
	kpause("a133cam", false, mstohz(20) + 1, NULL);
}

static void
a133cam_sensor_off(struct a133cam_softc *sc)
{

	fdtbus_gpio_write_raw(sc->sc_reset, 0);
	(void)clk_disable(sc->sc_clk[CLK_MCLK]);
	(void)fdtbus_pinctrl_set_config(sc->sc_node, "idle");
	fdtbus_gpio_write_raw(sc->sc_power, 0);
	fdtbus_gpio_write_raw(sc->sc_pwdn, 0);
}

static void
a133cam_release_pins(struct a133cam_softc *sc)
{

	if (sc->sc_power != NULL)
		fdtbus_gpio_release(sc->sc_power);
	if (sc->sc_pwdn != NULL)
		fdtbus_gpio_release(sc->sc_pwdn);
	if (sc->sc_reset != NULL)
		fdtbus_gpio_release(sc->sc_reset);
	sc->sc_power = sc->sc_pwdn = sc->sc_reset = NULL;
}

static int
a133cam_find_sensor_node(struct a133cam_softc *sc, int index)
{
	char type[16];
	const char *s;
	int child;

	snprintf(type, sizeof(type), "sensor%d", index);
	for (child = OF_child(sc->sc_node); child != 0; child = OF_peer(child)) {
		s = fdtbus_get_string(child, "device_type");
		if (s != NULL && strcmp(s, type) == 0)
			return child;
	}
	return 0;
}

/* Take the control pins and the address of one candidate of the tree. */
static int
a133cam_acquire_sensor(struct a133cam_softc *sc, int index,
    const struct gcmipi_sensor **sensorp)
{
	const struct gcmipi_sensor *sensor;
	char prop[32];
	const char *name;
	uint32_t addr;
	int node;

	node = a133cam_find_sensor_node(sc, index);
	if (node == 0)
		return ENOENT;
	snprintf(prop, sizeof(prop), "sensor%d_mname", index);
	name = fdtbus_get_string(node, prop);
	if (name == NULL)
		return ENOENT;
	if (strcmp(name, "gc2145_mipi") == 0)
		sensor = &gcmipi_gc2145;
	else if (strcmp(name, "gc02m1_mipi") == 0)
		sensor = &gcmipi_gc02m1;
	else
		return ENOENT;
	snprintf(prop, sizeof(prop), "sensor%d_twi_addr", index);
	if (of_getprop_uint32(node, prop, &addr) != 0)
		return ENOENT;

	snprintf(prop, sizeof(prop), "sensor%d_power_en", index);
	sc->sc_power = fdtbus_gpio_acquire(node, prop, GPIO_PIN_OUTPUT);
	snprintf(prop, sizeof(prop), "sensor%d_pwdn", index);
	sc->sc_pwdn = fdtbus_gpio_acquire(node, prop, GPIO_PIN_OUTPUT);
	snprintf(prop, sizeof(prop), "sensor%d_reset", index);
	sc->sc_reset = fdtbus_gpio_acquire(node, prop, GPIO_PIN_OUTPUT);
	if (sc->sc_power == NULL || sc->sc_pwdn == NULL ||
	    sc->sc_reset == NULL) {
		a133cam_release_pins(sc);
		aprint_error_dev(sc->sc_dev, "%s: no control pins\n", name);
		return ENXIO;
	}

	/* The tree gives the 8-bit form of the address. */
	sc->sc_addr = addr >> 1;
	*sensorp = sensor;
	return 0;
}

/* Power the candidate and keep it powered if it answers with its ID. */
static int
a133cam_try_sensor(struct a133cam_softc *sc, int index)
{
	const struct gcmipi_sensor *sensor;
	uint16_t id = 0;
	int error;

	error = a133cam_acquire_sensor(sc, index, &sensor);
	if (error != 0)
		return error;
	a133cam_sensor_on(sc, sensor);
	error = gcmipi_read_id(sc->sc_i2c, sc->sc_addr, &id);
	if (error == 0 && id == sensor->chip_id) {
		sc->sc_sensor = sensor;
		aprint_normal_dev(sc->sc_dev, "%s at I2C address %#x\n",
		    sensor->name, sc->sc_addr);
		return 0;
	}
	aprint_normal_dev(sc->sc_dev, "no %s at I2C address %#x "
	    "(error %d, ID %#06x)\n", sensor->name, sc->sc_addr, error, id);
	a133cam_sensor_off(sc);
	a133cam_release_pins(sc);
	return ENXIO;
}

/* Returns with the sensor powered. */
static int
a133cam_identify(struct a133cam_softc *sc)
{
	uint32_t front;
	int index;

	if (sc->sc_sensor != NULL) {
		a133cam_sensor_on(sc, sc->sc_sensor);
		return 0;
	}

	/* The front camera of the board comes first. */
	if (of_getprop_uint32(sc->sc_vinc, "vinc0_front_sensor_sel",
	    &front) != 0 || front >= A133CAM_NSENSOR)
		front = 0;
	if (a133cam_try_sensor(sc, front) == 0)
		return 0;
	for (index = 0; index < A133CAM_NSENSOR; index++)
		if (index != (int)front && a133cam_try_sensor(sc, index) == 0)
			return 0;

	aprint_error_dev(sc->sc_dev, "no known sensor answers\n");
	return ENXIO;
}

static int
a133cam_receiver_on(struct a133cam_softc *sc)
{
	static const enum a133cam_clock order[] = {
		CLK_MBUS_CSI, CLK_MBUS_ISP, CLK_BUS, CLK_CSI_TOP, CLK_CSI_ISP
	};
	size_t i;
	int error;

	/* The reset values of these clocks are far above their limit. */
	error = clk_set_rate(sc->sc_clk[CLK_CSI_TOP], A133CAM_VIN_RATE);
	if (error == 0)
		error = clk_set_rate(sc->sc_clk[CLK_CSI_ISP],
		    A133CAM_VIN_RATE);
	if (error != 0)
		return error;

	if (!sc->sc_iommu_clock) {
		error = clk_enable(sc->sc_clk[CLK_IOMMU]);
		if (error != 0)
			return error;
		sc->sc_iommu_clock = true;
	}
	for (i = 0; i < __arraycount(order); i++) {
		error = clk_enable(sc->sc_clk[order[i]]);
		if (error != 0) {
			while (i > 0)
				(void)clk_disable(sc->sc_clk[order[--i]]);
			return error;
		}
	}
	(void)fdtbus_reset_assert(sc->sc_rst_bus);
	(void)fdtbus_reset_assert(sc->sc_rst_isp);
	delay(10);
	(void)fdtbus_reset_deassert(sc->sc_rst_bus);
	(void)fdtbus_reset_deassert(sc->sc_rst_isp);
	delay(120);
	return 0;
}

static void
a133cam_receiver_off(struct a133cam_softc *sc)
{

	(void)fdtbus_reset_assert(sc->sc_rst_isp);
	(void)fdtbus_reset_assert(sc->sc_rst_bus);
	(void)clk_disable(sc->sc_clk[CLK_CSI_ISP]);
	(void)clk_disable(sc->sc_clk[CLK_CSI_TOP]);
	(void)clk_disable(sc->sc_clk[CLK_BUS]);
	(void)clk_disable(sc->sc_clk[CLK_MBUS_ISP]);
	(void)clk_disable(sc->sc_clk[CLK_MBUS_CSI]);
}

static void
a133cam_free_buffers(struct a133cam_softc *sc)
{
	u_int i;

	for (i = 0; i < A133CAM_NBUF; i++) {
		struct a133cam_buffer *b = &sc->sc_buf[i];

		if (b->kva == NULL)
			continue;
		bus_dmamap_unload(sc->sc_dmat, b->map);
		bus_dmamap_destroy(sc->sc_dmat, b->map);
		bus_dmamem_unmap(sc->sc_dmat, b->kva, sc->sc_buf_size);
		bus_dmamem_free(sc->sc_dmat, &b->seg, 1);
		b->kva = NULL;
	}
}

static int
a133cam_alloc_buffer(struct a133cam_softc *sc, struct a133cam_buffer *b)
{
	const size_t size = sc->sc_buf_size;
	void *kva;
	int error, nsegs;

	/*
	 * Never wait for contiguous memory.  The waiting allocator takes
	 * every free page until a run exists, and the system can stop.
	 */
	error = bus_dmamem_alloc(sc->sc_dmat, size, PAGE_SIZE, 0, &b->seg, 1,
	    &nsegs, BUS_DMA_NOWAIT);
	if (error != 0)
		return error;
	/* A cached mapping: the frame is copied out with the processor. */
	error = bus_dmamem_map(sc->sc_dmat, &b->seg, 1, size, &kva,
	    BUS_DMA_WAITOK);
	if (error != 0)
		goto free;
	error = bus_dmamap_create(sc->sc_dmat, size, 1, size, 0,
	    BUS_DMA_WAITOK, &b->map);
	if (error != 0)
		goto unmap;
	error = bus_dmamap_load(sc->sc_dmat, b->map, kva, size, NULL,
	    BUS_DMA_WAITOK);
	if (error != 0)
		goto destroy;
	b->kva = kva;
	return 0;

destroy:
	bus_dmamap_destroy(sc->sc_dmat, b->map);
unmap:
	bus_dmamem_unmap(sc->sc_dmat, kva, size);
free:
	bus_dmamem_free(sc->sc_dmat, &b->seg, 1);
	return error;
}

/* The frame that one mode of a sensor gives in memory. */
static void
a133cam_layout(const struct gcmipi_sensor *sensor, u_int modeno,
    struct a133_vin_mode *mode)
{

	mode->width = sensor->modes[modeno].width;
	mode->height = sensor->modes[modeno].height;
	mode->input = sensor->output;
	a133_vin_mode_layout(mode);
}

/*
 * Room for the largest frame of the known sensors in 4:2:2.  The size does
 * not depend on the sensor, so the buffers exist before the first open.
 *
 * A YUV frame has 4:2:0 chroma.  The vendor driver makes it with the scaler,
 * which this driver does not program, so the writer may write all chroma
 * lines of the sensor.
 */
static size_t
a133cam_buffer_size(void)
{
	static const struct gcmipi_sensor * const sensors[] = {
		&gcmipi_gc2145, &gcmipi_gc02m1,
	};
	struct a133_vin_mode mode;
	size_t i, n, size = 0;

	for (i = 0; i < __arraycount(sensors); i++)
		for (n = 0; n < sensors[i]->nmodes; n++) {
			a133cam_layout(sensors[i], n, &mode);
			size = MAX(size, mode.stride * mode.height * 2);
		}
	return round_page(size);
}

/*
 * The module takes the buffers when it loads, while memory is not yet
 * fragmented, and keeps them until it goes.
 */
static int
a133cam_alloc_buffers(struct a133cam_softc *sc)
{
	u_int i;
	int error;

	if (sc->sc_buf[0].kva != NULL)
		return 0;
	sc->sc_buf_size = a133cam_buffer_size();
	for (i = 0; i < A133CAM_NBUF; i++) {
		error = a133cam_alloc_buffer(sc, &sc->sc_buf[i]);
		if (error != 0) {
			a133cam_free_buffers(sc);
			return error;
		}
	}
	return 0;
}

static void
a133cam_power_off(struct a133cam_softc *sc)
{

	if (!sc->sc_powered)
		return;
	a133cam_sensor_off(sc);
	a133cam_receiver_off(sc);
	sc->sc_powered = false;
}

static int
a133cam_power_on(struct a133cam_softc *sc)
{
	int error;

	error = a133cam_receiver_on(sc);
	if (error != 0)
		return error;
	error = a133cam_identify(sc);
	if (error != 0) {
		a133cam_receiver_off(sc);
		return error;
	}
	sc->sc_powered = true;

	a133cam_layout(sc->sc_sensor, sc->sc_modeno, &sc->sc_mode);
	error = a133cam_alloc_buffers(sc);
	if (error != 0)
		a133cam_power_off(sc);
	return error;
}

static int
a133cam_intr(void *arg)
{
	struct a133cam_softc *sc = arg;
	uint32_t events;

	mutex_spin_enter(&sc->sc_intr_lock);
	if (!sc->sc_streaming ||
	    (events = a133_vin_events(&sc->sc_vin)) == 0) {
		mutex_spin_exit(&sc->sc_intr_lock);
		return 0;
	}
	if ((events & (A133_VIN_OVERFLOW | A133_VIN_LOST)) != 0) {
		sc->sc_bad = true;
		sc->sc_errors++;
	}
	/*
	 * A frame starts.  The writer takes the programmed address for it and
	 * the frame before it is complete.  Give the address of the next one.
	 */
	if ((events & A133_VIN_VSYNC) != 0) {
		if (sc->sc_vsyncs++ != 0 && !sc->sc_bad &&
		    !sc->sc_work_pending) {
			sc->sc_done = sc->sc_active;
			sc->sc_work_pending = true;
			workqueue_enqueue(sc->sc_wq, &sc->sc_work, NULL);
		}
		sc->sc_bad = false;
		sc->sc_active = sc->sc_next;
		sc->sc_next = (sc->sc_next + 1) % A133CAM_NBUF;
		a133_vin_set_buffer(&sc->sc_vin, &sc->sc_mode,
		    sc->sc_buf[sc->sc_next].map->dm_segs[0].ds_addr);
	}
	mutex_spin_exit(&sc->sc_intr_lock);
	return 1;
}

static void
a133cam_work(struct work *wk, void *arg)
{
	struct a133cam_softc *sc = arg;
	struct video_payload payload;
	struct a133cam_buffer *b;
	bool streaming;
	u_int frameno;

	mutex_spin_enter(&sc->sc_intr_lock);
	streaming = sc->sc_streaming;
	b = &sc->sc_buf[sc->sc_done];
	sc->sc_work_pending = false;
	/*
	 * video(4) ends a frame at end_of_frame and then expects the other
	 * frame number.  The same number again adds an empty frame.
	 */
	frameno = sc->sc_frames & 1;
	sc->sc_frames++;
	mutex_spin_exit(&sc->sc_intr_lock);
	if (!streaming)
		return;

	bus_dmamap_sync(sc->sc_dmat, b->map, 0, sc->sc_mode.size,
	    BUS_DMASYNC_POSTREAD);
	payload.data = b->kva;
	payload.size = sc->sc_mode.size;
	payload.frameno = frameno;
	payload.end_of_frame = true;
	video_submit_payload(sc->sc_video, &payload);
	bus_dmamap_sync(sc->sc_dmat, b->map, 0, sc->sc_mode.size,
	    BUS_DMASYNC_PREREAD);
}

/* Report what the writer did behind the frame.  It is stopped. */
static void
a133cam_check_guard(struct a133cam_softc *sc)
{
	size_t off, past = 0;
	u_int i;

	for (i = 0; i < A133CAM_NBUF; i++) {
		struct a133cam_buffer *b = &sc->sc_buf[i];
		const uint8_t *p = b->kva;

		bus_dmamap_sync(sc->sc_dmat, b->map, 0, sc->sc_buf_size,
		    BUS_DMASYNC_POSTREAD);
		for (off = sc->sc_buf_size; off > sc->sc_mode.size; off--)
			if (p[off - 1] != A133CAM_GUARD)
				break;
		past = MAX(past, off - sc->sc_mode.size);
	}
	if (past != 0)
		aprint_error_dev(sc->sc_dev,
		    "the writer went %zu bytes past the frame\n", past);
	else if (!sc->sc_guard_seen && sc->sc_frames != 0) {
		sc->sc_guard_seen = true;
		aprint_normal_dev(sc->sc_dev,
		    "the writer stayed inside the frame\n");
	}
}

/* What the automatic exposure chose, for the log. */
static void
a133cam_report_exposure(struct a133cam_softc *sc)
{
	struct gcmipi_state state;

	if (!sc->sc_sensor->has_controls || gcmipi_get_state(sc->sc_i2c,
	    sc->sc_addr, sc->sc_sensor, &state) != 0)
		return;
	aprint_verbose_dev(sc->sc_dev,
	    "exposure %d lines, gain %d/%d/%d, luminance %d\n",
	    state.exposure, state.gain, state.pregain, state.postgain,
	    state.luminance);
}

static int
a133cam_stop_transfer(void *arg)
{
	struct a133cam_softc *sc = arg;

	mutex_enter(&sc->sc_lock);
	if (sc->sc_streaming) {
		if (sc->sc_frames == 0)
			a133_vin_report(&sc->sc_vin, sc->sc_dev);
		/*
		 * The line is level triggered and the handler acknowledges
		 * only while streaming.  Mask it in the same step.
		 */
		mutex_spin_enter(&sc->sc_intr_lock);
		a133_vin_quiet(&sc->sc_vin);
		sc->sc_streaming = false;
		mutex_spin_exit(&sc->sc_intr_lock);
		workqueue_wait(sc->sc_wq, &sc->sc_work);
		a133cam_report_exposure(sc);
		(void)gcmipi_set_stream(sc->sc_i2c, sc->sc_addr,
		    sc->sc_sensor, false);
		a133_vin_stop(&sc->sc_vin);
		a133_vin_disable(&sc->sc_vin);
		a133cam_check_guard(sc);
		aprint_verbose_dev(sc->sc_dev,
		    "%u frame starts, %u frames, %u overflows\n",
		    sc->sc_vsyncs, sc->sc_frames, sc->sc_errors);
	}
	mutex_exit(&sc->sc_lock);
	return 0;
}

static int
a133cam_start_transfer(void *arg)
{
	struct a133cam_softc *sc = arg;
	u_int i;
	int error;

	mutex_enter(&sc->sc_lock);
	if (!sc->sc_powered) {
		error = ENXIO;
		goto out;
	}
	if (sc->sc_streaming) {
		error = EBUSY;
		goto out;
	}
	error = gcmipi_configure(sc->sc_i2c, sc->sc_addr, sc->sc_sensor,
	    &sc->sc_sensor->modes[sc->sc_modeno]);
	if (error == 0 && sc->sc_sensor->has_controls)
		error = gcmipi_set_controls(sc->sc_i2c, sc->sc_addr,
		    sc->sc_sensor, &sc->sc_sensor->modes[sc->sc_modeno],
		    &sc->sc_ctl);
	if (error == ENOTSUP) {
		aprint_error_dev(sc->sc_dev, "no mode table for %s\n",
		    sc->sc_sensor->name);
#ifdef A133CAM_DEBUG
		error = 0;	/* hw.a133cam.regs can program it */
#endif
	}
	if (error != 0) {
		aprint_error_dev(sc->sc_dev, "%s: cannot set the mode "
		    "(error %d)\n", sc->sc_sensor->name, error);
		goto out;
	}

	for (i = 0; i < A133CAM_NBUF; i++) {
		memset((uint8_t *)sc->sc_buf[i].kva + sc->sc_mode.size,
		    A133CAM_GUARD, sc->sc_buf_size - sc->sc_mode.size);
		bus_dmamap_sync(sc->sc_dmat, sc->sc_buf[i].map, 0,
		    sc->sc_buf_size,
		    BUS_DMASYNC_PREREAD | BUS_DMASYNC_PREWRITE);
	}
	a133_vin_enable(&sc->sc_vin);
	mutex_spin_enter(&sc->sc_intr_lock);
	sc->sc_streaming = true;
	sc->sc_bad = false;
	sc->sc_active = sc->sc_next = 0;
	sc->sc_vsyncs = sc->sc_frames = sc->sc_errors = 0;
	a133_vin_start(&sc->sc_vin, &sc->sc_mode,
	    sc->sc_buf[0].map->dm_segs[0].ds_addr);
#ifdef A133CAM_DEBUG
	for (i = 0; i < sc->sc_noverride; i++)
		bus_space_write_4(sc->sc_vin.bst,
		    sc->sc_vin.bsh[sc->sc_override[i].region],
		    sc->sc_override[i].offset, sc->sc_override[i].value);
#endif
	mutex_spin_exit(&sc->sc_intr_lock);

	error = gcmipi_set_stream(sc->sc_i2c, sc->sc_addr, sc->sc_sensor,
	    true);
out:
	mutex_exit(&sc->sc_lock);
	if (error != 0 && error != EBUSY)
		(void)a133cam_stop_transfer(sc);
	return error;
}

static int
a133cam_open(void *arg, int flags)
{
	struct a133cam_softc *sc = arg;
	int error = 0;

	mutex_enter(&sc->sc_lock);
#ifdef A133CAM_DEBUG
	if (sc->sc_probe >= 0)
		error = EBUSY;
	else
#endif
	if (!sc->sc_powered)
		error = a133cam_power_on(sc);
#ifdef A133CAM_DEBUG
	if (error == 0)
		sc->sc_open = true;
#endif
	mutex_exit(&sc->sc_lock);
	return error;
}

static void
a133cam_close(void *arg)
{
	struct a133cam_softc *sc = arg;

	(void)a133cam_stop_transfer(sc);
	mutex_enter(&sc->sc_lock);
#ifdef A133CAM_DEBUG
	sc->sc_open = false;
	if (!sc->sc_hold)
#endif
	a133cam_power_off(sc);
	mutex_exit(&sc->sc_lock);
}

static const char *
a133cam_devname(void *arg)
{
	struct a133cam_softc *sc = arg;

	return sc->sc_sensor != NULL ? sc->sc_sensor->name : "A133 camera";
}

static const char *
a133cam_businfo(void *arg)
{

	return "fdt";
}

static void
a133cam_describe(const struct a133_vin_mode *mode, struct video_format *format)
{

	memset(format, 0, sizeof(*format));
	format->pixel_format = mode->input == GCMIPI_YUYV ?
	    VIDEO_FORMAT_NV12 : VIDEO_FORMAT_SBGGR8;
	format->width = mode->width;
	format->height = mode->height;
	format->stride = mode->stride;
	format->sample_size = mode->size;
	format->aspect_x = format->aspect_y = 1;
}

static int
a133cam_get_format(void *arg, struct video_format *format)
{
	struct a133cam_softc *sc = arg;

	if (sc->sc_sensor == NULL)
		return ENXIO;
	a133cam_describe(&sc->sc_mode, format);
	return 0;
}

static int
a133cam_enum_format(void *arg, uint32_t index, struct video_format *format)
{

	if (index != 0)
		return EINVAL;
	return a133cam_get_format(arg, format);
}

/* The smallest mode that covers the size, or else the largest one. */
static u_int
a133cam_find_mode(const struct gcmipi_sensor *sensor, uint32_t width,
    uint32_t height)
{
	const struct gcmipi_mode *m, *best = &sensor->modes[0];
	bool covers, best_covers, better;
	size_t i;

	best_covers = best->width >= width && best->height >= height;
	for (i = 1; i < sensor->nmodes; i++) {
		m = &sensor->modes[i];
		covers = m->width >= width && m->height >= height;
		if (covers != best_covers)
			better = covers;
		else if (covers)
			better = m->width * m->height <
			    best->width * best->height;
		else
			better = m->width * m->height >
			    best->width * best->height;
		if (better) {
			best = m;
			best_covers = covers;
		}
	}
	return best - sensor->modes;
}

static int
a133cam_try_format(void *arg, struct video_format *format)
{
	struct a133cam_softc *sc = arg;
	struct a133_vin_mode mode;

	if (sc->sc_sensor == NULL)
		return ENXIO;
	a133cam_layout(sc->sc_sensor, a133cam_find_mode(sc->sc_sensor,
	    format->width, format->height), &mode);
	a133cam_describe(&mode, format);
	return 0;
}

static int
a133cam_set_format(void *arg, struct video_format *format)
{
	struct a133cam_softc *sc = arg;
	u_int modeno;
	int error = 0;

	if (sc->sc_sensor == NULL)
		return ENXIO;
	mutex_enter(&sc->sc_lock);
	modeno = a133cam_find_mode(sc->sc_sensor, format->width,
	    format->height);
	if (modeno != sc->sc_modeno && sc->sc_streaming)
		error = EBUSY;
	else {
		sc->sc_modeno = modeno;
		a133cam_layout(sc->sc_sensor, modeno, &sc->sc_mode);
		a133cam_describe(&sc->sc_mode, format);
	}
	mutex_exit(&sc->sc_lock);
	return error;
}

static const struct a133cam_control {
	enum video_control_id	id;
	enum video_control_type	type;
	const char		*name;
	int			min, max;
	size_t			member;	/* of struct gcmipi_controls */
} a133cam_controls[] = {
#define A133CAM_CTL(id, type, name, min, max, member) \
	{ id, type, name, min, max, offsetof(struct gcmipi_controls, member) }
	A133CAM_CTL(VIDEO_CONTROL_GAIN_AUTO, VIDEO_CONTROL_TYPE_BOOL,
	    "Auto exposure", 0, 1, autoexposure),
	A133CAM_CTL(VIDEO_CONTROL_EXPOSURE_TIME_ABSOLUTE,
	    VIDEO_CONTROL_TYPE_INT, "Exposure, lines", 1, 0x1fff, exposure),
	A133CAM_CTL(VIDEO_CONTROL_GAIN, VIDEO_CONTROL_TYPE_INT,
	    "Gain", 1, 255, gain),
	A133CAM_CTL(VIDEO_CONTROL_BRIGHTNESS, VIDEO_CONTROL_TYPE_INT,
	    "Auto exposure target", 16, 240, target),
	A133CAM_CTL(VIDEO_CONTROL_BACKLIGHT_COMPENSATION,
	    VIDEO_CONTROL_TYPE_BOOL, "Backlight compensation", 0, 1,
	    backlight),
#undef A133CAM_CTL
};

static int *
a133cam_member(struct gcmipi_controls *ctl, const struct a133cam_control *c)
{

	return (int *)((char *)ctl + c->member);
}

static const struct a133cam_control *
a133cam_find_control(const struct a133cam_softc *sc, uint16_t id)
{
	size_t i;

	if (sc->sc_sensor == NULL || !sc->sc_sensor->has_controls)
		return NULL;
	for (i = 0; i < __arraycount(a133cam_controls); i++)
		if (a133cam_controls[i].id == id)
			return &a133cam_controls[i];
	return NULL;
}

static int
a133cam_get_control_desc_group(void *arg,
    struct video_control_desc_group *group)
{
	struct a133cam_softc *sc = arg;
	const struct a133cam_control *c;
	struct video_control_desc *desc = group->desc;
	struct gcmipi_controls def;

	c = a133cam_find_control(sc, group->group_id);
	if (c == NULL || group->length != 1)
		return EINVAL;
	gcmipi_default_controls(&sc->sc_sensor->modes[sc->sc_modeno], &def);
	desc->group_id = desc->control_id = c->id;
	strlcpy((char *)desc->name, c->name, sizeof(desc->name));
	desc->flags = VIDEO_CONTROL_FLAG_READ | VIDEO_CONTROL_FLAG_WRITE;
	desc->type = c->type;
	desc->min = c->min;
	desc->max = c->max;
	desc->step = 1;
	desc->def = *a133cam_member(&def, c);
	return 0;
}

/*
 * While the sensor runs, the exposure and the gain are what it uses now, so
 * a program can read what the automatic exposure chose.
 */
static int
a133cam_get_control_group(void *arg, struct video_control_group *group)
{
	struct a133cam_softc *sc = arg;
	const struct a133cam_control *c;
	struct gcmipi_controls now;
	struct gcmipi_state state;
	int error = 0;

	c = a133cam_find_control(sc, group->group_id);
	if (c == NULL || group->length != 1)
		return EINVAL;
	mutex_enter(&sc->sc_lock);
	gcmipi_default_controls(&sc->sc_sensor->modes[sc->sc_modeno], &now);
	if (*a133cam_member(&sc->sc_ctl, c) != GCMIPI_UNSET)
		*a133cam_member(&now, c) = *a133cam_member(&sc->sc_ctl, c);
	if (sc->sc_streaming && (c->id == VIDEO_CONTROL_GAIN ||
	    c->id == VIDEO_CONTROL_EXPOSURE_TIME_ABSOLUTE)) {
		error = gcmipi_get_state(sc->sc_i2c, sc->sc_addr,
		    sc->sc_sensor, &state);
		if (error == 0) {
			now.exposure = state.exposure;
			now.gain = state.gain;
		}
	}
	group->control[0].value = *a133cam_member(&now, c);
	mutex_exit(&sc->sc_lock);
	return error;
}

static int
a133cam_set_control_group(void *arg, const struct video_control_group *group)
{
	struct a133cam_softc *sc = arg;
	const struct a133cam_control *c;
	int value, error = 0;

	c = a133cam_find_control(sc, group->group_id);
	if (c == NULL || group->length != 1)
		return EINVAL;
	value = group->control[0].value;
	if (value < c->min || value > c->max)
		return ERANGE;
	mutex_enter(&sc->sc_lock);
	*a133cam_member(&sc->sc_ctl, c) = value;
	if (sc->sc_streaming)
		error = gcmipi_set_controls(sc->sc_i2c, sc->sc_addr,
		    sc->sc_sensor, &sc->sc_sensor->modes[sc->sc_modeno],
		    &sc->sc_ctl);
	mutex_exit(&sc->sc_lock);
	return error;
}

static const struct video_hw_if a133cam_hw_if = {
	.open = a133cam_open,
	.close = a133cam_close,
	.get_devname = a133cam_devname,
	.get_businfo = a133cam_businfo,
	.enum_format = a133cam_enum_format,
	.get_format = a133cam_get_format,
	.set_format = a133cam_set_format,
	.try_format = a133cam_try_format,
	.start_transfer = a133cam_start_transfer,
	.stop_transfer = a133cam_stop_transfer,
	.get_control_desc_group = a133cam_get_control_desc_group,
	.get_control_group = a133cam_get_control_group,
	.set_control_group = a133cam_set_control_group,
};

#ifdef A133CAM_DEBUG
/*
 * Bring-up interface under hw.a133cam, for a build with A133CAM_DEBUG.
 * A reboot is the only way to replace a module at securelevel 1, so sensor
 * and receiver registers can be tried without a new module.
 *
 * probe	power candidate N and keep it on, -1 powers it off
 * hold		keep the camera powered after the last close
 * regs		sensor registers: "RRVV" writes, "RR?" reads
 * vin		receiver registers while streaming: "r:off:val" or "r:off?"
 * override	"r:off:val" list, written at each stream start
 * result	answer of the last read
 *
 * Only the superuser can read or write these nodes.  They reach the sensor
 * and the video input, never the power supplies or the IOMMU.
 */
#define A133CAM_TEXT	8192

static void
a133cam_probe_off(struct a133cam_softc *sc)
{

	if (sc->sc_probe < 0)
		return;
	a133cam_sensor_off(sc);
	a133cam_release_pins(sc);
	a133cam_receiver_off(sc);
	sc->sc_probe = -1;
}

static int
a133cam_probe(struct a133cam_softc *sc, int index)
{
	const struct gcmipi_sensor *sensor;
	int error;

	a133cam_probe_off(sc);
	if (index < 0)
		return 0;
	/* The pins of an identified sensor are already taken. */
	if (sc->sc_powered || sc->sc_sensor != NULL)
		return EBUSY;
	if (index >= A133CAM_NSENSOR)
		return EINVAL;
	error = a133cam_receiver_on(sc);
	if (error != 0)
		return error;
	error = a133cam_acquire_sensor(sc, index, &sensor);
	if (error != 0) {
		a133cam_receiver_off(sc);
		return error;
	}
	a133cam_sensor_on(sc, sensor);
	sc->sc_probe = index;
	return 0;
}

static void
a133cam_result(struct a133cam_softc *sc, u_int where, uint32_t value)
{
	size_t len = strlen(sc->sc_result);

	snprintf(sc->sc_result + len, sizeof(sc->sc_result) - len,
	    "%x=%x ", where, value);
}

static int
a133cam_sensor_regs(struct a133cam_softc *sc, const char *p)
{
	uint8_t cmd[2], value;
	char *end;
	u_long v;
	int error = 0;

	if (!sc->sc_powered && sc->sc_probe < 0)
		return ENXIO;
	error = iic_acquire_bus(sc->sc_i2c, 0);
	if (error != 0)
		return error;
	sc->sc_result[0] = '\0';
	while (error == 0) {
		while (*p == ' ')
			p++;
		if (*p == '\0')
			break;
		v = strtoul(p, &end, 16);
		if (*end == '?' && end - p == 2) {
			cmd[0] = v;
			error = iic_exec(sc->sc_i2c, I2C_OP_READ_WITH_STOP,
			    sc->sc_addr, cmd, 1, &value, 1, 0);
			if (error == 0)
				a133cam_result(sc, cmd[0], value);
			end++;
		} else if (end - p == 4) {
			cmd[0] = v >> 8;
			cmd[1] = v;
			error = iic_exec(sc->sc_i2c, I2C_OP_WRITE_WITH_STOP,
			    sc->sc_addr, &cmd[0], 1, &cmd[1], 1, 0);
		} else
			error = EINVAL;
		p = end;
	}
	iic_release_bus(sc->sc_i2c, 0);
	return error;
}

/* "r:off:val" stores or writes a value, "r:off?" reads one. */
static int
a133cam_vin_regs(struct a133cam_softc *sc, const char *p, bool override)
{
	u_long region, offset, value;
	char *end;

	if (override)
		sc->sc_noverride = 0;
	else if (!sc->sc_streaming)
		return ENXIO;	/* a gated block can hang the bus */
	else
		sc->sc_result[0] = '\0';
	for (;;) {
		while (*p == ' ')
			p++;
		if (*p == '\0')
			return 0;
		region = strtoul(p, &end, 16);
		/* The IOMMU is shared with the display: not from here. */
		if (*end != ':' || region >= A133_VIN_IOMMU)
			return EINVAL;
		offset = strtoul(end + 1, &end, 16);
		if ((offset & 3) != 0 || offset >= sc->sc_reg_size[region])
			return EINVAL;
		if (*end == '?' && !override) {
			a133cam_result(sc, offset, bus_space_read_4(
			    sc->sc_vin.bst, sc->sc_vin.bsh[region], offset));
			p = end + 1;
			continue;
		}
		if (*end != ':')
			return EINVAL;
		value = strtoul(end + 1, &end, 16);
		if (!override)
			bus_space_write_4(sc->sc_vin.bst,
			    sc->sc_vin.bsh[region], offset, value);
		else if (sc->sc_noverride < __arraycount(sc->sc_override)) {
			sc->sc_override[sc->sc_noverride].region = region;
			sc->sc_override[sc->sc_noverride].offset = offset;
			sc->sc_override[sc->sc_noverride].value = value;
			sc->sc_noverride++;
		} else
			return E2BIG;
		p = end;
	}
}

static int
a133cam_sysctl_int(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct a133cam_softc *sc = node.sysctl_data;
	const bool hold = strcmp(node.sysctl_name, "hold") == 0;
	int value, error;

	value = hold ? sc->sc_hold : sc->sc_probe;
	node.sysctl_data = &value;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error != 0 || newp == NULL)
		return error;

	mutex_enter(&sc->sc_lock);
	if (hold) {
		sc->sc_hold = value != 0;
		if (!sc->sc_hold && !sc->sc_open)
			a133cam_power_off(sc);
	} else
		error = a133cam_probe(sc, value);
	mutex_exit(&sc->sc_lock);
	return error;
}

static int
a133cam_sysctl_text(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct a133cam_softc *sc = node.sysctl_data;
	char *text;
	int error;

	text = kmem_zalloc(A133CAM_TEXT, KM_SLEEP);
	node.sysctl_data = text;
	node.sysctl_size = A133CAM_TEXT;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error == 0 && newp != NULL) {
		mutex_enter(&sc->sc_lock);
		if (strcmp(node.sysctl_name, "regs") == 0)
			error = a133cam_sensor_regs(sc, text);
		else
			error = a133cam_vin_regs(sc, text,
			    strcmp(node.sysctl_name, "override") == 0);
		mutex_exit(&sc->sc_lock);
	}
	kmem_free(text, A133CAM_TEXT);
	return error;
}

static void
a133cam_sysctl_setup(struct a133cam_softc *sc)
{
	static const char * const numbers[] = { "probe", "hold" };
	static const char * const texts[] = { "regs", "vin", "override" };
	const struct sysctlnode *root;
	size_t i;

	sc->sc_probe = -1;
	if (sysctl_createv(&sc->sc_log, 0, NULL, &root, CTLFLAG_PRIVATE,
	    CTLTYPE_NODE,
	    "a133cam", SYSCTL_DESCR("A133 camera bring-up"), NULL, 0, NULL, 0,
	    CTL_HW, CTL_CREATE, CTL_EOL) != 0)
		return;
	for (i = 0; i < __arraycount(numbers); i++)
		(void)sysctl_createv(&sc->sc_log, 0, &root, NULL,
		    CTLFLAG_READWRITE | CTLFLAG_PRIVATE, CTLTYPE_INT,
		    numbers[i], NULL,
		    a133cam_sysctl_int, 0, (void *)sc, 0,
		    CTL_CREATE, CTL_EOL);
	for (i = 0; i < __arraycount(texts); i++)
		(void)sysctl_createv(&sc->sc_log, 0, &root, NULL,
		    CTLFLAG_READWRITE | CTLFLAG_PRIVATE, CTLTYPE_STRING,
		    texts[i], NULL,
		    a133cam_sysctl_text, 0, (void *)sc, A133CAM_TEXT,
		    CTL_CREATE, CTL_EOL);
	(void)sysctl_createv(&sc->sc_log, 0, &root, NULL, CTLFLAG_PRIVATE,
	    CTLTYPE_STRING, "result", NULL, NULL, 0, sc->sc_result, sizeof(sc->sc_result),
	    CTL_CREATE, CTL_EOL);
}
#endif /* A133CAM_DEBUG */

static int
a133cam_find_child(int node, const char *compat, uint32_t id)
{
	const char *s;
	uint32_t value;
	int child;

	for (child = OF_child(node); child != 0; child = OF_peer(child)) {
		s = fdtbus_get_string(child, "compatible");
		if (s != NULL && strcmp(s, compat) == 0 &&
		    of_getprop_uint32(child, "device_id", &value) == 0 &&
		    value == id)
			return child;
	}
	return 0;
}

/* The camera node, if this kernel prepared it for us. */
static int
a133cam_find_node(void)
{
	const char *s;
	int soc, child;

	soc = OF_finddevice("/soc@03000000");
	if (soc == -1)
		return 0;
	for (child = OF_child(soc); child != 0; child = OF_peer(child)) {
		s = fdtbus_get_string(child, "compatible");
		if (s != NULL && strcmp(s, "allwinner,sunxi-vin-media") == 0 &&
		    of_hasprop(child, "ember,i2c-bus"))
			return child;
	}
	return 0;
}

static int
a133cam_map(struct a133cam_softc *sc, enum a133_vin_region region, int node,
    u_int index)
{
	bus_addr_t addr;
	bus_size_t size;

	if (node <= 0 || fdtbus_get_reg(node, index, &addr, &size) != 0 ||
	    bus_space_map(sc->sc_vin.bst, addr, size, 0,
	    &sc->sc_vin.bsh[region]) != 0)
		return ENXIO;
	sc->sc_reg_size[region] = size;
	return 0;
}

static void
a133cam_release(struct a133cam_softc *sc)
{
	int i;

	if (sc->sc_ih != NULL)
		fdtbus_intr_disestablish(sc->sc_vinc, sc->sc_ih);
	if (sc->sc_wq != NULL)
		workqueue_destroy(sc->sc_wq);
	a133cam_free_buffers(sc);
	a133cam_release_pins(sc);
	if (sc->sc_rst_bus != NULL)
		fdtbus_reset_put(sc->sc_rst_bus);
	if (sc->sc_rst_isp != NULL)
		fdtbus_reset_put(sc->sc_rst_isp);
	for (i = 0; i < CLK_COUNT; i++)
		if (sc->sc_clk[i] != NULL)
			clk_put(sc->sc_clk[i]);
	for (i = 0; i < A133_VIN_NREGION; i++)
		if (sc->sc_reg_size[i] != 0)
			bus_space_unmap(sc->sc_vin.bst, sc->sc_vin.bsh[i],
			    sc->sc_reg_size[i]);
	mutex_destroy(&sc->sc_intr_lock);
	mutex_destroy(&sc->sc_lock);
}

static bool	a133cam_suspend(device_t, const pmf_qual_t *);

static void
a133cam_attach(device_t parent, device_t self, void *aux)
{
	struct a133cam_softc *sc = device_private(self);
	int csi, mipi, iommu, i;

	sc->sc_dev = self;
#ifdef A133CAM_DEBUG
	sc->sc_probe = -1;	/* detach also follows a failed attach */
#endif
	sc->sc_node = a133cam_find_node();
	sc->sc_ctl = (struct gcmipi_controls){ GCMIPI_UNSET, GCMIPI_UNSET,
	    GCMIPI_UNSET, GCMIPI_UNSET, GCMIPI_UNSET };
	sc->sc_dmat = &arm_generic_dma_tag;
	sc->sc_vin.bst = &arm_generic_bs_tag;
	mutex_init(&sc->sc_lock, MUTEX_DEFAULT, IPL_NONE);
	mutex_init(&sc->sc_intr_lock, MUTEX_DEFAULT, IPL_VM);
	aprint_naive("\n");
	aprint_normal(": Allwinner A133 camera input\n");

	csi = a133cam_find_child(sc->sc_node, "allwinner,sunxi-csi", 0);
	mipi = a133cam_find_child(sc->sc_node, "allwinner,sunxi-mipi", 0);
	sc->sc_vinc = a133cam_find_child(sc->sc_node,
	    "allwinner,sunxi-vin-core", 0);
	iommu = sc->sc_vinc == 0 ? -1 :
	    fdtbus_get_phandle(sc->sc_vinc, "iommus");
	if (a133cam_map(sc, A133_VIN_TOP, sc->sc_node, 0) != 0 ||
	    a133cam_map(sc, A133_VIN_CCU, sc->sc_node, 1) != 0 ||
	    a133cam_map(sc, A133_VIN_MIPI, sc->sc_node, 2) != 0 ||
	    a133cam_map(sc, A133_VIN_PARSER, csi, 0) != 0 ||
	    a133cam_map(sc, A133_VIN_DPHY, mipi, 0) != 0 ||
	    a133cam_map(sc, A133_VIN_PORT, mipi, 1) != 0 ||
	    a133cam_map(sc, A133_VIN_DMA, sc->sc_vinc, 0) != 0 ||
	    a133cam_map(sc, A133_VIN_IOMMU, iommu, 0) != 0) {
		aprint_error_dev(self, "cannot map registers\n");
		return;
	}

	for (i = 0; i < CLK_COUNT; i++) {
		sc->sc_clk[i] = fdtbus_clock_get(sc->sc_node,
		    a133cam_clock_names[i]);
		if (sc->sc_clk[i] == NULL) {
			aprint_error_dev(self, "no clock %s\n",
			    a133cam_clock_names[i]);
			return;
		}
	}
	sc->sc_rst_bus = fdtbus_reset_get(sc->sc_node, "bus");
	sc->sc_rst_isp = fdtbus_reset_get(sc->sc_node, "isp");
	sc->sc_i2c = fdtbus_i2c_acquire(sc->sc_node, "ember,i2c-bus");
	if (sc->sc_rst_bus == NULL || sc->sc_rst_isp == NULL ||
	    sc->sc_i2c == NULL) {
		aprint_error_dev(self, "no resets or I2C bus\n");
		return;
	}

	if (workqueue_create(&sc->sc_wq, device_xname(self), a133cam_work, sc,
	    PRI_NONE, IPL_VM, WQ_MPSAFE) != 0) {
		sc->sc_wq = NULL;
		aprint_error_dev(self, "cannot create the workqueue\n");
		return;
	}
	sc->sc_ih = fdtbus_intr_establish_xname(sc->sc_vinc, 0, IPL_VM,
	    FDT_INTR_MPSAFE, a133cam_intr, sc, device_xname(self));
	if (sc->sc_ih == NULL) {
		aprint_error_dev(self, "cannot establish the interrupt\n");
		return;
	}

	if (a133cam_alloc_buffers(sc) != 0)
		aprint_error_dev(self, "no contiguous memory for frames; "
		    "open tries again\n");

	if (!pmf_device_register(self, a133cam_suspend, NULL))
		aprint_error_dev(self, "couldn't establish power handler\n");
	sc->sc_video = video_attach_mi(&a133cam_hw_if, self, sc);
#ifdef A133CAM_DEBUG
	a133cam_sysctl_setup(sc);
#endif
}

/* There is no resume of a stream: an open camera refuses the suspend. */
static bool
a133cam_suspend(device_t self, const pmf_qual_t *qual)
{
	struct a133cam_softc *sc = device_private(self);

	return !sc->sc_powered;
}

static int
a133cam_detach(device_t self, int flags)
{
	struct a133cam_softc *sc = device_private(self);
	int error;

	if (sc->sc_powered && (flags & DETACH_FORCE) == 0)
		return EBUSY;
	error = config_detach_children(self, flags);
	if (error != 0)
		return error;
#ifdef A133CAM_DEBUG
	if (sc->sc_log != NULL)
		sysctl_teardown(&sc->sc_log);
#endif
	/* An open can race with the check above: power off in any case. */
	mutex_enter(&sc->sc_lock);
#ifdef A133CAM_DEBUG
	a133cam_probe_off(sc);
#endif
	a133cam_power_off(sc);
	mutex_exit(&sc->sc_lock);
	pmf_device_deregister(self);
	a133cam_release(sc);
	return 0;
}

/*
 * The device attaches at the root when the module loads.  config(5) has no
 * way to describe such a module, so the tables are here.
 */
static const struct cfiattrdata a133cam_videobus = { "videobus", 0, {
	{ NULL, NULL, 0 } } };
static const struct cfiattrdata * const a133cam_attrs[] = {
	&a133cam_videobus, NULL
};

CFDRIVER_DECL(a133cam, DV_DULL, a133cam_attrs);
CFATTACH_DECL_NEW(a133cam, sizeof(struct a133cam_softc),
    NULL, a133cam_attach, a133cam_detach, NULL);

static cfdata_t a133cam_cfdata;
static device_t a133cam_device;

static int
a133cam_module_init(void)
{
	int error;

	if (a133cam_find_node() == 0)
		return ENXIO;
	error = config_cfdriver_attach(&a133cam_cd);
	if (error != 0)
		return error;
	error = config_cfattach_attach(a133cam_cd.cd_name, &a133cam_ca);
	if (error != 0)
		goto driver;

	a133cam_cfdata = kmem_zalloc(sizeof(*a133cam_cfdata), KM_SLEEP);
	a133cam_cfdata->cf_name = a133cam_cd.cd_name;
	a133cam_cfdata->cf_atname = a133cam_ca.ca_name;
	a133cam_cfdata->cf_fstate = FSTATE_NOTFOUND;
	a133cam_device = config_attach_pseudo(a133cam_cfdata);
	if (a133cam_device != NULL)
		return 0;

	error = ENXIO;
	kmem_free(a133cam_cfdata, sizeof(*a133cam_cfdata));
	(void)config_cfattach_detach(a133cam_cd.cd_name, &a133cam_ca);
driver:
	(void)config_cfdriver_detach(&a133cam_cd);
	return error;
}

static int
a133cam_module_fini(void)
{
	int error;

	error = config_detach(a133cam_device, 0);
	if (error != 0)
		return error;
	kmem_free(a133cam_cfdata, sizeof(*a133cam_cfdata));
	(void)config_cfattach_detach(a133cam_cd.cd_name, &a133cam_ca);
	(void)config_cfdriver_detach(&a133cam_cd);
	return 0;
}

MODULE(MODULE_CLASS_DRIVER, sun50i_a133_camera, "iic");

static int
sun50i_a133_camera_modcmd(modcmd_t cmd, void *arg)
{

	switch (cmd) {
	case MODULE_CMD_INIT:
		return a133cam_module_init();
	case MODULE_CMD_FINI:
		return a133cam_module_fini();
	default:
		return ENOTTY;
	}
}
