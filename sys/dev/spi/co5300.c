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
#include <dev/fdt/fdtvar.h>
#include <dev/spi/spivar.h>
#include <dev/wsfb/genfbvar.h>

#define CO5300_MAX_WIDTH 480
#define CO5300_MAX_HEIGHT 480
#define CO5300_RATE 20
#define CO5300_ACTIVE_RATE 60
#define CO5300_INLINE_BYTES 64
#define CO5300_DIAG_DELAYS 4

struct co5300_row_diag {
	bool valid, fingerprinted;
	unsigned int y, rows;
	unsigned int x, columns;
	uint32_t nonzero;
	bool dirty, different;
	bool sample_valid;
	unsigned int sample_x, sample_y;
	uint16_t sample_raw;
	uint8_t sample_wire[2];
	uint64_t raw_hash, wire_hash;
	uint16_t raw_first[4], raw_last[4];
	uint8_t wire_first[8], wire_last[8];
	int result;
};

struct co5300_delay_diag {
	char phase;
	unsigned int command;
	unsigned int requested_ms;
	int ticks;
	uint64_t elapsed_us;
	bool cold;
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
	uint32_t sc_width, sc_height;
	uint32_t sc_tx_width;
	vaddr_t sc_fb;
	size_t sc_size, sc_alloc, sc_rowbytes;
	uint8_t *sc_shadow, *sc_snapshot, *sc_wire, *sc_dirty;
	kmutex_t sc_lock;
	kcondvar_t sc_cv;
	struct sysctllog *sc_sysctllog;
	uint32_t sc_rows_changed, sc_rows_sent, sc_row_errors;
	int sc_last_error;
	struct co5300_row_diag sc_first_row, sc_first_nonzero_row;
	struct co5300_row_diag sc_latest_row;
	struct co5300_delay_diag sc_delays[CO5300_DIAG_DELAYS];
	unsigned int sc_delay_count;
	lwp_t *sc_thread;
	bool sc_ready, sc_stop;
};

static int co5300_match(device_t, cfdata_t, void *);
static void co5300_attach(device_t, device_t, void *);
static void co5300_deferred(device_t);
static int co5300_ioctl(void *, void *, u_long, void *, int, struct lwp *);
static paddr_t co5300_mmap(void *, void *, off_t, int);
static void co5300_worker(void *);

CFATTACH_DECL_NEW(cofb, sizeof(struct co5300_softc),
    co5300_match, co5300_attach, NULL, NULL);

static const struct device_compatible_entry co5300_compat[] = {
	{ .compat = "chipone,co5300" },
	DEVICE_COMPAT_EOL
};

static int
co5300_match(device_t parent, cfdata_t match, void *aux)
{
	return spi_compatible_match(aux, match, co5300_compat);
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

/* CO5300 reads turn the shared SIO wire around without releasing chip select. */
static int
co5300_read_reg(struct co5300_softc *sc, uint8_t command, uint8_t *data,
    size_t len)
{
	struct spi_transfer transfer;
	struct spi_chunk header_chunk, data_chunk;
	uint8_t header[4] = { 0x03, 0, command, 0 };

	if (data == NULL || len == 0 || len > INT_MAX)
		return EINVAL;
	spi_transfer_init(&transfer);
	transfer.st_flags |= SPI_XFER_3WIRE;
	spi_chunk_init(&header_chunk, sizeof(header), header, NULL);
	spi_transfer_add(&transfer, &header_chunk);
	spi_chunk_init(&data_chunk, (int)len, NULL, data);
	spi_transfer_add(&transfer, &data_chunk);
	(void)spi_transfer(sc->sc_spi, &transfer);
	spi_wait(&transfer);
	return (transfer.st_flags & SPI_F_ERROR) ? transfer.st_errno : 0;
}

/* Status is diagnostic only: an unsupported read never blocks panel writes. */
static int
co5300_read_status(struct co5300_softc *sc, unsigned int write_speed)
{
	uint8_t id[3] = { 0 }, power = 0, format = 0, brightness = 0;
	int errors[4], error, restore_error;

	error = spi_configure(sc->sc_dev, sc->sc_spi, SPI_MODE_0, 1000000);
	if (error != 0) {
		for (size_t i = 0; i < __arraycount(errors); i++)
			errors[i] = error;
	} else {
		errors[0] = co5300_read_reg(sc, 0x04, id, sizeof(id));
		if (errors[0] == EOPNOTSUPP) {
			for (size_t i = 1; i < __arraycount(errors); i++)
				errors[i] = errors[0];
		} else {
			errors[1] = co5300_read_reg(sc, 0x0a, &power,
			    sizeof(power));
			errors[2] = co5300_read_reg(sc, 0x0c, &format,
			    sizeof(format));
			errors[3] = co5300_read_reg(sc, 0x52, &brightness,
			    sizeof(brightness));
		}
	}

	/* Restore the panel's configured write rate even when reads fail. */
	restore_error = spi_configure(sc->sc_dev, sc->sc_spi, SPI_MODE_0,
	    write_speed);
	aprint_normal_dev(sc->sc_dev,
	    "post-init status: id=%02x:%02x:%02x/error=%d power=%02x/error=%d "
	    "format=%02x/error=%d brightness=%02x/error=%d\n",
	    id[0], id[1], id[2], errors[0], power, errors[1], format,
	    errors[2], brightness, errors[3]);
	if (restore_error != 0)
		aprint_error_dev(sc->sc_dev,
		    "cannot restore write speed after status read: %d\n",
		    restore_error);
	return restore_error;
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

static uint64_t
co5300_fingerprint(const uint8_t *data, size_t len)
{
	uint64_t hash = UINT64_C(14695981039346656037);

	for (size_t i = 0; i < len; i++) {
		hash ^= data[i];
		hash *= UINT64_C(1099511628211);
	}
	return hash;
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
	if (sc->sc_delay_count >= CO5300_DIAG_DELAYS)
		return;
	start_us = (uint64_t)start.tv_sec * 1000000 + start.tv_nsec / 1000;
	end_us = (uint64_t)end.tv_sec * 1000000 + end.tv_nsec / 1000;
	diag = &sc->sc_delays[sc->sc_delay_count++];
	diag->phase = phase;
	diag->command = command;
	diag->requested_ms = ms;
	diag->ticks = ticks;
	diag->elapsed_us = end_us >= start_us ? end_us - start_us : 0;
	diag->cold = was_cold;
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

static void
co5300_to_wire(const uint8_t *source, uint8_t *wire, size_t width)
{
	for (size_t i = 0; i < width; i++) {
		uint16_t pixel;
		memcpy(&pixel, source + i * 2, sizeof(pixel));
		wire[i * 2] = pixel >> 8;
		wire[i * 2 + 1] = pixel;
	}
}

/* Commit the exact snapshot only after all three commands succeed. */
static int
co5300_row(struct co5300_softc *sc, unsigned int y, bool *worked)
{
	uint8_t xwin[4];
	uint8_t ywin[4] = { y >> 8, y, (y + 1) >> 8, y + 1 };
	const size_t pair_bytes = 2 * sc->sc_rowbytes;
	unsigned int x_first = 0, x_last = sc->sc_width - 1;
	unsigned int span_pixels;
	size_t transfer_bytes;
	uint8_t *shadow;
	struct co5300_row_diag diag;
	bool dirty, different, capture_first, capture_nonzero, have_diff = false;
	int error;

	if (worked == NULL)
		return EINVAL;
	*worked = false;
	if ((y & 1) != 0 || y + 1 >= sc->sc_height)
		return EINVAL;
	shadow = sc->sc_shadow + y * sc->sc_rowbytes;
	memcpy(sc->sc_snapshot, (void *)(sc->sc_fb + y * sc->sc_rowbytes),
	    pair_bytes);
	dirty = sc->sc_dirty[y] != 0 || sc->sc_dirty[y + 1] != 0;
	different = memcmp(shadow, sc->sc_snapshot, pair_bytes) != 0;
	if (!dirty && !different)
		return 0;
	memset(&diag, 0, sizeof(diag));
	diag.valid = true;
	diag.y = y;
	diag.rows = 2;
	diag.dirty = dirty;
	diag.different = different;
	mutex_enter(&sc->sc_lock);
	capture_first = !sc->sc_first_row.valid;
	capture_nonzero = !sc->sc_first_nonzero_row.valid;
	mutex_exit(&sc->sc_lock);
	memcpy(diag.raw_first, sc->sc_snapshot, sizeof(diag.raw_first));
	memcpy(diag.raw_last, sc->sc_snapshot + pair_bytes -
	    sizeof(diag.raw_last), sizeof(diag.raw_last));
	for (u_int row = 0; row < 2; row++) {
		for (u_int x = 0; x < sc->sc_width; x++) {
			u_int i = row * sc->sc_width + x;
			uint16_t pixel, previous;
			memcpy(&pixel, sc->sc_snapshot + i * 2, sizeof(pixel));
			memcpy(&previous, shadow + i * 2, sizeof(previous));
			if (!dirty && pixel != previous) {
				if (!have_diff) {
					x_first = x;
					x_last = x;
					have_diff = true;
				} else {
					x_first = MIN(x_first, x);
					x_last = MAX(x_last, x);
				}
			}
			if (pixel != 0) {
				diag.nonzero++;
				if (!diag.sample_valid) {
					diag.sample_valid = true;
					diag.sample_x = x;
					diag.sample_y = y + row;
					diag.sample_raw = pixel;
				}
			}
		}
	}
	if (!dirty && !have_diff)
		return 0;
	if (!dirty) {
		/* CO5300 windows use even-width extents; keep their start even too. */
		x_first &= ~1U;
		x_last |= 1U;
	}
	span_pixels = x_last - x_first + 1;
	transfer_bytes = 2 * span_pixels * 2;
	xwin[0] = x_first >> 8;
	xwin[1] = x_first;
	xwin[2] = x_last >> 8;
	xwin[3] = x_last;
	diag.x = x_first;
	diag.columns = span_pixels;
	mutex_enter(&sc->sc_lock);
	capture_nonzero = diag.nonzero != 0 && capture_nonzero;
	sc->sc_rows_changed += diag.rows;
	mutex_exit(&sc->sc_lock);
	diag.fingerprinted = capture_first || capture_nonzero;
	if (diag.fingerprinted)
		diag.raw_hash = co5300_fingerprint(sc->sc_snapshot,
		    pair_bytes);
	for (u_int row = 0; row < 2; row++)
		co5300_to_wire(sc->sc_snapshot + row * sc->sc_rowbytes +
		    x_first * 2, sc->sc_wire + row * span_pixels * 2,
		    span_pixels);
	if (diag.sample_valid) {
		diag.sample_wire[0] = diag.sample_raw >> 8;
		diag.sample_wire[1] = diag.sample_raw;
	}
	memcpy(diag.wire_first, sc->sc_wire, sizeof(diag.wire_first));
	memcpy(diag.wire_last, sc->sc_wire + transfer_bytes -
	    sizeof(diag.wire_last), sizeof(diag.wire_last));
	if (diag.fingerprinted)
		diag.wire_hash = co5300_fingerprint(sc->sc_wire,
		    transfer_bytes);
	error = co5300_send(sc, 0x02, 0x2a, xwin, sizeof(xwin), 1);
	if (error == 0)
		error = co5300_send(sc, 0x02, 0x2b, ywin, sizeof(ywin), 1);
	if (error == 0)
		error = co5300_send(sc, sc->sc_tx_width == 1 ? 0x02 : 0x32,
		    0x2c, sc->sc_wire, transfer_bytes, sc->sc_tx_width);
	*worked = true;
	if (error == 0) {
		memcpy(shadow, sc->sc_snapshot, pair_bytes);
		sc->sc_dirty[y] = sc->sc_dirty[y + 1] = 0;
	} else {
		sc->sc_dirty[y] = sc->sc_dirty[y + 1] = 1;
	}
	diag.result = error;
	mutex_enter(&sc->sc_lock);
	if (capture_first)
		sc->sc_first_row = diag;
	if (capture_nonzero)
		sc->sc_first_nonzero_row = diag;
	sc->sc_latest_row = diag;
	if (error == 0)
		sc->sc_rows_sent += diag.rows;
	else {
		sc->sc_row_errors += diag.rows;
		sc->sc_last_error = error;
	}
	mutex_exit(&sc->sc_lock);
	return error;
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
co5300_format_row(char *buf, size_t len, const char *name,
    const struct co5300_row_diag *diag)
{
	int n;

	if (!diag->valid) {
		n = snprintf(buf, len, "%s=none", name);
	} else {
		n = snprintf(buf, len,
		    "%s=y%u:nz%u:d%u/x%u:h%u:r%016llx:w%016llx:"
			"x%u+%u:rows%u:p%u@y%u,x%u=%04x/%02x%02x:"
		    "rf%04x,%04x,%04x,%04x:rl%04x,%04x,%04x,%04x:"
		    "wf%02x%02x%02x%02x%02x%02x%02x%02x:"
		    "wl%02x%02x%02x%02x%02x%02x%02x%02x:e%d",
		    name, diag->y, diag->nonzero, diag->dirty, diag->different,
		    diag->fingerprinted,
		    (unsigned long long)diag->raw_hash,
		    (unsigned long long)diag->wire_hash,
		    diag->x, diag->columns,
		    diag->rows, diag->sample_valid, diag->sample_y, diag->sample_x,
		    diag->sample_raw,
		    diag->sample_wire[0], diag->sample_wire[1],
		    diag->raw_first[0], diag->raw_first[1], diag->raw_first[2],
		    diag->raw_first[3], diag->raw_last[0], diag->raw_last[1],
		    diag->raw_last[2], diag->raw_last[3],
		    diag->wire_first[0], diag->wire_first[1], diag->wire_first[2],
		    diag->wire_first[3], diag->wire_first[4], diag->wire_first[5],
		    diag->wire_first[6], diag->wire_first[7],
		    diag->wire_last[0], diag->wire_last[1], diag->wire_last[2],
		    diag->wire_last[3], diag->wire_last[4], diag->wire_last[5],
		    diag->wire_last[6], diag->wire_last[7], diag->result);
	}
	return n < 0 || (size_t)n >= len ? EOVERFLOW : 0;
}

static int
co5300_sysctl_diagnostic(SYSCTLFN_ARGS)
{
	struct co5300_softc *sc = rnode->sysctl_data;
	struct sysctlnode node = *rnode;
	struct co5300_row_diag first, nonzero, latest;
	struct co5300_delay_diag delays[CO5300_DIAG_DELAYS];
	unsigned int delay_count;
	uint32_t changed, sent, errors;
	int last_error;
	char *status, row[384];
	size_t off = 0;
	int error;

	status = kmem_alloc(2048, KM_SLEEP);
	mutex_enter(&sc->sc_lock);
	first = sc->sc_first_row;
	nonzero = sc->sc_first_nonzero_row;
	latest = sc->sc_latest_row;
	delay_count = sc->sc_delay_count;
	memcpy(delays, sc->sc_delays, sizeof(delays));
	changed = sc->sc_rows_changed;
	sent = sc->sc_rows_sent;
	errors = sc->sc_row_errors;
	last_error = sc->sc_last_error;
	mutex_exit(&sc->sc_lock);

	#define CO_APPEND(...) do { \
		if (off >= 2048) { error = EOVERFLOW; goto out; } \
		int n = snprintf(status + off, 2048 - off, __VA_ARGS__); \
		if (n < 0 || (size_t)n >= 2048 - off) { \
			error = EOVERFLOW; goto out; \
		} \
		off += (size_t)n; \
	} while (0)
	CO_APPEND("rows=%u/%u errors=%u last=%d ", sent, changed, errors,
	    last_error);
	if (co5300_format_row(row, sizeof(row), "first", &first) != 0) {
		error = EOVERFLOW; goto out;
	}
	CO_APPEND("%s ", row);
	if (co5300_format_row(row, sizeof(row), "nonzero", &nonzero) != 0) {
		error = EOVERFLOW; goto out;
	}
	CO_APPEND("%s ", row);
	if (co5300_format_row(row, sizeof(row), "latest", &latest) != 0) {
		error = EOVERFLOW; goto out;
	}
	CO_APPEND("%s", row);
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
	kmem_free(status, 2048);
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
		    SYSCTL_DESCR("Bounded framebuffer samples and init delays"),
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

static void
co5300_worker(void *arg)
{
	struct co5300_softc *sc = arg;
	bool reported = false;

	mutex_enter(&sc->sc_lock);
	while (!sc->sc_ready && !sc->sc_stop)
		cv_wait(&sc->sc_cv, &sc->sc_lock);
	while (!sc->sc_stop) {
		unsigned int scan_start = (unsigned int)getticks();
		bool active = false;
		mutex_exit(&sc->sc_lock);
		bool failed = false;
		for (u_int y = 0; y < sc->sc_height; y += 2) {
			bool worked;
			int error = co5300_row(sc, y, &worked);
			active |= worked;
			if (error != 0) {
				failed = true;
				if (!reported)
					aprint_error_dev(sc->sc_dev,
					    "row transfer failed: %d (retrying)\n", error);
				reported = true;
				break;
			}
		}
		if (!failed)
			reported = false;
		mutex_enter(&sc->sc_lock);
		if (!sc->sc_stop) {
			int ticks = failed ? co5300_ticks(1000 / CO5300_RATE) :
			    co5300_scan_ticks(scan_start, active ?
			    CO5300_ACTIVE_RATE : CO5300_RATE);
			(void)cv_timedwait(&sc->sc_cv, &sc->sc_lock,
			    ticks);
		}
	}
	mutex_exit(&sc->sc_lock);
	kthread_exit(0);
}

static void
co5300_attach(device_t parent, device_t self, void *aux)
{
	struct co5300_softc *sc = device_private(self);
	struct spi_attach_args *sa = aux;

	sc->sc_dev = self;
	sc->sc_gen.sc_dev = self;
	sc->sc_spi = sa->sa_handle;
	sc->sc_phandle = sa->sa_cookie;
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
		fdtbus_gpio_write(sc->sc_reset, 1);
			co5300_pause(sc, 10, 'a', 0);
		fdtbus_gpio_write(sc->sc_reset, 0);
			co5300_pause(sc, 150, 'r', 0);
	}
	if ((error = spi_configure(self, sc->sc_spi, SPI_MODE_0, speed)) != 0)
		goto out_reset;
	if (sc->sc_reset == NULL) {
		error = co5300_send(sc, 0x02, 0x01, NULL, 0, 1);
		if (error != 0)
			goto out_reset;
		co5300_pause(sc, 80, 's', 0x01);
	}
	if ((error = co5300_init_sequence(sc, init, initlen)) != 0)
		goto out_reset;
	if ((error = co5300_read_status(sc, speed)) != 0)
		goto out_reset;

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
	sc->sc_snapshot = kmem_alloc(2 * sc->sc_rowbytes, KM_SLEEP);
	sc->sc_wire = kmem_alloc(2 * sc->sc_rowbytes, KM_SLEEP);
	sc->sc_dirty = kmem_alloc(sc->sc_height, KM_SLEEP);
	memset(sc->sc_dirty, 1, sc->sc_height);
	if (!prop_dictionary_set_uint32(props, "width", sc->sc_width) ||
	    !prop_dictionary_set_uint32(props, "height", sc->sc_height) ||
	    !prop_dictionary_set_uint32(props, "depth", 16) ||
	    !prop_dictionary_set_uint32(props, "linebytes", sc->sc_rowbytes) ||
	    !prop_dictionary_set_uint64(props, "address", 0) ||
	    !prop_dictionary_set_uint64(props, "virtual_address", sc->sc_fb) ||
	    !prop_dictionary_set_bool(props, "enable_shadowfb", false) ||
	    !prop_dictionary_set_bool(props, "is_console", false)) {
		error = ENOMEM;
		goto out_mem;
	}
	mutex_init(&sc->sc_lock, MUTEX_DEFAULT, IPL_NONE);
	cv_init(&sc->sc_cv, "co5300");
	error = kthread_create(PRI_NONE, KTHREAD_MPSAFE | KTHREAD_MUSTJOIN,
	    NULL, co5300_worker, sc, &sc->sc_thread, "%s", device_xname(self));
	if (error != 0)
		goto out_lock;
	genfb_init(&sc->sc_gen);
	error = genfb_attach(&sc->sc_gen, &ops);
	if (error != 0) {
		mutex_enter(&sc->sc_lock);
		sc->sc_stop = true;
		cv_signal(&sc->sc_cv);
		mutex_exit(&sc->sc_lock);
		(void)kthread_join(sc->sc_thread);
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
	cv_destroy(&sc->sc_cv);
	mutex_destroy(&sc->sc_lock);
out_mem:
	prop_dictionary_remove(props, "virtual_address");
	kmem_free(sc->sc_dirty, sc->sc_height);
	kmem_free(sc->sc_wire, 2 * sc->sc_rowbytes);
	kmem_free(sc->sc_snapshot, 2 * sc->sc_rowbytes);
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
