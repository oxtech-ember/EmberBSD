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

#include <sys/param.h>
#include <sys/atomic.h>
#include <sys/systm.h>
#include <sys/device.h>
#include <sys/errno.h>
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
#include <dev/wscons/wsconsio.h>
#include <dev/wsfb/genfbvar.h>

#define CO5300_MAX_WIDTH 480
#define CO5300_MAX_HEIGHT 480
#define CO5300_RATE 20
#define CO5300_ACTIVE_RATE 63	/* 16 ms with hz=1000, as in animations */
#define CO5300_QUIET_RATE 5		/* console scans after a still second */
#define CO5300_RUN_ROWS 32		/* rows in one pixel write */
#define CO5300_INLINE_BYTES 64
#define CO5300_DIAG_DELAYS 4
#define CO5300_DIAG_TEXT 512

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
	KASSERT(words % 4 == 0);
	for (; words != 0; words -= 4, pixels += 4, wire += 4) {
		wire[0] = co5300_swap(pixels[0]);
		wire[1] = co5300_swap(pixels[1]);
		wire[2] = co5300_swap(pixels[2]);
		wire[3] = co5300_swap(pixels[3]);
	}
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
	KASSERT(!direct || columns == sc->sc_width);
	if (direct) {
		co5300_to_wire((const void *)(sc->sc_fb + offset),
		    (void *)wire, rows * columns / 2);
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
	unsigned int start = 0, rows = 0;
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
			changed = co5300_capture(sc, y, &x_first, &x_last);
		} else {
			changed = sc->sc_dirty[y] || sc->sc_dirty[y + 1];
			if (changed) {
				sc->sc_dirty[y] = sc->sc_dirty[y + 1] = 1;
				sc->sc_stale[y / 2] = 1;
				x_first = 0;
				x_last = sc->sc_width - 1;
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
			rows = 0;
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
	if ((prot & PROT_EXEC) != 0 ||
	    !co5300_mmap_valid(offset, sc->sc_alloc) ||
	    !pmap_extract(pmap_kernel(), sc->sc_fb + (vaddr_t)offset, &pa))
		return (paddr_t)-1;
	return bus_space_mmap(sc->sc_bst, pa, 0, prot,
	    BUS_SPACE_MAP_LINEAR | BUS_SPACE_MAP_CACHEABLE);
}

static int
co5300_ioctl(void *v, void *vs, u_long cmd, void *data, int flag, struct lwp *l)
{
	return EPASSTHROUGH;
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
		for (size_t pair = first; pair <= last && pair < npairs; pair++)
			sc->sc_touched[pair] = 1;
	}
}

/* Find the pages behind the framebuffer; without them scan all rows. */
static void
co5300_find_pages(struct co5300_softc *sc)
{
	const unsigned int npages = sc->sc_alloc / PAGE_SIZE;

	sc->sc_touched = kmem_zalloc(sc->sc_height / 2, KM_SLEEP);
	sc->sc_stale = kmem_zalloc(sc->sc_height / 2, KM_SLEEP);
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

static void
co5300_worker(void *arg)
{
	struct co5300_softc *sc = arg;
	bool reported = false;
	unsigned int full_start = 0, active_start = 0;

	mutex_enter(&sc->sc_lock);
	while (!sc->sc_ready && !sc->sc_stop)
		cv_wait(&sc->sc_cv, &sc->sc_lock);
	while (!sc->sc_stop) {
		unsigned int scan_start = (unsigned int)getticks();
		const bool rescan = atomic_swap_uint(&sc->sc_rescan, 0) != 0;
		const bool tracked = atomic_load_relaxed(&sc->sc_mapped) &&
		    sc->sc_npages != 0;
		/*
		 * Once a second also look for writes without a page fault.
		 * This reads all rows, so wait until the picture is still.
		 */
		const bool full = !tracked || rescan ||
		    (scan_start - full_start >= (unsigned int)hz &&
		    scan_start - active_start >= (unsigned int)hz);
		bool active = false;
		mutex_exit(&sc->sc_lock);
		bool failed = false;
		int error;
		/* The panel can show the picture of another owner. */
		if (rescan)
			memset(sc->sc_dirty, 1, sc->sc_height);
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
		if (active)
			active_start = scan_start;
		mutex_enter(&sc->sc_lock);
		if (!sc->sc_stop) {
			/* A tracked scan of a still image only reads page state. */
			const unsigned int rate = active || tracked ?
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
	sc->sc_init = init;
	sc->sc_initlen = initlen;
	sc->sc_speed = speed;

	sc->sc_rowbytes = sc->sc_width * 2;
	sc->sc_size = sc->sc_rowbytes * sc->sc_height;
	sc->sc_alloc = round_page(sc->sc_size);
	sc->sc_fb = uvm_km_alloc(kernel_map, sc->sc_alloc, 0,
	    UVM_KMF_WIRED | UVM_KMF_ZERO);
	if (sc->sc_fb == 0) {
		error = ENOMEM;
		goto out_reset;
	}
	sc->sc_shadow = kmem_zalloc(sc->sc_size, KM_SLEEP);
	for (size_t i = 0; i < __arraycount(sc->sc_wire); i++)
		sc->sc_wire[i] = kmem_alloc(CO5300_RUN_ROWS * sc->sc_rowbytes,
		    KM_SLEEP);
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
	    !prop_dictionary_set_bool(props, "enable_shadowfb", false) ||
	    !prop_dictionary_set_bool(props, "is_console", false)) {
		error = ENOMEM;
		goto out_mem;
	}
	mutex_init(&sc->sc_lock, MUTEX_DEFAULT, IPL_NONE);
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
		/* genfb has no detach/unwind API and may retain these buffers. */
		aprint_error_dev(self, "genfb attachment failed: %d\n", error);
		return;
	}
	co5300_sysctl_init(sc);
	mutex_enter(&sc->sc_lock);
	sc->sc_ready = true;
	cv_signal(&sc->sc_cv);
	mutex_exit(&sc->sc_lock);
	return;

out_lock:
	cv_destroy(&sc->sc_send_cv);
	cv_destroy(&sc->sc_cv);
	mutex_destroy(&sc->sc_lock);
out_mem:
	prop_dictionary_remove(props, "virtual_address");
	kmem_free(sc->sc_pages, sc->sc_alloc / PAGE_SIZE *
	    sizeof(sc->sc_pages[0]));
	kmem_free(sc->sc_stale, sc->sc_height / 2);
	kmem_free(sc->sc_touched, sc->sc_height / 2);
	kmem_free(sc->sc_dirty, sc->sc_height);
	for (size_t i = 0; i < __arraycount(sc->sc_wire); i++)
		kmem_free(sc->sc_wire[i], CO5300_RUN_ROWS * sc->sc_rowbytes);
	kmem_free(sc->sc_shadow, sc->sc_size);
	uvm_km_free(kernel_map, sc->sc_fb, sc->sc_alloc, UVM_KMF_WIRED);
out_reset:
	aprint_error_dev(self, "initialization failed: %d\n", error);
	if (sc->sc_reset != NULL)
		fdtbus_gpio_release(sc->sc_reset);
out_power:
	if (sc->sc_power != NULL)
		fdtbus_regulator_release(sc->sc_power);
}
