/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD, AI-assisted. Native DMA allocation and retention.
 * Uses the existing EmberBSD bus_dma lifecycle. No vendor code is copied.
 */
#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");
#include <sys/param.h>
#include <sys/bus.h>
#include <sys/kmem.h>
#include <sys/systm.h>
#include <arm/sunxi/sun60i_a733_de352_dma.h>

#define DE352_DMA_PAGE 4096
#define DE352_DMA_LIMIT (UINT64_C(1) << 32)
#define DE352_DMA_QUEUE_BYTES 4096
#define DE352_DMA_PAYLOAD_OFFSET 256

static void
de352_buffer_free(bus_dma_tag_t tag, struct sun60i_a733_de352_buffer *b)
{
	if (b->loaded)
		bus_dmamap_unload(tag, b->map);
	if (b->map != NULL)
		bus_dmamap_destroy(tag, b->map);
	if (b->cpu != NULL)
		bus_dmamem_unmap(tag, b->cpu, b->bytes);
	if (b->nsegments != 0)
		bus_dmamem_free(tag, &b->segment, b->nsegments);
	memset(b, 0, sizeof(*b));
}

static int
de352_buffer_alloc(bus_dma_tag_t tag, size_t bytes, size_t alignment, int flags,
    struct sun60i_a733_de352_buffer *b)
{
	int error;

	b->bytes = bytes;
	error = bus_dmamem_alloc(tag, bytes, alignment, 0, &b->segment,
	    1, &b->nsegments, flags);
	if (error != 0) {
		b->nsegments = 0;
		return error;
	}
	if (b->nsegments != 1) {
		error = EINVAL;
		goto fail;
	}
	error = bus_dmamem_map(tag, &b->segment, 1, bytes, &b->cpu,
	    flags);
	if (error != 0) {
		b->cpu = NULL;
		goto fail;
	}
	error = bus_dmamap_create(tag, bytes, 1, bytes, 0, flags,
	    &b->map);
	if (error != 0) {
		b->map = NULL;
		goto fail;
	}
	error = bus_dmamap_load(tag, b->map, b->cpu, bytes, NULL,
	    flags);
	if (error != 0)
		goto fail;
	b->loaded = true;
	if (b->map->dm_nsegs != 1 || b->map->dm_segs[0].ds_len != bytes) {
		error = EINVAL;
		goto fail;
	}
	b->address = b->map->dm_segs[0].ds_addr;
	if ((b->address & (alignment - 1)) != 0 ||
	    b->address >= DE352_DMA_LIMIT || bytes > DE352_DMA_LIMIT - b->address) {
		error = ERANGE;
		goto fail;
	}
	memset(b->cpu, 0, bytes);
	return 0;
fail:
	de352_buffer_free(tag, b);
	return error;
}

static void
de352_put32(uint8_t *p, uint32_t value)
{
	for (u_int i = 0; i < 4; i++)
		p[i] = (uint8_t)(value >> (8 * i));
}

int
sun60i_a733_de352_dma_destroy(struct sun60i_a733_de352_dma *m)
{
	if (m == NULL)
		return EINVAL;
	if (m->published)
		return EBUSY;
	de352_buffer_free(m->tag, &m->queue);
	if (!m->external_pixels)
		de352_buffer_free(m->tag, &m->pixels);
	bus_dmatag_destroy(m->tag);
	kmem_free(m, sizeof(*m));
	return 0;
}

static int
de352_queue_encode(struct sun60i_a733_de352_dma *m)
{
	uint8_t * const cpu = m->queue.cpu;
	const uint32_t *words = m->words;
	uint32_t offset = DE352_DMA_PAYLOAD_OFFSET;

	CTASSERT(A733_DE352_LIST_BYTES <= DE352_DMA_PAYLOAD_OFFSET);
	for (u_int i = 0; i < A733_DE352_BLOCKS; i++) {
		const struct sun60i_a733_de352_block *b =
		    &sun60i_a733_de352_blocks[i];
		const struct sun60i_a733_de352_rcq_block block = {
			.dma = m->queue.address + offset,
			.bytes = b->words * 4, .destination = b->reg,
			.dirty = true
		};
		int error;

		for (u_int word = 0; word < b->words; word++)
			de352_put32(cpu + offset + word * 4, *words++);
		error = sun60i_a733_de352_rcq_encode(&block,
		    cpu + i * A733_DE352_RCQ_DESCRIPTOR_BYTES);
		if (error != 0)
			return error;
		/* Each payload starts on a 32-byte boundary. */
		offset = roundup(offset + block.bytes, 32);
	}
	KASSERT(words == &m->words[A733_DE352_WORDS]);
	KASSERT(offset <= DE352_DMA_QUEUE_BYTES);
	return 0;
}

int
sun60i_a733_de352_dma_prepare(bus_dma_tag_t parent, uint32_t width,
    uint32_t height, struct sun60i_a733_de352_dma **out)
{
	static const uint32_t colors[] = {
		0x00ffffff, 0x00ffff00, 0x0000ffff, 0x0000ff00,
		0x00ff00ff, 0x00ff0000, 0x000000ff, 0x00000000
	};
	struct sun60i_a733_de352_dma *m;
	struct sun60i_a733_de352_rgb rgb;
	uint8_t *p;
	size_t bytes;
	int error;

	if (parent == NULL || out == NULL || width == 0 || width > 1920 ||
	    height == 0 || height > 1080)
		return EINVAL;
	m = kmem_zalloc(sizeof(*m), KM_SLEEP);
	m->width = width;
	m->height = height;
	m->pitch = (width * 4 + 63) & ~UINT32_C(63);
	bytes = ((size_t)m->pitch * height + DE352_DMA_PAGE - 1) &
	    ~(size_t)(DE352_DMA_PAGE - 1);
	error = bus_dmatag_subregion(parent, 0, DE352_DMA_LIMIT - 1,
	    &m->tag, BUS_DMA_WAITOK);
	if (error != 0) {
		kmem_free(m, sizeof(*m));
		return error;
	}
	m->pixel_tag = m->tag;
	error = de352_buffer_alloc(m->tag, bytes, DE352_DMA_PAGE, BUS_DMA_WAITOK,
	    &m->pixels);
	if (error != 0)
		goto fail;
	error = de352_buffer_alloc(m->tag, DE352_DMA_QUEUE_BYTES,
	    DE352_DMA_PAGE, BUS_DMA_WAITOK,
	    &m->queue);
	if (error != 0)
		goto fail;
	if (m->pixels.address < m->queue.address + m->queue.bytes &&
	    m->queue.address < m->pixels.address + m->pixels.bytes) {
		error = EEXIST;
		goto fail;
	}
	rgb = (struct sun60i_a733_de352_rgb) {
		.width = width, .height = height, .pitch = m->pitch,
		.dma = m->pixels.address, .mapped_bytes = m->pixels.bytes
	};
	error = sun60i_a733_de352_rgb_encode(&rgb, &m->layer);
	if (error != 0)
		goto fail;
	sun60i_a733_de352_rgb_list(&m->layer, width, height, m->words);
	for (uint32_t y = 0; y < height; y++) {
		p = (uint8_t *)m->pixels.cpu + (size_t)y * m->pitch;
		for (uint32_t x = 0; x < width; x++)
			de352_put32(p + x * 4, colors[(x * 8) / width]);
	}
	error = de352_queue_encode(m);
	if (error != 0)
		goto fail;
	*out = m;
	return 0;
fail:
	(void)sun60i_a733_de352_dma_destroy(m);
	return error;
}

int
sun60i_a733_de352_dma_delta(struct sun60i_a733_de352_dma *m,
    const struct sun60i_a733_de352_dma *loaded)
{
	u_int first = 0;

	if (m == NULL || loaded == NULL || !m->queue.loaded)
		return EINVAL;
	if (m->published)
		return EBUSY;
	for (u_int i = 0; i < A733_DE352_BLOCKS; i++) {
		const u_int words = sun60i_a733_de352_blocks[i].words;
		const bool dirty = i < 2 || memcmp(&m->words[first],
		    &loaded->words[first], words * sizeof(m->words[0])) != 0;

		/* Word 2 of a descriptor holds the dirty flag. */
		de352_put32((uint8_t *)m->queue.cpu +
		    i * A733_DE352_RCQ_DESCRIPTOR_BYTES + 8, dirty);
		first += words;
	}
	return 0;
}

int
sun60i_a733_de352_dma_publish(struct sun60i_a733_de352_dma *m)
{
	if (m == NULL || (!m->disabled && !m->pixels.loaded) || !m->queue.loaded)
		return EINVAL;
	if (m->published)
		return EBUSY;
	if (!m->disabled)
		bus_dmamap_sync(m->pixel_tag, m->pixels.map, 0, m->pixels.bytes,
		    BUS_DMASYNC_PREWRITE);
	bus_dmamap_sync(m->tag, m->queue.map, 0, m->queue.bytes,
	    BUS_DMASYNC_PREWRITE);
	m->synchronized = true;
	/* No later error authorizes freeing either map. */
	m->published = true;
	return 0;
}

static int
de352_dma_prepare_map(bus_dma_tag_t parent, bus_dmamap_t map,
    size_t bytes, uint32_t width, uint32_t height, uint32_t pitch,
    const struct sun60i_a733_de352_video *video, bool disabled,
    struct sun60i_a733_de352_dma **out)
{
	struct sun60i_a733_de352_dma *m;
	struct sun60i_a733_de352_rgb_words words = { 0 };
	struct sun60i_a733_de352_rgb rgb;
	uint32_t *list;
	uint64_t address = 0;
	const bool yuv = video != NULL && video->matrix != A733_DE352_RGB;
	int error = 0;

	if (parent == NULL || out == NULL)
		return EINVAL;
	if (!disabled) {
		if (map == NULL || bytes == 0 ||
		    width == 0 || width > 1920 || height == 0 ||
		    height > (yuv ? 1088 : 1080) ||
		    map->dm_nsegs != 1 || bytes > map->dm_mapsize ||
		    bytes > map->dm_segs[0].ds_len)
			return EINVAL;
		address = map->dm_segs[0].ds_addr;
		if (address >= DE352_DMA_LIMIT || bytes > DE352_DMA_LIMIT - address)
			return ERANGE;
		rgb = (struct sun60i_a733_de352_rgb) {
			.width = width, .height = height, .pitch = pitch,
			.dma = address, .mapped_bytes = bytes
		};
	} else if (width == 0 || height == 0)
		return EINVAL;
	/* The caller prepares the unpublished list in sleepable context. */
	m = kmem_zalloc(sizeof(*m), KM_SLEEP);
	list = m->words;
	if (disabled)
		sun60i_a733_de352_rgb_list(NULL, width, height, list);
	else if (yuv)
		error = sun60i_a733_de352_video_list(&rgb, video, list);
	else {
		error = sun60i_a733_de352_rgb_encode(&rgb, &words);
		if (error == 0)
			sun60i_a733_de352_rgb_list(&words, width, height, list);
	}
	if (error != 0) {
		kmem_free(m, sizeof(*m));
		return error;
	}
	error = bus_dmatag_subregion(parent, 0, DE352_DMA_LIMIT - 1,
	    &m->tag, BUS_DMA_WAITOK);
	if (error != 0) {
		kmem_free(m, sizeof(*m));
		return error;
	}
	m->external_pixels = true;
	m->disabled = disabled;
	m->video = yuv;
	m->pixel_tag = parent;
	m->pixels.map = map;
	m->pixels.bytes = bytes;
	m->pixels.address = address;
	m->pixels.loaded = !disabled;
	m->width = width;
	m->height = height;
	m->pitch = pitch;
	m->layer = words;
	error = de352_buffer_alloc(m->tag, DE352_DMA_QUEUE_BYTES,
	    DE352_DMA_PAGE, BUS_DMA_WAITOK,
	    &m->queue);
	if (error != 0)
		goto fail;
	if (!disabled && address < m->queue.address + m->queue.bytes &&
	    m->queue.address < address + bytes) {
		error = EEXIST;
		goto fail;
	}
	error = de352_queue_encode(m);
	if (error != 0)
		goto fail;
	*out = m;
	return 0;
fail:
	(void)sun60i_a733_de352_dma_destroy(m);
	return error;
}

int
sun60i_a733_de352_dma_prepare_map(bus_dma_tag_t parent, bus_dmamap_t map,
    size_t bytes, uint32_t width, uint32_t height, uint32_t pitch,
    const struct sun60i_a733_de352_video *video,
    struct sun60i_a733_de352_dma **out)
{
	return de352_dma_prepare_map(parent, map, bytes, width, height, pitch,
	    video, false, out);
}

int
sun60i_a733_de352_dma_prepare_disabled(bus_dma_tag_t parent,
    uint32_t width, uint32_t height, struct sun60i_a733_de352_dma **out)
{
	return de352_dma_prepare_map(parent, NULL, 0, width, height, 0, NULL, true,
	    out);
}

int
sun60i_a733_de352_dma_retire(struct sun60i_a733_de352_dma *m)
{
	if (m == NULL || !m->external_pixels || !m->published || !m->synchronized)
		return EINVAL;
	/* The native coordinator owns the completion proof and pixel lifetime. */
	if (!m->disabled)
		bus_dmamap_sync(m->pixel_tag, m->pixels.map, 0, m->pixels.bytes,
		    BUS_DMASYNC_POSTWRITE);
	bus_dmamap_sync(m->tag, m->queue.map, 0, m->queue.bytes,
	    BUS_DMASYNC_POSTWRITE);
	m->published = false;
	return sun60i_a733_de352_dma_destroy(m);
}

/* A zero V2 directory grants no translated page. It is not a DMA map. */
int
sun60i_a733_de352_guard_prepare(bus_dma_tag_t parent,
    struct sun60i_a733_de352_guard **out)
{
	struct sun60i_a733_de352_guard *g;
	int error;

	if (parent == NULL || out == NULL)
		return EINVAL;
	g = kmem_zalloc(sizeof(*g), KM_SLEEP);
	error = bus_dmatag_subregion(parent, 0, DE352_DMA_LIMIT - 1,
	    &g->tag, BUS_DMA_WAITOK);
	if (error != 0) {
		kmem_free(g, sizeof(*g));
		return error;
	}
	error = de352_buffer_alloc(g->tag, 16384, 16384, BUS_DMA_WAITOK,
	    &g->directory);
	if (error != 0) {
		bus_dmatag_destroy(g->tag);
		kmem_free(g, sizeof(*g));
		return error;
	}
	*out = g;
	return 0;
}

int
sun60i_a733_de352_guard_publish(struct sun60i_a733_de352_guard *g)
{
	if (g == NULL || !g->directory.loaded || g->published)
		return EINVAL;
	bus_dmamap_sync(g->tag, g->directory.map, 0, g->directory.bytes,
	    BUS_DMASYNC_PREWRITE);
	/* Retain before any operation that can make the table observable. */
	g->published = true;
	return 0;
}

int
sun60i_a733_de352_guard_destroy(struct sun60i_a733_de352_guard *g)
{
	if (g == NULL)
		return EINVAL;
	if (g->published)
		return EBUSY;
	de352_buffer_free(g->tag, &g->directory);
	bus_dmatag_destroy(g->tag);
	kmem_free(g, sizeof(*g));
	return 0;
}
