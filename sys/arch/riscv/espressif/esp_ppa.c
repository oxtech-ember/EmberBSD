/* $NetBSD$ */
/* SPDX-FileCopyrightText: 2023-2026 Espressif Systems (Shanghai) CO LTD */
/* SPDX-FileCopyrightText: 2026 The EmberBSD Project */
/* SPDX-License-Identifier: Apache-2.0 */
/*
 * ESP32-S31 pixel processing accelerator (PPA) with its 2D DMA, as a pixel
 * processor for the framebuffer drivers.  The registers, the descriptor format
 * and the order of the steps follow ESP-IDF 6.1: components/esp_hal_ppa,
 * esp_hal_dma, esp_driver_ppa, esp_driver_dma and soc/esp32s31/register.
 *
 * Only the blend engine is in use.  A copy goes through the 2D DMA alone.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/bus.h>
#include <sys/condvar.h>
#include <sys/device.h>
#include <sys/intr.h>
#include <sys/kernel.h>
#include <sys/mutex.h>
#include <sys/systm.h>

#include <machine/cpufunc.h>

#include <dev/fdt/fdtvar.h>
#include <dev/fdt/syscon.h>
#include <dev/wscons/wscompositorvar.h>

#include <riscv/espressif/esp_sleepvar.h>

/* Clock and reset, in the hp_sys_clkrst syscon. */
#define	CLKRST_DMA2D_CTRL	0xb0
#define	CLKRST_PPA_CTRL		0xb4
#define	 CLKRST_CLK_EN		__BIT(0)
#define	 CLKRST_RST_EN		__BIT(1)

/* Internal memory of the blocks, in the hp_sys syscon.  It is off at reset. */
#define	SYS_DMA2D_MEM_LP_CTRL	0x210
#define	SYS_PPA_MEM_LP_CTRL	0x29c
#define	 SYS_MEM_LP_MODE	__BITS(1,0)
#define	 SYS_MEM_LP_EN		__BIT(2)
#define	 SYS_MEM_FORCE_CTRL	__BIT(3)

/* 2D DMA.  A transmit channel reads the memory; receive channel 0 writes it. */
#define	DMA2D_OUT(ch, reg)	((ch) * 0x100 + (reg))
#define	DMA2D_IN(reg)		(0x500 + (reg))
#define	 DMA2D_CONF0		0x00
#define	  OUT_CONF0_EOF_MODE	__BIT(1)
#define	  IN_CONF0_MEM_TRANS	__BIT(0)
#define	  CONF0_DESC_BURST	__BIT(2)
#define	  CONF0_BURST_128	__SHIFTIN(4, __BITS(8,6))
#define	  CONF0_NO_MACRO_BLOCK	__SHIFTIN(3, __BITS(10,9))
#define	  CONF0_PAGE_BOUND	__BIT(12)
#define	  CONF0_RST		__BIT(24)
#define	  CONF0_CMD_DISABLE	__BIT(25)
#define	 DMA2D_INT_RAW		0x04
#define	 DMA2D_INT_ENA		0x08
#define	 DMA2D_INT_ST		0x0c
#define	 DMA2D_INT_CLR		0x10
#define	  IN_INT_SUC_EOF	__BIT(1)
#define	  IN_INT_DESC_ERROR	__BIT(3)
#define	  INT_ALL		0x3fff
#define	 DMA2D_LINK_CONF	0x1c
#define	  OUT_LINK_STOP		__BIT(20)
#define	  OUT_LINK_START	__BIT(21)
#define	  IN_LINK_STOP		__BIT(21)
#define	  IN_LINK_START		__BIT(22)
#define	 DMA2D_LINK_ADDR	0x20
#define	 DMA2D_STATE		0x24
#define	  OUT_STATE_RESET_AVAIL	__BIT(24)
#define	  IN_STATE_RESET_AVAIL	__BIT(23)
#define	 DMA2D_OUT_PERI_SEL	0x38
#define	 DMA2D_IN_PERI_SEL	0x3c
#define	  OUT_PERI_BLEND_BG	2
#define	  OUT_PERI_BLEND_FG	3
#define	  OUT_PERI_MEMORY	4
#define	  IN_PERI_BLEND		2
#define	  IN_PERI_MEMORY	3
#define	 DMA2D_OUT_COLOR	0x48
#define	  OUT_COLOR_NONE	(__SHIFTIN(7, __BITS(5,3)) | 2)
#define	 DMA2D_IN_COLOR		0x4c
#define	  IN_COLOR_NONE		(__SHIFTIN(7, __BITS(5,3)) | 1)
#define	DMA2D_RST_CONF		0xa04
#define	 RST_CONF_READ		__BIT(0)
#define	 RST_CONF_WRITE		__BIT(1)
#define	 RST_CONF_CLK_EN	__BIT(2)
#define	DMA2D_OUT_ARB_CONFIG	0xa18
#define	DMA2D_IN_ARB_CONFIG	0xa1c

/* PPA blend engine: input 0 is the background, input 1 the picture on it. */
#define	PPA_BLEND_COLOR_MODE	0x24
#define	 COLOR_MODE_ARGB8888	0
#define	 COLOR_MODE_RGB565	2
#define	 COLOR_MODE_A8		6
#define	 BLEND_BG_MODE(m)	__SHIFTIN(m, __BITS(3,0))
#define	 BLEND_FG_MODE(m)	__SHIFTIN(m, __BITS(7,4))
#define	 BLEND_TX_MODE(m)	__SHIFTIN(m, __BITS(11,8))
#define	PPA_BLEND_BYTE_ORDER	0x2c
#define	PPA_BLEND_TRANS_MODE	0x34
#define	 TRANS_MODE_EN		__BIT(0)
#define	 TRANS_MODE_FILL	__BIT(2)
#define	 TRANS_MODE_UPDATE	__BIT(3)
#define	 TRANS_MODE_RST		__BIT(4)
#define	PPA_BLEND_TX_SIZE	0x3c
#define	 TX_SIZE(w, h)		((w) | (h) << 14)
#define	PPA_BLEND_FIX_ALPHA	0x40
#define	 ALPHA_BG_OPAQUE	(255 | __SHIFTIN(1, __BITS(17,16)))
#define	 ALPHA_FG_FIXED(a)	(__SHIFTIN(a, __BITS(15,8)) | \
				 __SHIFTIN(1, __BITS(19,18)))
#define	 ALPHA_FG_SCALE(a)	(__SHIFTIN(a, __BITS(15,8)) | \
				 __SHIFTIN(2, __BITS(19,18)))
#define	PPA_BLEND_FG_RGB	0x48	/* for a mask; blue is the low byte */
#define	PPA_BLEND_FIX_PIXEL	0x4c
/* A color key range with its limits exchanged matches no pixel. */
#define	PPA_CK_FG_LOW		0x50
#define	PPA_CK_FG_HIGH		0x54
#define	PPA_CK_BG_LOW		0x58
#define	PPA_CK_BG_HIGH		0x5c
#define	PPA_CK_DEFAULT		0x60

/* A descriptor selects a block in a picture.  Sizes are in pixels. */
struct esp_ppa_desc {
	uint32_t	d_block;	/* height, width, flags */
	uint32_t	d_picture;	/* height, width, bytes for each pixel */
	uint32_t	d_origin;
	uint32_t	d_buffer;
	uint32_t	d_next;
	uint32_t	d_pad;		/* the hardware needs 8-byte alignment */
};
#define	DESC_SIZE(w, h)		((h) | (w) << 14)
#define	DESC_2D			__BIT(29)
#define	DESC_EOF		__BIT(30)
#define	DESC_OWNER_DMA		__BIT(31)
#define	DESC_BYTES_1		__SHIFTIN(1, __BITS(31,28))
#define	DESC_BYTES_2		__SHIFTIN(3, __BITS(31,28))
#define	DESC_BYTES_4		__SHIFTIN(5, __BITS(31,28))

enum { DESC_OUT0, DESC_OUT1, DESC_IN, DESC_COUNT };

/* The CPU waits for an operation of this size: a sleep takes longer. */
#define	PPA_POLL_PIXELS		1024
#define	PPA_POLL_US		2000
#define	PPA_RESET_US		1000

struct esp_ppa_softc {
	device_t		sc_dev;
	bus_space_tag_t		sc_bst;
	bus_space_handle_t	sc_ppa, sc_dma;
	bus_dma_tag_t		sc_dmat;
	struct syscon		*sc_clkrst, *sc_sys;
	bus_dma_segment_t	sc_seg;
	bus_dmamap_t		sc_map;
	struct esp_ppa_desc	*sc_desc;
	kmutex_t		sc_lock;	/* one batch at a time */
	bool			sc_running;	/* also without the lock */
	kmutex_t		sc_intr_lock;
	kcondvar_t		sc_cv;
	uint32_t		sc_events;
	struct wscompositor	sc_compositor;
};

#define	PPA_WRITE(sc, reg, val)	\
	bus_space_write_4((sc)->sc_bst, (sc)->sc_ppa, (reg), (val))
#define	DMA_READ(sc, reg)	\
	bus_space_read_4((sc)->sc_bst, (sc)->sc_dma, (reg))
#define	DMA_WRITE(sc, reg, val)	\
	bus_space_write_4((sc)->sc_bst, (sc)->sc_dma, (reg), (val))

static const struct device_compatible_entry esp_ppa_compat[] = {
	{ .compat = "espressif,esp32s31-ppa" },
	DEVICE_COMPAT_EOL
};

static int
esp_ppa_intr(void *arg)
{
	struct esp_ppa_softc * const sc = arg;
	uint32_t events;

	mutex_enter(&sc->sc_intr_lock);
	events = DMA_READ(sc, DMA2D_IN(DMA2D_INT_ST));
	if (events != 0) {
		DMA_WRITE(sc, DMA2D_IN(DMA2D_INT_CLR), events);
		sc->sc_events |= events;
		cv_signal(&sc->sc_cv);
	}
	mutex_exit(&sc->sc_intr_lock);
	return events != 0;
}

static void
esp_ppa_reset(struct esp_ppa_softc *sc)
{
	static const bus_size_t regs[] = { CLKRST_DMA2D_CTRL, CLKRST_PPA_CTRL };

	syscon_lock(sc->sc_clkrst);
	for (size_t i = 0; i < __arraycount(regs); i++) {
		const uint32_t val = (syscon_read_4(sc->sc_clkrst, regs[i]) |
		    CLKRST_CLK_EN) & ~CLKRST_RST_EN;

		syscon_write_4(sc->sc_clkrst, regs[i], val);
		syscon_write_4(sc->sc_clkrst, regs[i], val | CLKRST_RST_EN);
		syscon_write_4(sc->sc_clkrst, regs[i], val);
	}
	syscon_unlock(sc->sc_clkrst);

	DMA_WRITE(sc, DMA2D_RST_CONF,
	    RST_CONF_CLK_EN | RST_CONF_READ | RST_CONF_WRITE);
	DMA_WRITE(sc, DMA2D_RST_CONF, RST_CONF_CLK_EN);
	DMA_WRITE(sc, DMA2D_OUT_ARB_CONFIG, 0);
	DMA_WRITE(sc, DMA2D_IN_ARB_CONFIG, 0);
	DMA_WRITE(sc, DMA2D_IN(DMA2D_INT_ENA), 0);
	DMA_WRITE(sc, DMA2D_IN(DMA2D_INT_CLR), INT_ALL);

	PPA_WRITE(sc, PPA_BLEND_BYTE_ORDER, 0);
	PPA_WRITE(sc, PPA_CK_FG_LOW, 0xffffff);
	PPA_WRITE(sc, PPA_CK_FG_HIGH, 0);
	PPA_WRITE(sc, PPA_CK_BG_LOW, 0xffffff);
	PPA_WRITE(sc, PPA_CK_BG_HIGH, 0);
	PPA_WRITE(sc, PPA_CK_DEFAULT, 0);
}

/* Stop a channel and reset it, then set it up for one descriptor. */
static int
esp_ppa_channel(struct esp_ppa_softc *sc, bus_size_t base, bool receive,
    uint32_t peri, unsigned int desc)
{
	const uint32_t avail = receive ? IN_STATE_RESET_AVAIL :
	    OUT_STATE_RESET_AVAIL;
	uint32_t conf = CONF0_DESC_BURST | CONF0_BURST_128 |
	    CONF0_NO_MACRO_BLOCK | CONF0_PAGE_BOUND;

	if (!receive)
		conf |= OUT_CONF0_EOF_MODE;
	else if (peri == IN_PERI_MEMORY)
		conf |= IN_CONF0_MEM_TRANS;
	DMA_WRITE(sc, base + DMA2D_LINK_CONF,
	    receive ? IN_LINK_STOP : OUT_LINK_STOP);
	DMA_WRITE(sc, base + DMA2D_CONF0, conf | CONF0_CMD_DISABLE);
	for (unsigned int us = 0;
	    (DMA_READ(sc, base + DMA2D_STATE) & avail) == 0; us++) {
		if (us == PPA_RESET_US)
			return ETIMEDOUT;
		delay(1);
	}
	DMA_WRITE(sc, base + DMA2D_CONF0,
	    conf | CONF0_CMD_DISABLE | CONF0_RST);
	DMA_WRITE(sc, base + DMA2D_CONF0, conf | CONF0_CMD_DISABLE);
	DMA_WRITE(sc, base + DMA2D_CONF0, conf);
	DMA_WRITE(sc, base + (receive ? DMA2D_IN_PERI_SEL :
	    DMA2D_OUT_PERI_SEL), peri);
	DMA_WRITE(sc, base + (receive ? DMA2D_IN_COLOR : DMA2D_OUT_COLOR),
	    receive ? IN_COLOR_NONE : OUT_COLOR_NONE);
	DMA_WRITE(sc, base + DMA2D_INT_ENA, 0);
	DMA_WRITE(sc, base + DMA2D_INT_CLR, INT_ALL);
	DMA_WRITE(sc, base + DMA2D_LINK_ADDR,
	    sc->sc_map->dm_segs[0].ds_addr + desc * sizeof(*sc->sc_desc));
	return 0;
}

static void
esp_ppa_describe(struct esp_ppa_softc *sc, unsigned int desc,
    const struct wscompositor_op *op, paddr_t pa, uint32_t pitch,
    uint32_t bytes)
{

	sc->sc_desc[desc] = (struct esp_ppa_desc){
		.d_block = DESC_SIZE(op->width, op->height) |
		    DESC_2D | DESC_EOF | DESC_OWNER_DMA,
		.d_picture = DESC_SIZE(pitch, op->height) | bytes,
		.d_buffer = pa,
	};
}

/* Wait for the last pixel in memory. */
static int
esp_ppa_wait(struct esp_ppa_softc *sc, bool poll)
{
	const uint32_t mask = IN_INT_SUC_EOF | IN_INT_DESC_ERROR;
	uint32_t events = 0;

	if (poll) {
		for (unsigned int us = 0; us < PPA_POLL_US; us++) {
			events = DMA_READ(sc, DMA2D_IN(DMA2D_INT_RAW)) & mask;
			if (events != 0)
				break;
			delay(1);
		}
	} else {
		const int deadline = getticks() + MAX(hz / 5, 2);

		mutex_enter(&sc->sc_intr_lock);
		while (sc->sc_events == 0) {
			const int left = deadline - getticks();

			if (left <= 0)
				break;
			(void)cv_timedwait(&sc->sc_cv, &sc->sc_intr_lock, left);
		}
		events = sc->sc_events;
		mutex_exit(&sc->sc_intr_lock);
	}
	if (events == 0)
		return ETIMEDOUT;
	return (events & IN_INT_DESC_ERROR) != 0 ? EIO : 0;
}

/* The engine converts a pixel to the output format by dropping low bits. */
static uint32_t
esp_ppa_argb8888(uint32_t color)
{

	return __BITS(31,24) | __SHIFTOUT(color, __BITS(15,11)) << 19 |
	    __SHIFTOUT(color, __BITS(10,5)) << 10 |
	    __SHIFTOUT(color, __BITS(4,0)) << 3;
}

/* The same color with 8 bits for each channel, as the engine makes it. */
static uint32_t
esp_ppa_rgb888(uint32_t color)
{
	const uint32_t r = __SHIFTOUT(color, __BITS(15,11));
	const uint32_t g = __SHIFTOUT(color, __BITS(10,5));
	const uint32_t b = __SHIFTOUT(color, __BITS(4,0));

	return (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 |
	    (b << 3 | b >> 2);
}

static int
esp_ppa_do(struct esp_ppa_softc *sc, const struct wscompositor_op *op)
{
	const bool copy = op->op == WSCOMPOSE_COPY;
	const bool blend = !copy && op->op != WSCOMPOSE_FILL;
	const bool poll = op->width * op->height <= PPA_POLL_PIXELS;
	const uint32_t mode = TRANS_MODE_EN | (blend ? 0 : TRANS_MODE_FILL);
	int error;

	if (blend && op->opacity == 0)
		return 0;

	if (blend) {
		esp_ppa_describe(sc, DESC_OUT0, op, op->dst, op->dst_pitch,
		    DESC_BYTES_2);
		esp_ppa_describe(sc, DESC_OUT1, op, op->src, op->src_pitch,
		    op->op == WSCOMPOSE_BLEND ? DESC_BYTES_4 :
		    op->op == WSCOMPOSE_MASK ? DESC_BYTES_1 : DESC_BYTES_2);
	} else if (copy)
		esp_ppa_describe(sc, DESC_OUT0, op, op->src, op->src_pitch,
		    DESC_BYTES_2);
	esp_ppa_describe(sc, DESC_IN, op, op->dst, op->dst_pitch, DESC_BYTES_2);
	bus_dmamap_sync(sc->sc_dmat, sc->sc_map, 0,
	    DESC_COUNT * sizeof(*sc->sc_desc), BUS_DMASYNC_PREWRITE);

	error = 0;
	if (blend || copy)
		error = esp_ppa_channel(sc, DMA2D_OUT(0, 0), false,
		    blend ? OUT_PERI_BLEND_BG : OUT_PERI_MEMORY, DESC_OUT0);
	if (error == 0 && blend)
		error = esp_ppa_channel(sc, DMA2D_OUT(1, 0), false,
		    OUT_PERI_BLEND_FG, DESC_OUT1);
	if (error == 0)
		error = esp_ppa_channel(sc, DMA2D_IN(0), true,
		    copy ? IN_PERI_MEMORY : IN_PERI_BLEND, DESC_IN);
	if (error)
		goto out;

	/*
	 * The engine takes the first pixels as soon as the DMA has them, so it
	 * must have its settings before.
	 */
	if (!copy) {
		uint32_t alpha = ALPHA_BG_OPAQUE;
		uint32_t source = COLOR_MODE_ARGB8888;

		PPA_WRITE(sc, PPA_BLEND_TRANS_MODE, TRANS_MODE_RST);
		PPA_WRITE(sc, PPA_BLEND_TRANS_MODE, 0);
		if (op->op == WSCOMPOSE_MASK) {
			source = COLOR_MODE_A8;
			PPA_WRITE(sc, PPA_BLEND_FG_RGB,
			    esp_ppa_rgb888(op->color));
		}
		/* The scale is in 1/256.  Without it, 255 is fully opaque. */
		if (op->op == WSCOMPOSE_BLEND_RGB565) {
			source = COLOR_MODE_RGB565;
			alpha |= ALPHA_FG_FIXED(op->opacity);
		} else if (op->opacity != 255)
			alpha |= ALPHA_FG_SCALE(op->opacity +
			    (op->opacity >> 7));
		PPA_WRITE(sc, PPA_BLEND_COLOR_MODE,
		    BLEND_BG_MODE(COLOR_MODE_RGB565) |
		    BLEND_FG_MODE(source) |
		    BLEND_TX_MODE(COLOR_MODE_RGB565));
		PPA_WRITE(sc, PPA_BLEND_FIX_ALPHA, alpha);
		PPA_WRITE(sc, PPA_BLEND_FIX_PIXEL,
		    esp_ppa_argb8888(op->color));
		PPA_WRITE(sc, PPA_BLEND_TX_SIZE, TX_SIZE(op->width, op->height));
		PPA_WRITE(sc, PPA_BLEND_TRANS_MODE, mode);
	}

	sc->sc_events = 0;
	if (!poll)
		DMA_WRITE(sc, DMA2D_IN(DMA2D_INT_ENA),
		    IN_INT_SUC_EOF | IN_INT_DESC_ERROR);
	if (blend || copy)
		DMA_WRITE(sc, DMA2D_OUT(0, DMA2D_LINK_CONF), OUT_LINK_START);
	if (blend)
		DMA_WRITE(sc, DMA2D_OUT(1, DMA2D_LINK_CONF), OUT_LINK_START);
	DMA_WRITE(sc, DMA2D_IN(DMA2D_LINK_CONF), IN_LINK_START);
	/* The engine must be on before the update, or it only copies. */
	if (!copy)
		PPA_WRITE(sc, PPA_BLEND_TRANS_MODE, mode | TRANS_MODE_UPDATE);
	error = esp_ppa_wait(sc, poll);
out:
	DMA_WRITE(sc, DMA2D_IN(DMA2D_INT_ENA), 0);
	if (error) {
		aprint_error_dev(sc->sc_dev,
		    "operation %u, %ux%u pixels failed: %d (events %#x)\n",
		    op->op, op->width, op->height, error,
		    DMA_READ(sc, DMA2D_IN(DMA2D_INT_RAW)));
		esp_ppa_reset(sc);
	}
	return error;
}

/*
 * Write back and invalidate the data cache for a rectangle, before the DMA and
 * after it.  A write-back in the second call has nothing to write, unless a
 * program writes between the rows meanwhile, and does not lose these pixels.
 */
static void
esp_ppa_sync(paddr_t pa, uint32_t pitch, const struct wscompositor_op *op,
    unsigned int bytes)
{

	(*cpu_sdcache_wbinv_range)(0, pa,
	    ((op->height - 1) * pitch + op->width) * bytes);
}

static int
esp_ppa_run(void *cookie, const struct wscompositor_op *ops, size_t count)
{
	struct esp_ppa_softc * const sc = cookie;
	int error = 0;
	size_t i;

	mutex_enter(&sc->sc_lock);
	sc->sc_running = true;
	for (i = 0; i < count; i++) {
		const unsigned int bytes = wscompositor_source_bytes(ops[i].op);

		if (bytes != 0)
			esp_ppa_sync(ops[i].src, ops[i].src_pitch, &ops[i],
			    bytes);
		esp_ppa_sync(ops[i].dst, ops[i].dst_pitch, &ops[i], 2);
	}
	for (i = 0; i < count && error == 0; i++)
		error = esp_ppa_do(sc, &ops[i]);
	for (i = 0; i < count; i++)
		esp_ppa_sync(ops[i].dst, ops[i].dst_pitch, &ops[i], 2);
	sc->sc_running = false;
	mutex_exit(&sc->sc_lock);
	return error;
}

static int
esp_ppa_alloc_desc(struct esp_ppa_softc *sc)
{
	const bus_size_t size = DESC_COUNT * sizeof(*sc->sc_desc);
	void *kva;
	int error, nsegs;

	error = bus_dmamem_alloc(sc->sc_dmat, size, PAGE_SIZE, 0, &sc->sc_seg,
	    1, &nsegs, BUS_DMA_WAITOK);
	if (error)
		return error;
	error = bus_dmamem_map(sc->sc_dmat, &sc->sc_seg, nsegs, size, &kva,
	    BUS_DMA_WAITOK | BUS_DMA_COHERENT);
	if (error)
		goto free;
	error = bus_dmamap_create(sc->sc_dmat, size, 1, size, 0,
	    BUS_DMA_WAITOK, &sc->sc_map);
	if (error)
		goto unmap;
	error = bus_dmamap_load(sc->sc_dmat, sc->sc_map, kva, size, NULL,
	    BUS_DMA_WAITOK);
	if (error)
		goto destroy;
	sc->sc_desc = kva;
	return 0;

destroy:
	bus_dmamap_destroy(sc->sc_dmat, sc->sc_map);
unmap:
	bus_dmamem_unmap(sc->sc_dmat, kva, size);
free:
	bus_dmamem_free(sc->sc_dmat, &sc->sc_seg, nsegs);
	return error;
}

static int
esp_ppa_match(device_t parent, cfdata_t match, void *aux)
{
	const struct fdt_attach_args * const faa = aux;

	return of_compatible_match(faa->faa_phandle, esp_ppa_compat);
}

static struct esp_ppa_softc *esp_ppa_sc;

static void
esp_ppa_attach(device_t parent, device_t self, void *aux)
{
	static const bus_size_t mem[] = {
		SYS_DMA2D_MEM_LP_CTRL, SYS_PPA_MEM_LP_CTRL
	};
	struct esp_ppa_softc * const sc = device_private(self);
	const struct fdt_attach_args * const faa = aux;
	const int phandle = faa->faa_phandle;
	bus_addr_t addr;
	bus_size_t size;
	int error;

	sc->sc_dev = self;
	sc->sc_bst = faa->faa_bst;
	sc->sc_dmat = faa->faa_dmat;
	sc->sc_clkrst = fdtbus_syscon_acquire(phandle, "espressif,syscon");
	sc->sc_sys = fdtbus_syscon_acquire(phandle, "espressif,system");
	if (sc->sc_clkrst == NULL || sc->sc_sys == NULL ||
	    fdtbus_get_reg_byname(phandle, "ppa", &addr, &size) != 0 ||
	    bus_space_map(sc->sc_bst, addr, size, 0, &sc->sc_ppa) != 0 ||
	    fdtbus_get_reg_byname(phandle, "dma2d", &addr, &size) != 0 ||
	    bus_space_map(sc->sc_bst, addr, size, 0, &sc->sc_dma) != 0) {
		aprint_error(": missing registers or system controllers\n");
		return;
	}
	error = esp_ppa_alloc_desc(sc);
	if (error) {
		aprint_error(": cannot allocate descriptors: %d\n", error);
		return;
	}
	mutex_init(&sc->sc_lock, MUTEX_DEFAULT, IPL_NONE);
	mutex_init(&sc->sc_intr_lock, MUTEX_DEFAULT, IPL_VM);
	cv_init(&sc->sc_cv, "espppa");
	esp_ppa_sc = sc;

	syscon_lock(sc->sc_sys);
	for (size_t i = 0; i < __arraycount(mem); i++) {
		const uint32_t val = syscon_read_4(sc->sc_sys, mem[i]);

		syscon_write_4(sc->sc_sys, mem[i], (val & ~(SYS_MEM_LP_MODE |
		    SYS_MEM_LP_EN)) | SYS_MEM_FORCE_CTRL);
	}
	syscon_unlock(sc->sc_sys);
	esp_ppa_reset(sc);

	aprint_naive("\n");
	aprint_normal(": pixel processor, 2D DMA\n");
	if (fdtbus_intr_establish_xname(phandle, 0, IPL_VM, FDT_INTR_MPSAFE,
	    esp_ppa_intr, sc, device_xname(self)) == NULL) {
		aprint_error_dev(self, "cannot establish the interrupt\n");
		return;
	}
	sc->sc_compositor = (struct wscompositor){
		.wc_cookie = sc, .wc_run = esp_ppa_run,
	};
	error = wscompositor_register(&sc->sc_compositor);
	if (error)
		aprint_error_dev(self, "cannot register: %d\n", error);
}

bool
esp_ppa_active(void)
{

	return esp_ppa_sc != NULL && esp_ppa_sc->sc_running;
}

CFATTACH_DECL_NEW(espppa, sizeof(struct esp_ppa_softc),
    esp_ppa_match, esp_ppa_attach, NULL, NULL);
