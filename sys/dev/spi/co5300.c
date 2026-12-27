/*
 * Copyright (c) 2026 EmberBSD contributors.
 * SPDX-FileCopyrightText: 2023 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 *
 * CO5300 QSPI command and colour opcodes follow Espressif esp-iot-solution
 * commit 8eee17c20da66048faa20c683ffeb80bfa85d723,
 * components/display/lcd/esp_lcd_co5300/esp_lcd_co5300_spi.c.
 * Panel-specific setup is supplied by the device tree.
 */
#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$EmberBSD$");

#ifdef _KERNEL_OPT
#include "opt_co5300.h"
#endif

#include <sys/param.h>
#include <sys/atomic.h>
#include <sys/systm.h>
#include <sys/device.h>
#include <sys/errno.h>
#include <sys/fcntl.h>
#include <sys/kmem.h>
#include <sys/kernel.h>
#include <sys/kthread.h>
#include <sys/mutex.h>
#include <sys/mman.h>
#include <sys/condvar.h>
#include <sys/proc.h>
#include <sys/intr.h>
#include <sys/bus.h>
#include <sys/sysctl.h>
#include <uvm/uvm_extern.h>
#include <uvm/uvm_page.h>
#include <dev/fdt/fdtvar.h>
#include <dev/spi/spivar.h>
#include <dev/wscons/wscompositorvar.h>
#include <dev/wscons/wsconsio.h>
#include <dev/wsfb/genfbvar.h>

#define CO5300_MAX_WIDTH 480
#define CO5300_MAX_HEIGHT 480
#define CO5300_RATE 20
#define CO5300_ACTIVE_RATE 63	/* 16 ms with hz=1000, as in animations */
#define CO5300_QUIET_RATE 5		/* console scans after a still second */
#define CO5300_RUN_ROWS 32		/* rows in one pixel write */
#define CO5300_WINDOW_PIXELS 1024	/* as long as the window commands */
#define CO5300_INLINE_BYTES 64
#define CO5300_BRIGHTNESS 0x51		/* the command; 0 is dark */
#define CO5300_SLEEP_IN 0x10
#define CO5300_SLEEP_OUT 0x11
#define CO5300_DISPLAY_OFF 0x28
#define CO5300_DISPLAY_ON 0x29
#define CO5300_SLEEP_MS 120		/* between the changes of the sleep */
#define CO5300_DIAG_DELAYS 4
#define CO5300_DIAG_TEXT 512
/* The surface memory has pieces that are physically contiguous. */
#define CO5300_SURFACE_PIECE (512 * 1024)
#define CO5300_SURFACE_PIECES 8
#ifndef CO5300_SURFACE_KB
#define CO5300_SURFACE_KB 0
#endif

struct co5300_delay_diag {
	char phase;
	unsigned int command;
	unsigned int requested_ms;
	int ticks;
	uint64_t elapsed_us;
	bool cold;
};

/* One pixel write; the data stays in place until the panel has it. */
struct co5300_window {
	const uint8_t *data;
	unsigned int y, rows, x_first, x_last;
};

struct co5300_softc {
	/* genfb passes its own softc to the bus callbacks. */
	struct genfb_softc sc_gen;
	device_t sc_dev;
	struct spi_handle *sc_spi;
	bus_space_tag_t sc_bst;
	struct fdtbus_gpio_pin *sc_reset;
	struct fdtbus_regulator *sc_power;
	int sc_phandle;
	const uint8_t *sc_init;
	int sc_initlen;
	uint32_t sc_speed;
	uint32_t sc_width, sc_height;
	uint32_t sc_tx_width;
	vaddr_t sc_fb;
	size_t sc_size, sc_alloc, sc_rowbytes;
	uint8_t *sc_shadow, *sc_dirty;
	/* The worker fills one buffer while the sender uses the other. */
	uint8_t *sc_wire[2];
	bus_space_handle_t sc_wire_bsh;
	bus_size_t sc_wire_sram;	/* if they are in the "sram" node */
	unsigned int sc_wire_next;
	struct co5300_window sc_window;	/* no rows: nothing to complete */
	bool sc_sending;		/* owned by the sender while true */
	int sc_send_error;
	kcondvar_t sc_send_cv;
	lwp_t *sc_sender;
	/* Framebuffer pages and row pairs written since their last scan. */
	struct vm_page **sc_pages;
	unsigned int sc_npages;
	uint8_t *sc_touched;
	uint8_t *sc_stale;		/* sent without the shadow buffer */
	/* The columns to send without the shadow, for a touched or dirty pair. */
	uint16_t *sc_first, *sc_last;
	kmutex_t sc_lock;
	kcondvar_t sc_cv;
	struct sysctllog *sc_sysctllog;
	uint32_t sc_rows_changed, sc_rows_sent, sc_row_errors;
	int sc_last_error;
	struct co5300_delay_diag sc_delays[CO5300_DIAG_DELAYS];
	unsigned int sc_delay_count;
	lwp_t *sc_thread;
	bool sc_ready, sc_stop;
	/* A program owns the screen, so the kernel does not draw on it. */
	bool sc_mapped;
	volatile unsigned int sc_rescan;
	/*
	 * Memory that a program gets for its pictures.  It stays for the life
	 * of the device, because a mapping has no reference to it.
	 */
	kmutex_t sc_compose_lock;	/* before sc_lock */
	bool sc_contiguous;		/* the framebuffer, for a compositor */
	paddr_t sc_fb_pa;		/* if it is contiguous */
	struct { vaddr_t va; paddr_t pa; } sc_surface[CO5300_SURFACE_PIECES];
	unsigned int sc_surface_pieces;
	bool sc_scanning;		/* the worker reads the framebuffer */
	bool sc_composing;		/* the compositor writes it */
	struct genfb_parameter_callback sc_brightness_cb;
	int sc_brightness;		/* from the user, or -1 */
	int sc_brightness_sent;		/* only for the panel thread */
	bool sc_asleep;			/* the same */
};

static int co5300_match(device_t, cfdata_t, void *);
static void co5300_attach(device_t, device_t, void *);
static void co5300_deferred(device_t);
static int co5300_ioctl(void *, void *, u_long, void *, int, struct lwp *);
static paddr_t co5300_mmap(void *, void *, off_t, int);
static void co5300_worker(void *);
static void co5300_thread(void *);
static void co5300_sender(void *);

CFATTACH_DECL_NEW(cofb, sizeof(struct co5300_softc),
    co5300_match, co5300_attach, NULL, NULL);

static const struct device_compatible_entry co5300_compat[] = {
	{ .compat = "chipone,co5300" },
	DEVICE_COMPAT_EOL
};

static int
co5300_match(device_t parent, cfdata_t match, void *aux)
{
	return spi_compatible_match(aux, co5300_compat);
}

static int
co5300_get_tx_width(int phandle, uint32_t *tx_width)
{
	uint32_t width;

	if (tx_width == NULL)
		return EINVAL;
	if (!of_hasprop(phandle, "spi-tx-bus-width")) {
		*tx_width = 4;
		return 0;
	}
	if (of_getprop_uint32(phandle, "spi-tx-bus-width", &width) != 0 ||
	    (width != 1 && width != 4))
		return EINVAL;
	*tx_width = width;
	return 0;
}

static bool
co5300_height_valid(uint32_t height)
{
	return height >= 2 && height <= CO5300_MAX_HEIGHT &&
	    (height & 1) == 0;
}

/* A complete transaction holds CS from the opcode through its data. */
static int
co5300_send(struct co5300_softc *sc, uint8_t opcode, uint8_t command,
    const uint8_t *data, size_t len, unsigned int width)
{
	struct spi_transfer transfer;
	struct spi_chunk header_chunk, data_chunk;
	uint8_t header[4] = { opcode, 0, command, 0 };
	uint8_t packet[CO5300_INLINE_BYTES];

	if (len > INT_MAX || (len != 0 && data == NULL))
		return EINVAL;
	spi_transfer_init(&transfer);
	if (width <= 1 && len <= sizeof(packet) - sizeof(header)) {
		memcpy(packet, header, sizeof(header));
		if (len != 0)
			memcpy(packet + sizeof(header), data, len);
		spi_chunk_init(&header_chunk, (int)(sizeof(header) + len),
		    packet, NULL);
		spi_transfer_add(&transfer, &header_chunk);
	} else {
		spi_chunk_init(&header_chunk, sizeof(header), header, NULL);
		spi_transfer_add(&transfer, &header_chunk);
	}
	if (len != 0 && (width > 1 || len > sizeof(packet) - sizeof(header))) {
		spi_chunk_init(&data_chunk, (int)len, data, NULL);
		data_chunk.chunk_bus_width = width;
		spi_transfer_add(&transfer, &data_chunk);
	}
	(void)spi_transfer(sc->sc_spi, &transfer);
	spi_wait(&transfer);
	return (transfer.st_flags & SPI_F_ERROR) ? transfer.st_errno : 0;
}

/* Round up and include one tick for the current partial clock interval. */
static int
co5300_ticks(unsigned int ms)
{
	uint64_t ticks = ((uint64_t)ms * hz + 999) / 1000;

	return ticks >= INT_MAX ? INT_MAX : (int)ticks + 1;
}

/* Return ticks remaining in a scan period, including counter wraparound. */
static int
co5300_scan_ticks(unsigned int start, unsigned int rate)
{
	const unsigned int period = MAX(1, howmany(hz, rate));
	const unsigned int elapsed = (unsigned int)getticks() - start;

	return elapsed >= period ? 1 : period - elapsed;
}

/* Keep the requested scheduler wait and its observed monotonic duration. */
static void
co5300_pause(struct co5300_softc *sc, unsigned int ms, char phase,
	unsigned int command)
{
	struct timespec start, end;
	struct co5300_delay_diag *diag;
	uint64_t start_us, end_us;
	bool was_cold = cold != 0;
	int ticks;

	ticks = co5300_ticks(ms);
	getnanouptime(&start);
	(void)kpause("corst", false, ticks, NULL);
	getnanouptime(&end);
	start_us = (uint64_t)start.tv_sec * 1000000 + start.tv_nsec / 1000;
	end_us = (uint64_t)end.tv_sec * 1000000 + end.tv_nsec / 1000;
	mutex_enter(&sc->sc_lock);
	if (sc->sc_delay_count >= CO5300_DIAG_DELAYS) {
		mutex_exit(&sc->sc_lock);
		return;
	}
	diag = &sc->sc_delays[sc->sc_delay_count++];
	diag->phase = phase;
	diag->command = command;
	diag->requested_ms = ms;
	diag->ticks = ticks;
	diag->elapsed_us = end_us >= start_us ? end_us - start_us : 0;
	diag->cold = was_cold;
	mutex_exit(&sc->sc_lock);
}

/* Validate all records before sending any command. */
static bool
co5300_init_valid(const uint8_t *data, size_t len)
{
	size_t pos = 0;
	unsigned int total_ms = 0;

	if (len == 0 || len > 1024)
		return false;
	while (pos < len) {
		if (len - pos < 4 || data[pos + 1] > len - pos - 4)
			return false;
		total_ms += ((unsigned int)data[pos + 2] << 8) | data[pos + 3];
		if (total_ms > 5000)
			return false;
		pos += 4 + data[pos + 1];
	}
	return true;
}

static int
co5300_init_sequence(struct co5300_softc *sc, const uint8_t *data, size_t len)
{
	size_t pos = 0;
	int error;

	if (!co5300_init_valid(data, len))
		return EINVAL;
	while (pos < len) {
		unsigned int count = data[pos + 1];
		unsigned int ms = (data[pos + 2] << 8) | data[pos + 3];
		error = co5300_send(sc, 0x02, data[pos], data + pos + 4,
		    count, 1);
		if (error != 0)
			return error;
		if (data[pos] == CO5300_BRIGHTNESS && count == 1)
			sc->sc_brightness_sent = data[pos + 4];
		if (ms != 0)
			co5300_pause(sc, ms, 'i', data[pos]);
		pos += 4 + count;
	}
	return 0;
}

/* Exchange the bytes of two pixels: the panel wants the high byte first. */
static uint32_t
co5300_swap(uint32_t pixels)
{
	return (pixels & 0x00ff00ffU) << 8 | (pixels >> 8 & 0x00ff00ffU);
}

/*
 * Report whether framebuffer rows differ from their copy in the byte order
 * of the panel.  The idle scan compares the whole framebuffer.
 */
static bool
co5300_differs(const void *copy, const void *pixels, size_t len)
{
	const uint32_t *x = copy, *y = pixels;

	/* The width is a multiple of four 16-bit pixels, and rows go in pairs. */
	KASSERT(((uintptr_t)copy | (uintptr_t)pixels) % sizeof(*x) == 0);
	KASSERT(len % (4 * sizeof(*x)) == 0);
	for (; len != 0; len -= 4 * sizeof(*x), x += 4, y += 4) {
		if (((x[0] ^ co5300_swap(y[0])) | (x[1] ^ co5300_swap(y[1])) |
		    (x[2] ^ co5300_swap(y[2])) |
		    (x[3] ^ co5300_swap(y[3]))) != 0)
			return true;
	}
	return false;
}

/*
 * Copy a changed row pair to the shadow buffer, in the byte order of the
 * panel, and widen the columns to send.
 * The pair stays dirty until the panel has it.  Return whether to send it.
 */
static bool
co5300_capture(struct co5300_softc *sc, unsigned int y, unsigned int *x_first,
    unsigned int *x_last)
{
	const size_t pair_bytes = 2 * sc->sc_rowbytes;
	const size_t row_words = sc->sc_width / 2;
	const void *source = (const void *)(sc->sc_fb + y * sc->sc_rowbytes);
	const volatile uint32_t *live = source;
	uint32_t *shadow = (void *)(sc->sc_shadow + y * sc->sc_rowbytes);
	const bool dirty = sc->sc_dirty[y] != 0 || sc->sc_dirty[y + 1] != 0;
	size_t first = row_words, last = 0;

	if (!dirty && !co5300_differs(shadow, source, pair_bytes))
		return false;
	/* A program can draw during this scan, so read each word only once. */
	for (size_t row = 0; row < 2; row++) {
		for (size_t i = 0; i < row_words; i++, live++, shadow++) {
			const uint32_t pixels = co5300_swap(*live);

			if (pixels == *shadow)
				continue;
			*shadow = pixels;
			first = MIN(first, i);
			last = MAX(last, i);
		}
	}
	if (dirty) {
		first = 0;
		last = row_words - 1;
	} else if (first == row_words)
		return false;
	sc->sc_dirty[y] = sc->sc_dirty[y + 1] = 1;
	/* A word holds two pixels, as the panel requires even extents. */
	*x_first = MIN(*x_first, 2 * first);
	*x_last = MAX(*x_last, 2 * last + 1);
	return true;
}

/* Convert framebuffer words to the byte order of the panel, each read once. */
static void
co5300_to_wire(const volatile uint32_t *pixels, uint32_t *wire, size_t words)
{
	for (; words >= 4; words -= 4, pixels += 4, wire += 4) {
		wire[0] = co5300_swap(pixels[0]);
		wire[1] = co5300_swap(pixels[1]);
		wire[2] = co5300_swap(pixels[2]);
		wire[3] = co5300_swap(pixels[3]);
	}
	while (words-- != 0)
		*wire++ = co5300_swap(*pixels++);
}

/* Send the window that the worker handed over.  Called with the lock held. */
static void
co5300_send_window(struct co5300_softc *sc)
{
	const struct co5300_window w = sc->sc_window;
	const unsigned int y_last = w.y + w.rows - 1;
	const uint8_t xwin[4] = { w.x_first >> 8, w.x_first,
	    w.x_last >> 8, w.x_last };
	const uint8_t ywin[4] = { w.y >> 8, w.y, y_last >> 8, y_last };
	int error;

	mutex_exit(&sc->sc_lock);
	error = co5300_send(sc, 0x02, 0x2a, xwin, sizeof(xwin), 1);
	if (error == 0)
		error = co5300_send(sc, 0x02, 0x2b, ywin, sizeof(ywin), 1);
	if (error == 0)
		error = co5300_send(sc, sc->sc_tx_width == 1 ? 0x02 : 0x32,
		    0x2c, w.data, w.rows * (w.x_last - w.x_first + 1) * 2,
		    sc->sc_tx_width);
	mutex_enter(&sc->sc_lock);
	sc->sc_send_error = error;
	sc->sc_sending = false;
	cv_broadcast(&sc->sc_send_cv);
}

static void
co5300_sender(void *arg)
{
	struct co5300_softc *sc = arg;

	mutex_enter(&sc->sc_lock);
	for (;;) {
		if (sc->sc_sending)
			co5300_send_window(sc);
		else if (sc->sc_stop)
			break;
		else
			cv_wait(&sc->sc_send_cv, &sc->sc_lock);
	}
	mutex_exit(&sc->sc_lock);
	kthread_exit(0);
}

/* Wait for the window in transfer; on failure its rows stay dirty. */
static int
co5300_complete(struct co5300_softc *sc)
{
	const unsigned int rows = sc->sc_window.rows;
	int error;

	if (rows == 0)
		return 0;
	mutex_enter(&sc->sc_lock);
	while (sc->sc_sending)
		cv_wait(&sc->sc_send_cv, &sc->sc_lock);
	error = sc->sc_send_error;
	if (error == 0)
		sc->sc_rows_sent += rows;
	else {
		sc->sc_row_errors += rows;
		sc->sc_last_error = error;
	}
	mutex_exit(&sc->sc_lock);
	if (error == 0)
		memset(sc->sc_dirty + sc->sc_window.y, 0, rows);
	sc->sc_window.rows = 0;
	return error;
}

/*
 * Prepare one window while the previous one is in transfer, then hand it to
 * the sender.  The pixels come from the shadow buffer, or for a direct window
 * of full rows from the framebuffer.  Return the error of the previous window.
 */
static int
co5300_flush(struct co5300_softc *sc, unsigned int y, unsigned int rows,
    unsigned int x_first, unsigned int x_last, bool direct)
{
	const size_t columns = x_last - x_first + 1;
	const size_t offset = y * sc->sc_rowbytes;
	const uint8_t *data = sc->sc_shadow + offset;
	uint8_t *wire = sc->sc_wire[sc->sc_wire_next];
	int error;

	KASSERT(rows != 0 && rows <= CO5300_RUN_ROWS);
	if (direct && columns == sc->sc_width) {
		co5300_to_wire((const void *)(sc->sc_fb + offset),
		    (void *)wire, rows * columns / 2);
		data = wire;
	} else if (direct) {
		for (unsigned int row = 0; row < rows; row++)
			co5300_to_wire((const void *)(sc->sc_fb + offset +
			    row * sc->sc_rowbytes + x_first * 2),
			    (void *)(wire + row * columns * 2), columns / 2);
		data = wire;
	} else if (columns != sc->sc_width) {
		/* Full rows go out in place; collect narrower ones. */
		for (unsigned int row = 0; row < rows; row++)
			memcpy(wire + row * columns * 2,
			    data + row * sc->sc_rowbytes + x_first * 2,
			    columns * 2);
		data = wire;
	}
	error = co5300_complete(sc);
	if (error != 0)
		return error;
	sc->sc_wire_next ^= 1;
	mutex_enter(&sc->sc_lock);
	sc->sc_window = (struct co5300_window){ .data = data, .y = y,
	    .rows = rows, .x_first = x_first, .x_last = x_last };
	sc->sc_rows_changed += rows;
	sc->sc_sending = true;
	cv_broadcast(&sc->sc_send_cv);
	mutex_exit(&sc->sc_lock);
	/* Let the sender start the transfer before the next window. */
	preempt_point();
	return 0;
}

static void
co5300_all_columns(struct co5300_softc *sc, size_t pair)
{

	sc->sc_first[pair] = 0;
	sc->sc_last[pair] = sc->sc_width - 1;
}

/*
 * One window for this pair and the rows before it can have many columns that
 * did not change.  Say if these take longer than the commands of a new window.
 * The changed columns of the rows before it have "pixels".
 */
static bool
co5300_split(const struct co5300_softc *sc, size_t pair, unsigned int rows,
    unsigned int x_first, unsigned int x_last, unsigned int pixels)
{
	const unsigned int first = MIN(x_first, sc->sc_first[pair]);
	const unsigned int last = MAX(x_last, sc->sc_last[pair]);

	return (rows + 2) * (last - first + 1) > pixels +
	    2 * (sc->sc_last[pair] - sc->sc_first[pair] + 1U) +
	    CO5300_WINDOW_PIXELS;
}

/*
 * Send the changed rows, with adjacent changed pairs in one window.  A full
 * scan compares all rows with the shadow buffer and updates it.  Other scans
 * send the touched pairs, and those to send again, without the shadow buffer.
 * Its copies of these pairs are then older than the panel.  Thus the next full
 * scan sends them again, also when they are equal to the old copies.
 */
static int
co5300_scan(struct co5300_softc *sc, bool full, bool *worked)
{
	unsigned int start = 0, rows = 0, pixels = 0;
	unsigned int x_first = sc->sc_width, x_last = 0;
	int error;

	*worked = false;
	for (unsigned int y = 0; y < sc->sc_height; y += 2) {
		bool changed;

		if (sc->sc_touched[y / 2]) {
			sc->sc_touched[y / 2] = 0;
			sc->sc_dirty[y] = sc->sc_dirty[y + 1] = 1;
		}
		if (full) {
			if (sc->sc_stale[y / 2]) {
				sc->sc_stale[y / 2] = 0;
				sc->sc_dirty[y] = sc->sc_dirty[y + 1] = 1;
			}
			co5300_all_columns(sc, y / 2);
			changed = co5300_capture(sc, y, &x_first, &x_last);
		} else {
			changed = sc->sc_dirty[y] || sc->sc_dirty[y + 1];
			if (changed) {
				sc->sc_dirty[y] = sc->sc_dirty[y + 1] = 1;
				sc->sc_stale[y / 2] = 1;
				if (rows != 0 && co5300_split(sc, y / 2, rows,
				    x_first, x_last, pixels)) {
					*worked = true;
					error = co5300_flush(sc, start, rows,
					    x_first, x_last, true);
					if (error != 0)
						return error;
					rows = pixels = 0;
					x_first = sc->sc_width;
					x_last = 0;
				}
				pixels += 2 * (sc->sc_last[y / 2] -
				    sc->sc_first[y / 2] + 1U);
				x_first = MIN(x_first, sc->sc_first[y / 2]);
				x_last = MAX(x_last, sc->sc_last[y / 2]);
			}
		}
		if (changed) {
			if (rows == 0)
				start = y;
			rows += 2;
		}
		if (rows != 0 && (!changed || rows == CO5300_RUN_ROWS ||
		    y + 2 >= sc->sc_height)) {
			*worked = true;
			error = co5300_flush(sc, start, rows, x_first, x_last,
			    !full);
			if (error != 0)
				return error;
			rows = pixels = 0;
			x_first = sc->sc_width;
			x_last = 0;
		}
	}
	return co5300_complete(sc);
}

static int
co5300_sysctl_status(SYSCTLFN_ARGS)
{
	struct co5300_softc *sc = rnode->sysctl_data;
	struct sysctlnode node = *rnode;
	char status[128];
	uint32_t changed, sent, errors;
	int last_error;

	mutex_enter(&sc->sc_lock);
	changed = sc->sc_rows_changed;
	sent = sc->sc_rows_sent;
	errors = sc->sc_row_errors;
	last_error = sc->sc_last_error;
	mutex_exit(&sc->sc_lock);
	(void)snprintf(status, sizeof(status),
	    "rows_changed=%u rows_sent=%u errors=%u last_error=%d",
	    changed, sent, errors, last_error);
	node.sysctl_data = status;
	node.sysctl_size = strlen(status) + 1;
	return sysctl_lookup(SYSCTLFN_CALL(&node));
}

static int
co5300_sysctl_diagnostic(SYSCTLFN_ARGS)
{
	struct co5300_softc *sc = rnode->sysctl_data;
	struct sysctlnode node = *rnode;
	struct co5300_delay_diag delays[CO5300_DIAG_DELAYS];
	unsigned int delay_count;
	uint32_t changed, sent, errors;
	int last_error;
	char *status;
	size_t off = 0;
	int error;

	status = kmem_alloc(CO5300_DIAG_TEXT, KM_SLEEP);
	mutex_enter(&sc->sc_lock);
	delay_count = sc->sc_delay_count;
	memcpy(delays, sc->sc_delays, sizeof(delays));
	changed = sc->sc_rows_changed;
	sent = sc->sc_rows_sent;
	errors = sc->sc_row_errors;
	last_error = sc->sc_last_error;
	mutex_exit(&sc->sc_lock);

	#define CO_APPEND(...) do { \
		if (off >= CO5300_DIAG_TEXT) { error = EOVERFLOW; goto out; } \
		int n = snprintf(status + off, CO5300_DIAG_TEXT - off, __VA_ARGS__); \
		if (n < 0 || (size_t)n >= CO5300_DIAG_TEXT - off) { \
			error = EOVERFLOW; goto out; \
		} \
		off += (size_t)n; \
	} while (0)
	CO_APPEND("rows=%u/%u errors=%u last=%d", sent, changed, errors,
	    last_error);
	for (unsigned int i = 0; i < delay_count; i++) {
		const struct co5300_delay_diag *d = &delays[i];
		CO_APPEND(
			" d%u=%c%02x:%ums/%dt/%lluus/c%u", i, d->phase,
			d->command, d->requested_ms, d->ticks,
			(unsigned long long)d->elapsed_us, d->cold);
	}
	node.sysctl_data = status;
	node.sysctl_size = strlen(status) + 1;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	out:
	#undef CO_APPEND
	kmem_free(status, CO5300_DIAG_TEXT);
	return error;
}

static void
co5300_sysctl_init(struct co5300_softc *sc)
{
	const struct sysctlnode *node;
	int error;

	error = sysctl_createv(&sc->sc_sysctllog, 0, NULL, &node,
	    CTLFLAG_READONLY, CTLTYPE_NODE, device_xname(sc->sc_dev),
	    SYSCTL_DESCR("CO5300 display"), NULL, 0, NULL, 0,
	    CTL_HW, CTL_CREATE, CTL_EOL);
	if (error == 0)
		error = sysctl_createv(&sc->sc_sysctllog, 0, NULL, NULL,
		    CTLFLAG_READONLY, CTLTYPE_STRING, "status",
		    SYSCTL_DESCR("Framebuffer refresh counters"),
		    co5300_sysctl_status, 0, (char *)sc, 0,
		    CTL_HW, node->sysctl_num, CTL_CREATE, CTL_EOL);
	if (error == 0)
		error = sysctl_createv(&sc->sc_sysctllog, 0, NULL, NULL,
		    CTLFLAG_READONLY | CTLFLAG_PRIVATE, CTLTYPE_STRING, "diagnostic",
		    SYSCTL_DESCR("Refresh counters and init delays"),
		    co5300_sysctl_diagnostic, 0, (char *)sc, 0,
		    CTL_HW, node->sysctl_num, CTL_CREATE, CTL_EOL);
	if (error != 0) {
		sysctl_teardown(&sc->sc_sysctllog);
		aprint_error_dev(sc->sc_dev, "cannot publish status: %d\n", error);
	}
}

static bool
co5300_mmap_valid(off_t offset, size_t size)
{
	return offset >= 0 && ((uint64_t)offset & PAGE_MASK) == 0 &&
	    (uint64_t)offset < size;
}

static paddr_t
co5300_mmap(void *v, void *vs, off_t offset, int prot)
{
	struct co5300_softc *sc = v;
	paddr_t pa;

	(void)vs;
	if ((prot & PROT_EXEC) != 0)
		return (paddr_t)-1;
	if (co5300_mmap_valid(offset, sc->sc_alloc)) {
		if (!pmap_extract(pmap_kernel(), sc->sc_fb + (vaddr_t)offset,
		    &pa))
			return (paddr_t)-1;
	} else if (offset >= 0 && (uint64_t)offset >= sc->sc_alloc &&
	    co5300_mmap_valid(offset - (off_t)sc->sc_alloc,
	    (size_t)atomic_load_acquire(&sc->sc_surface_pieces) *
	    CO5300_SURFACE_PIECE)) {
		const size_t at = (size_t)offset - sc->sc_alloc;

		pa = sc->sc_surface[at / CO5300_SURFACE_PIECE].pa +
		    at % CO5300_SURFACE_PIECE;
	} else
		return (paddr_t)-1;
	return bus_space_mmap(sc->sc_bst, pa, 0, prot,
	    BUS_SPACE_MAP_LINEAR | BUS_SPACE_MAP_CACHEABLE);
}

/* Get wired memory in one piece, as a compositor needs it. */
static int
co5300_alloc_contiguous(size_t size, bool wait, vaddr_t *vap, paddr_t *pap)
{
	struct pglist pages;
	paddr_t pa;
	vaddr_t va;
	int error;

	TAILQ_INIT(&pages);
	error = uvm_pglistalloc(size, 0, (paddr_t)-1, PAGE_SIZE, 0, &pages,
	    1, wait);
	if (error)
		return error;
	va = uvm_km_alloc(kernel_map, size, 0, UVM_KMF_VAONLY);
	if (va == 0) {
		uvm_pglistfree(&pages);
		return ENOMEM;
	}
	pa = VM_PAGE_TO_PHYS(TAILQ_FIRST(&pages));
	KASSERT(VM_PAGE_TO_PHYS(TAILQ_LAST(&pages, pglist)) ==
	    pa + size - PAGE_SIZE);
	for (size_t i = 0; i < size; i += PAGE_SIZE)
		pmap_kenter_pa(va + i, pa + i, VM_PROT_READ | VM_PROT_WRITE, 0);
	pmap_update(pmap_kernel());
	*vap = va;
	*pap = pa;
	return 0;
}

/*
 * Get the wire buffers.  Memory without a cache, which the device tree can
 * name, needs no cache operation before each transfer.
 */
static void
co5300_alloc_wire(struct co5300_softc *sc)
{
	const size_t size = CO5300_RUN_ROWS * sc->sc_rowbytes;
	const int sram = fdtbus_get_phandle(sc->sc_phandle, "sram");
	bus_space_handle_t bsh;
	bus_addr_t addr;
	bus_size_t len;

	if (sram >= 0 && fdtbus_get_reg(sram, 0, &addr, &len) == 0 &&
	    len >= size * __arraycount(sc->sc_wire) &&
	    bus_space_map(sc->sc_bst, addr, len, BUS_SPACE_MAP_LINEAR,
	    &bsh) == 0) {
		uint8_t * const va = bus_space_vaddr(sc->sc_bst, bsh);

		for (size_t i = 0; i < __arraycount(sc->sc_wire); i++)
			sc->sc_wire[i] = va + i * size;
		sc->sc_wire_bsh = bsh;
		sc->sc_wire_sram = len;
		return;
	}
	for (size_t i = 0; i < __arraycount(sc->sc_wire); i++)
		sc->sc_wire[i] = kmem_alloc(size, KM_SLEEP);
}

static void
co5300_free_wire(struct co5300_softc *sc)
{
	if (sc->sc_wire_sram != 0) {
		bus_space_unmap(sc->sc_bst, sc->sc_wire_bsh, sc->sc_wire_sram);
		return;
	}
	for (size_t i = 0; i < __arraycount(sc->sc_wire); i++)
		kmem_free(sc->sc_wire[i], CO5300_RUN_ROWS * sc->sc_rowbytes);
}

static void
co5300_free_framebuffer(struct co5300_softc *sc)
{
	struct pglist pages;

	if (!sc->sc_contiguous) {
		uvm_km_free(kernel_map, sc->sc_fb, sc->sc_alloc,
		    UVM_KMF_WIRED);
		return;
	}
	TAILQ_INIT(&pages);
	for (size_t i = 0; i < sc->sc_alloc; i += PAGE_SIZE) {
		paddr_t pa;

		if (pmap_extract(pmap_kernel(), sc->sc_fb + i, &pa))
			TAILQ_INSERT_TAIL(&pages, PHYS_TO_VM_PAGE(pa),
			    pageq.queue);
	}
	pmap_kremove(sc->sc_fb, sc->sc_alloc);
	pmap_update(pmap_kernel());
	uvm_km_free(kernel_map, sc->sc_fb, sc->sc_alloc, UVM_KMF_VAONLY);
	uvm_pglistfree(&pages);
}

static int
co5300_grow_surface(struct co5300_softc *sc, unsigned int pieces)
{
	int error;

	KASSERT(mutex_owned(&sc->sc_compose_lock));
	while (sc->sc_surface_pieces < pieces) {
		const unsigned int i = sc->sc_surface_pieces;

		error = co5300_alloc_contiguous(CO5300_SURFACE_PIECE, true,
		    &sc->sc_surface[i].va, &sc->sc_surface[i].pa);
		if (error)
			return error;
		memset((void *)sc->sc_surface[i].va, 0, CO5300_SURFACE_PIECE);
		atomic_store_release(&sc->sc_surface_pieces, i + 1);
	}
	return 0;
}

/*
 * After some time of operation, a small memory has no free pieces, only
 * pages.  Thus take what the kernel configuration gives before programs start.
 */
static void
co5300_reserve_surface(struct co5300_softc *sc)
{

	if (CO5300_SURFACE_KB == 0 || !sc->sc_contiguous ||
	    !wscompositor_available())
		return;
	mutex_enter(&sc->sc_compose_lock);
	(void)co5300_grow_surface(sc, MIN(CO5300_SURFACE_PIECES,
	    howmany(CO5300_SURFACE_KB * 1024, CO5300_SURFACE_PIECE)));
	aprint_normal_dev(sc->sc_dev, "%u KB for pictures\n",
	    sc->sc_surface_pieces * (CO5300_SURFACE_PIECE / 1024));
	mutex_exit(&sc->sc_compose_lock);
}

static int
co5300_get_surface(struct co5300_softc *sc, struct wsdisplayio_surface *ws)
{
	const size_t max = CO5300_SURFACE_PIECES * CO5300_SURFACE_PIECE;
	unsigned int pieces;
	int error = 0;

	if (!sc->sc_contiguous || sc->sc_npages == 0 ||
	    !wscompositor_available())
		return ENODEV;
	if (ws->size > max)
		return ENOMEM;
	pieces = howmany((size_t)ws->size, CO5300_SURFACE_PIECE);
	mutex_enter(&sc->sc_compose_lock);
	if (pieces != 0) {
		/* Do not show the pictures of the program before. */
		for (unsigned int i = 0; i < sc->sc_surface_pieces; i++)
			memset((void *)sc->sc_surface[i].va, 0,
			    CO5300_SURFACE_PIECE);
		error = co5300_grow_surface(sc, pieces);
	}
	mutex_exit(&sc->sc_compose_lock);
	if (error == 0) {
		ws->size = (uint64_t)pieces * CO5300_SURFACE_PIECE;
		ws->offset = sc->sc_alloc;
		ws->piece = CO5300_SURFACE_PIECE;
	}
	return error;
}

/* Mark what an operation wrote, for the next scan. */
static void
co5300_touch(struct co5300_softc *sc, const struct wscompositor_op *op,
    size_t offset)
{
	const size_t row = offset / sc->sc_rowbytes;
	const unsigned int x = (offset % sc->sc_rowbytes) / 2;
	/* The panel requires even extents. */
	const unsigned int first = x & ~1U, last = (x + op->width - 1) | 1U;

	/* The rows of the program can be different ones: send all. */
	if (op->dst_pitch != sc->sc_width || last >= sc->sc_width) {
		for (size_t i = 0; i < sc->sc_height / 2; i++) {
			sc->sc_touched[i] = 1;
			co5300_all_columns(sc, i);
		}
		return;
	}
	for (size_t i = row / 2; i <= (row + op->height - 1) / 2; i++) {
		if (sc->sc_touched[i] || sc->sc_dirty[2 * i] ||
		    sc->sc_dirty[2 * i + 1]) {
			sc->sc_first[i] = MIN(sc->sc_first[i], first);
			sc->sc_last[i] = MAX(sc->sc_last[i], last);
		} else {
			sc->sc_first[i] = first;
			sc->sc_last[i] = last;
		}
		sc->sc_touched[i] = 1;
	}
}

/*
 * Let the compositor write to the framebuffer.  Wait until the worker has read
 * the picture before, so that the panel gets each picture complete, and
 * then have it send the new rows at once.
 */
static int
co5300_compose_visible(struct co5300_softc *sc,
    const struct wscompositor_op *ops, size_t count)
{
	const paddr_t fb = sc->sc_fb_pa;
	int error;

	mutex_enter(&sc->sc_lock);
	while (sc->sc_scanning) {
		/*
		 * A scan takes less than 30 ms, if the panel bus operates,
		 * and a panel that goes to sleep 120 ms more.
		 */
		error = cv_timedwait(&sc->sc_cv, &sc->sc_lock, hz);
		if (error) {
			mutex_exit(&sc->sc_lock);
			return EIO;
		}
	}
	/* The console can have the screen again after the wait. */
	if (!atomic_load_relaxed(&sc->sc_mapped)) {
		mutex_exit(&sc->sc_lock);
		return EBUSY;
	}
	sc->sc_composing = true;
	mutex_exit(&sc->sc_lock);

	error = wscompositor_run(ops, count);

	mutex_enter(&sc->sc_lock);
	for (size_t i = 0; i < count; i++)
		if (ops[i].dst >= fb && ops[i].dst - fb < sc->sc_size)
			co5300_touch(sc, &ops[i], (size_t)(ops[i].dst - fb));
	sc->sc_composing = false;
	cv_broadcast(&sc->sc_cv);
	mutex_exit(&sc->sc_lock);
	return error;
}

static int
co5300_compose(struct co5300_softc *sc, const struct wsdisplayio_compose *wc)
{
	struct wscompositor_area areas[1 + CO5300_SURFACE_PIECES];
	size_t nareas = 1;
	struct wsdisplayio_compose_op *in;
	struct wscompositor_op *ops;
	size_t hidden;
	int error;

	if (!sc->sc_contiguous || sc->sc_npages == 0 ||
	    !wscompositor_available())
		return ENODEV;
	/* The kernel draws the console without this driver. */
	if (!atomic_load_relaxed(&sc->sc_mapped))
		return EBUSY;
	if (wc->count == 0 || wc->count > WSCOMPOSE_MAX_OPS || wc->reserved != 0)
		return EINVAL;
	in = kmem_alloc(wc->count * sizeof(*in), KM_SLEEP);
	ops = kmem_alloc(wc->count * sizeof(*ops), KM_SLEEP);
	error = copyin(wc->ops, in, wc->count * sizeof(*in));
	if (error)
		goto out;

	mutex_enter(&sc->sc_compose_lock);
	areas[0] = (struct wscompositor_area){ .wa_offset = 0,
	    .wa_size = sc->sc_size, .wa_pa = sc->sc_fb_pa };
	for (unsigned int i = 0; i < sc->sc_surface_pieces; i++)
		areas[nareas++] = (struct wscompositor_area){
		    .wa_offset = sc->sc_alloc + i * CO5300_SURFACE_PIECE,
		    .wa_size = CO5300_SURFACE_PIECE,
		    .wa_pa = sc->sc_surface[i].pa };
	hidden = wc->count;
	for (size_t i = 0; i < wc->count && error == 0; i++) {
		error = wscompositor_translate(&in[i], areas,
		    nareas, &ops[i]);
		if (in[i].dst < sc->sc_alloc && hidden == wc->count)
			hidden = i;
	}
	if (error == 0 && hidden != 0)
		error = wscompositor_run(ops, hidden);
	if (error == 0 && hidden != wc->count)
		error = co5300_compose_visible(sc, ops + hidden,
		    wc->count - hidden);
	mutex_exit(&sc->sc_compose_lock);
out:
	kmem_free(ops, wc->count * sizeof(*ops));
	kmem_free(in, wc->count * sizeof(*in));
	return error;
}

static int
co5300_ioctl(void *v, void *vs, u_long cmd, void *data, int flag, struct lwp *l)
{
	struct co5300_softc *sc = v;

	switch (cmd) {
	case WSDISPLAYIO_GET_SURFACE:
		if ((flag & FWRITE) == 0)
			return EBADF;
		return co5300_get_surface(sc, data);
	case WSDISPLAYIO_COMPOSE:
		if ((flag & FWRITE) == 0)
			return EBADF;
		return co5300_compose(sc, data);
	default:
		return EPASSTHROUGH;
	}
}

static int
co5300_get_brightness(void *cookie, int *value)
{
	struct co5300_softc *sc = cookie;

	mutex_enter(&sc->sc_lock);
	*value = sc->sc_brightness == -1 ? 255 : sc->sc_brightness;
	mutex_exit(&sc->sc_lock);
	return 0;
}

/* The worker sends the value, because a window can be in transfer now. */
static int
co5300_set_brightness(void *cookie, int value)
{
	struct co5300_softc *sc = cookie;

	mutex_enter(&sc->sc_lock);
	sc->sc_brightness = value;
	cv_broadcast(&sc->sc_cv);
	mutex_exit(&sc->sc_lock);
	return 0;
}

/* genfb also calls this to take the console back, so do not sleep or lock. */
static bool
co5300_setmode(struct genfb_softc *gen, int mode)
{
	struct co5300_softc *sc = (struct co5300_softc *)gen;

	atomic_store_relaxed(&sc->sc_mapped, mode != WSDISPLAYIO_MODE_EMUL);
	atomic_swap_uint(&sc->sc_rescan, 1);
	return true;
}

static struct genfb_mode_callback co5300_mode_callback = {
	.gmc_setmode = co5300_setmode,
};

/*
 * Mark the row pairs on pages that a program wrote.  Clear the modified state
 * before the pixels are read: a later write faults and marks the page again.
 */
static void
co5300_collect(struct co5300_softc *sc)
{
	const size_t pair_bytes = 2 * sc->sc_rowbytes;
	const size_t npairs = sc->sc_height / 2;

	for (size_t i = 0; i < sc->sc_npages; i++) {
		const size_t first = i * PAGE_SIZE / pair_bytes;
		const size_t last = ((i + 1) * PAGE_SIZE - 1) / pair_bytes;

		if (!pmap_is_modified(sc->sc_pages[i]))
			continue;
		(void)pmap_clear_modify(sc->sc_pages[i]);
		for (size_t pair = first; pair <= last && pair < npairs; pair++) {
			sc->sc_touched[pair] = 1;
			co5300_all_columns(sc, pair);
		}
	}
}

/* Find the pages behind the framebuffer; without them scan all rows. */
static void
co5300_find_pages(struct co5300_softc *sc)
{
	const unsigned int npages = sc->sc_alloc / PAGE_SIZE;

	sc->sc_touched = kmem_zalloc(sc->sc_height / 2, KM_SLEEP);
	sc->sc_stale = kmem_zalloc(sc->sc_height / 2, KM_SLEEP);
	sc->sc_first = kmem_zalloc(sc->sc_height / 2 * sizeof(*sc->sc_first),
	    KM_SLEEP);
	sc->sc_last = kmem_zalloc(sc->sc_height / 2 * sizeof(*sc->sc_last),
	    KM_SLEEP);
	for (size_t i = 0; i < sc->sc_height / 2; i++)
		co5300_all_columns(sc, i);
	sc->sc_pages = kmem_zalloc(npages * sizeof(sc->sc_pages[0]), KM_SLEEP);
	for (unsigned int i = 0; i < npages; i++) {
		paddr_t pa;

		if (!pmap_extract(pmap_kernel(),
		    sc->sc_fb + (vaddr_t)i * PAGE_SIZE, &pa) ||
		    (sc->sc_pages[i] = PHYS_TO_VM_PAGE(pa)) == NULL)
			return;
	}
	sc->sc_npages = npages;
}

/* Between two scans the bus is free.  After an error the next scan retries. */
static void
co5300_update_brightness(struct co5300_softc *sc, int value)
{
	const uint8_t parameter = (uint8_t)value;

	if (value != -1 && value != sc->sc_brightness_sent &&
	    co5300_send(sc, 0x02, CO5300_BRIGHTNESS, &parameter, 1, 1) == 0)
		sc->sc_brightness_sent = value;
}

/* A dark panel sleeps: its converters and its scan stop, its memory stays. */
static void
co5300_sleep(struct co5300_softc *sc)
{

	if (sc->sc_brightness_sent != 0 ||
	    co5300_send(sc, 0x02, CO5300_DISPLAY_OFF, NULL, 0, 1) != 0)
		return;
	/* The display is off now, so only co5300_wake() can end this. */
	sc->sc_asleep = true;
	if (co5300_send(sc, 0x02, CO5300_SLEEP_IN, NULL, 0, 1) != 0)
		aprint_error_dev(sc->sc_dev, "the dark panel stays awake\n");
	co5300_pause(sc, CO5300_SLEEP_MS, 's', CO5300_SLEEP_IN);
}

/* The next scan sends the whole picture, and then the display goes on. */
static void
co5300_wake(struct co5300_softc *sc)
{

	if (co5300_send(sc, 0x02, CO5300_SLEEP_OUT, NULL, 0, 1) != 0)
		return;
	sc->sc_asleep = false;
	co5300_pause(sc, CO5300_SLEEP_MS, 'w', CO5300_SLEEP_OUT);
}

static void
co5300_worker(void *arg)
{
	struct co5300_softc *sc = arg;
	bool reported = false, waking = false;
	unsigned int full_start = 0, active_start = 0;

	mutex_enter(&sc->sc_lock);
	while (!sc->sc_ready && !sc->sc_stop)
		cv_wait(&sc->sc_cv, &sc->sc_lock);
	while (!sc->sc_stop) {
		/* The compositor writes for a short time and then signals. */
		if (sc->sc_composing) {
			cv_wait(&sc->sc_cv, &sc->sc_lock);
			continue;
		}
		if (sc->sc_asleep && sc->sc_brightness == 0) {
			cv_wait(&sc->sc_cv, &sc->sc_lock);
			continue;
		}
		if (sc->sc_asleep) {
			mutex_exit(&sc->sc_lock);
			co5300_wake(sc);
			atomic_swap_uint(&sc->sc_rescan, 1);
			waking = true;
			if (sc->sc_asleep && !reported) {
				aprint_error_dev(sc->sc_dev,
				    "the panel does not wake (retrying)\n");
				reported = true;
			}
			mutex_enter(&sc->sc_lock);
			if (sc->sc_asleep)
				(void)cv_timedwait(&sc->sc_cv, &sc->sc_lock,
				    co5300_ticks(1000 / CO5300_RATE));
			continue;
		}
		sc->sc_scanning = true;
		unsigned int scan_start = (unsigned int)getticks();
		const bool rescan = atomic_swap_uint(&sc->sc_rescan, 0) != 0;
		const bool mapped = atomic_load_relaxed(&sc->sc_mapped);
		const bool tracked = mapped && sc->sc_npages != 0;
		/*
		 * Once a second also look for writes without a page fault.
		 * This reads all rows, so wait until the picture is still.
		 */
		const bool full = !tracked || rescan ||
		    (scan_start - full_start >= (unsigned int)hz &&
		    scan_start - active_start >= (unsigned int)hz);
		const int brightness = sc->sc_brightness;
		bool active = false;
		mutex_exit(&sc->sc_lock);
		if (!waking)
			co5300_update_brightness(sc, brightness);
		bool failed = false;
		int error;
		/* The panel can show the picture of another owner. */
		if (rescan) {
			memset(sc->sc_dirty, 1, sc->sc_height);
			for (size_t i = 0; i < sc->sc_height / 2; i++)
				co5300_all_columns(sc, i);
		}
		if (tracked)
			co5300_collect(sc);
		error = co5300_scan(sc, full, &active);
		if (error == 0 && full)
			full_start = scan_start;
		if (error != 0) {
			failed = true;
			/* Rows after the failed ones were not read. */
			if (full)
				atomic_swap_uint(&sc->sc_rescan, 1);
			if (!reported)
				aprint_error_dev(sc->sc_dev,
				    "row transfer failed: %d (retrying)\n",
				    error);
			reported = true;
		}
		if (!failed)
			reported = false;
		if (!failed && waking && co5300_send(sc, 0x02,
		    CO5300_DISPLAY_ON, NULL, 0, 1) == 0) {
			waking = false;
			co5300_update_brightness(sc, brightness);
		}
		if (!waking && brightness == 0)
			co5300_sleep(sc);
		if (active)
			active_start = scan_start;
		mutex_enter(&sc->sc_lock);
		sc->sc_scanning = false;
		cv_broadcast(&sc->sc_cv);
		if (!sc->sc_stop) {
			/*
			 * A tracked scan of a still image only reads page state.
			 * Text that scrolls changes all rows, so the console
			 * does not get the rate of an animation.
			 */
			const unsigned int rate = tracked || (active && mapped) ?
			    CO5300_ACTIVE_RATE :
			    scan_start - active_start < (unsigned int)hz ?
			    CO5300_RATE : CO5300_QUIET_RATE;
			int ticks = failed ? co5300_ticks(1000 / CO5300_RATE) :
			    co5300_scan_ticks(scan_start, rate);
			(void)cv_timedwait(&sc->sc_cv, &sc->sc_lock,
			    ticks);
		}
	}
	mutex_exit(&sc->sc_lock);
	kthread_exit(0);
}

/* Reset and configure the panel; the settle delays total over a second. */
static int
co5300_panel_init(struct co5300_softc *sc)
{
	int error;

	if (sc->sc_reset != NULL) {
		fdtbus_gpio_write(sc->sc_reset, 1);
		co5300_pause(sc, 10, 'a', 0);
		fdtbus_gpio_write(sc->sc_reset, 0);
		co5300_pause(sc, 150, 'r', 0);
	}
	error = spi_configure(sc->sc_dev, sc->sc_spi, SPI_MODE_0, sc->sc_speed);
	if (error != 0)
		return error;
	if (sc->sc_reset == NULL) {
		error = co5300_send(sc, 0x02, 0x01, NULL, 0, 1);
		if (error != 0)
			return error;
		co5300_pause(sc, 80, 's', 0x01);
	}
	return co5300_init_sequence(sc, sc->sc_init, sc->sc_initlen);
}

/*
 * The framebuffer accepts drawing at once.  Configure the panel here so that
 * its settle delays do not hold up the root mount.
 */
static void
co5300_thread(void *arg)
{
	struct co5300_softc *sc = arg;
	int error = co5300_panel_init(sc);

	if (error != 0) {
		aprint_error_dev(sc->sc_dev, "panel initialization failed: %d\n",
		    error);
		mutex_enter(&sc->sc_lock);
		sc->sc_last_error = error;
		while (!sc->sc_stop)
			cv_wait(&sc->sc_cv, &sc->sc_lock);
		mutex_exit(&sc->sc_lock);
		kthread_exit(error);
	}
	co5300_worker(sc);
}

/* Undo a failed attachment: the worker did not start to scan yet. */
static void
co5300_stop(struct co5300_softc *sc)
{
	mutex_enter(&sc->sc_lock);
	sc->sc_stop = true;
	cv_signal(&sc->sc_cv);
	mutex_exit(&sc->sc_lock);
	(void)kthread_join(sc->sc_thread);
	if (sc->sc_sender == NULL)
		return;
	mutex_enter(&sc->sc_lock);
	cv_broadcast(&sc->sc_send_cv);
	mutex_exit(&sc->sc_lock);
	(void)kthread_join(sc->sc_sender);
}

static void
co5300_attach(device_t parent, device_t self, void *aux)
{
	struct co5300_softc *sc = device_private(self);
	struct spi_attach_args *sa = aux;

	sc->sc_dev = self;
	sc->sc_gen.sc_dev = self;
	sc->sc_spi = sa->sa_handle;
	sc->sc_phandle = devhandle_to_of(device_handle(self));
	aprint_naive("\n");
	aprint_normal(": CO5300 QSPI framebuffer\n");
	config_interrupts(self, co5300_deferred);
}

static void
co5300_deferred(device_t self)
{
	struct co5300_softc *sc = device_private(self);
	const uint8_t *init;
	int initlen, error;
	uint32_t speed;
	prop_dictionary_t props = device_properties(self);
	struct genfb_ops ops = { .genfb_ioctl = co5300_ioctl,
	    .genfb_mmap = co5300_mmap };

	error = co5300_get_tx_width(sc->sc_phandle, &sc->sc_tx_width);
	if (error != 0) {
		aprint_error_dev(self, "invalid spi-tx-bus-width\n");
		return;
	}

	init = fdtbus_get_prop(sc->sc_phandle, "chipone,init-sequence", &initlen);
	if (of_getprop_uint32(sc->sc_phandle, "width", &sc->sc_width) != 0 ||
	    of_getprop_uint32(sc->sc_phandle, "height", &sc->sc_height) != 0 ||
	    of_getprop_uint32(sc->sc_phandle, "spi-max-frequency", &speed) != 0 ||
	    sc->sc_width == 0 || sc->sc_width > CO5300_MAX_WIDTH ||
	    (sc->sc_width & 3) != 0 || sc->sc_height == 0 ||
	    !co5300_height_valid(sc->sc_height) || speed == 0 || speed > INT_MAX ||
	    init == NULL || initlen <= 0 || !co5300_init_valid(init, initlen)) {
		aprint_error_dev(self, "invalid geometry, speed or init sequence\n");
		return;
	}
	sc->sc_bst = fdtbus_bus_tag_create(sc->sc_phandle, 0);
	if (sc->sc_bst == NULL) {
		aprint_error_dev(self, "cannot obtain framebuffer bus tag\n");
		return;
	}
	sc->sc_power = fdtbus_regulator_acquire(sc->sc_phandle, "power-supply");
	if (sc->sc_power == NULL || fdtbus_regulator_enable(sc->sc_power) != 0) {
		aprint_error_dev(self, "cannot enable power-supply\n");
		goto out_power;
	}
	if (of_hasprop(sc->sc_phandle, "reset-gpios")) {
		sc->sc_reset = fdtbus_gpio_acquire(sc->sc_phandle, "reset-gpios",
		    GPIO_PIN_OUTPUT);
		if (sc->sc_reset == NULL) {
			aprint_error_dev(self, "cannot acquire reset-gpios\n");
			goto out_power;
		}
	}
	sc->sc_brightness = sc->sc_brightness_sent = -1;
	sc->sc_brightness_cb = (struct genfb_parameter_callback){
	    .gpc_cookie = sc, .gpc_get_parameter = co5300_get_brightness,
	    .gpc_set_parameter = co5300_set_brightness };
	sc->sc_init = init;
	sc->sc_initlen = initlen;
	sc->sc_speed = speed;

	sc->sc_rowbytes = sc->sc_width * 2;
	sc->sc_size = sc->sc_rowbytes * sc->sc_height;
	sc->sc_alloc = round_page(sc->sc_size);
	sc->sc_contiguous = co5300_alloc_contiguous(sc->sc_alloc, false,
	    &sc->sc_fb, &sc->sc_fb_pa) == 0;
	if (sc->sc_contiguous)
		memset((void *)sc->sc_fb, 0, sc->sc_alloc);
	else
		sc->sc_fb = uvm_km_alloc(kernel_map, sc->sc_alloc, 0,
		    UVM_KMF_WIRED | UVM_KMF_ZERO);
	if (sc->sc_fb == 0) {
		error = ENOMEM;
		goto out_reset;
	}
	sc->sc_shadow = kmem_zalloc(sc->sc_size, KM_SLEEP);
	co5300_alloc_wire(sc);
	sc->sc_dirty = kmem_alloc(sc->sc_height, KM_SLEEP);
	memset(sc->sc_dirty, 1, sc->sc_height);
	co5300_find_pages(sc);
	if (!prop_dictionary_set_uint32(props, "width", sc->sc_width) ||
	    !prop_dictionary_set_uint32(props, "height", sc->sc_height) ||
	    !prop_dictionary_set_uint32(props, "depth", 16) ||
	    !prop_dictionary_set_uint32(props, "linebytes", sc->sc_rowbytes) ||
	    !prop_dictionary_set_uint64(props, "address", 0) ||
	    !prop_dictionary_set_uint64(props, "virtual_address", sc->sc_fb) ||
	    !prop_dictionary_set_uint64(props, "mode_callback",
	    (uint64_t)(uintptr_t)&co5300_mode_callback) ||
	    !prop_dictionary_set_uint64(props, "brightness_callback",
	    (uint64_t)(uintptr_t)&sc->sc_brightness_cb) ||
	    !prop_dictionary_set_bool(props, "enable_shadowfb", false) ||
	    !prop_dictionary_set_bool(props, "is_console", false)) {
		error = ENOMEM;
		goto out_mem;
	}
	mutex_init(&sc->sc_lock, MUTEX_DEFAULT, IPL_NONE);
	mutex_init(&sc->sc_compose_lock, MUTEX_DEFAULT, IPL_NONE);
	cv_init(&sc->sc_cv, "co5300");
	cv_init(&sc->sc_send_cv, "co5300tx");
	error = kthread_create(PRI_NONE, KTHREAD_MPSAFE | KTHREAD_MUSTJOIN,
	    NULL, co5300_thread, sc, &sc->sc_thread, "%s", device_xname(self));
	if (error != 0)
		goto out_lock;
	/* Above the worker, so that both the panel and the worker are busy. */
	error = kthread_create(PRI_KTHREAD + 1,
	    KTHREAD_MPSAFE | KTHREAD_MUSTJOIN, NULL, co5300_sender, sc,
	    &sc->sc_sender, "%stx", device_xname(self));
	if (error != 0) {
		co5300_stop(sc);
		goto out_lock;
	}
	genfb_init(&sc->sc_gen);
	error = genfb_attach(&sc->sc_gen, &ops);
	if (error != 0) {
		co5300_stop(sc);
		cv_destroy(&sc->sc_send_cv);
		cv_destroy(&sc->sc_cv);
		mutex_destroy(&sc->sc_lock);
		mutex_destroy(&sc->sc_compose_lock);
		/* genfb has no detach/unwind API and may retain these buffers. */
		aprint_error_dev(self, "genfb attachment failed: %d\n", error);
		return;
	}
	co5300_sysctl_init(sc);
	mutex_enter(&sc->sc_lock);
	sc->sc_ready = true;
	cv_signal(&sc->sc_cv);
	mutex_exit(&sc->sc_lock);
	co5300_reserve_surface(sc);
	return;

out_lock:
	cv_destroy(&sc->sc_send_cv);
	cv_destroy(&sc->sc_cv);
	mutex_destroy(&sc->sc_lock);
	mutex_destroy(&sc->sc_compose_lock);
out_mem:
	prop_dictionary_remove(props, "virtual_address");
	kmem_free(sc->sc_pages, sc->sc_alloc / PAGE_SIZE *
	    sizeof(sc->sc_pages[0]));
	kmem_free(sc->sc_stale, sc->sc_height / 2);
	kmem_free(sc->sc_first, sc->sc_height / 2 * sizeof(*sc->sc_first));
	kmem_free(sc->sc_last, sc->sc_height / 2 * sizeof(*sc->sc_last));
	kmem_free(sc->sc_touched, sc->sc_height / 2);
	kmem_free(sc->sc_dirty, sc->sc_height);
	co5300_free_wire(sc);
	kmem_free(sc->sc_shadow, sc->sc_size);
	co5300_free_framebuffer(sc);
out_reset:
	aprint_error_dev(self, "initialization failed: %d\n", error);
	if (sc->sc_reset != NULL)
		fdtbus_gpio_release(sc->sc_reset);
out_power:
	if (sc->sc_power != NULL)
		fdtbus_regulator_release(sc->sc_power);
}
