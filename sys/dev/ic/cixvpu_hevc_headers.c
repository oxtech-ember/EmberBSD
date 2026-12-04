/* SPDX-License-Identifier: BSD-2-Clause */
#ifdef _KERNEL
#include <sys/param.h>
#include <sys/errno.h>
#include <sys/systm.h>
#else
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>
#include <string.h>
#endif
#include <dev/ic/cixvpu_hevc_headers.h>

enum { VPS = 32, SPS, PPS, AUD };
static const unsigned int first_id[] = { 0, 16, 32 };

struct rbsp {
	const uint8_t *p, *end;
	uint8_t byte, left, zeros;
};

static int
bits(struct rbsp *r, unsigned int count, unsigned int *out)
{
	unsigned int value = 0;
	while (count--) {
		if (!r->left) {
			if (r->zeros == 2 && r->p < r->end && *r->p == 3) {
				r->p++;
				if (r->p == r->end || *r->p > 3)
					return EPROTO;
				r->zeros = 0;
			}
			if (r->p == r->end)
				return EPROTO;
			r->byte = *r->p++;
			if (r->byte != 0)
				r->zeros = 0;
			else if (r->zeros < 2)
				r->zeros++;
			r->left = 8;
		}
		value = (value << 1) | ((r->byte >> --r->left) & 1);
	}
	*out = value;
	return 0;
}

/* All identifiers of interest fit in six bits. */
static int
read_id(struct rbsp *r, unsigned int max, unsigned int *out)
{
	unsigned int bit, zeros = 0, suffix;
	while (bits(r, 1, &bit) == 0) {
		if (bit) {
			if (bits(r, zeros, &suffix) != 0)
				break;
			*out = (1U << zeros) - 1 + suffix;
			return *out <= max ? 0 : EPROTO;
		}
		if (++zeros > 6)
			break;
	}
	return EPROTO;
}

static int
parameter_ids(unsigned int type, struct rbsp *r, unsigned int *id,
    unsigned int *parent)
{
	unsigned int tmp, sublayers, flags[7];
	if (type == VPS)
		return bits(r, 4, id);
	if (type == PPS)
		return read_id(r, 63, id) || read_id(r, 15, parent) ? EPROTO : 0;

	/* sps_video_parameter_set_id, sub-layer count, nesting flag, then
	 * profile_tier_level(1, max_sub_layers_minus1) precede the SPS id.
	 * Each profile occupies 88 bits, including its constraint flags. */
	if (bits(r, 4, parent) || bits(r, 3, &sublayers) || sublayers > 6 ||
	    bits(r, 1, &tmp) || bits(r, 96, &tmp))
		return EPROTO;
	for (unsigned int i = 0; i < sublayers; i++)
		if (bits(r, 2, &flags[i]))
			return EPROTO;
	if (sublayers && bits(r, 2 * (8 - sublayers), &tmp))
		return EPROTO;
	for (unsigned int i = 0; i < sublayers; i++) {
		if ((flags[i] & 2) && bits(r, 88, &tmp))
			return EPROTO;
		if ((flags[i] & 1) && bits(r, 8, &tmp))
			return EPROTO;
	}
	return read_id(r, 15, id);
}

static int
remember(struct cixvpu_hevc_headers *h, unsigned int index, unsigned int parent,
    const uint8_t *nal, size_t bytes)
{
	struct cixvpu_hevc_set *s = &h->sets[index];
	size_t rest = h->used - s->bytes;
	if (bytes > sizeof(h->data) - rest)
		return E2BIG;
	if (!s->bytes)
		s->offset = h->used;
	if (s->bytes != bytes) {
		size_t end = s->offset + s->bytes;
		memmove(h->data + s->offset + bytes, h->data + end, h->used - end);
		for (size_t i = 0; i < sizeof(h->sets) / sizeof(h->sets[0]); i++) {
			struct cixvpu_hevc_set *other = &h->sets[i];
			if (other->bytes && other->offset > s->offset)
				other->offset = other->offset - s->bytes + bytes;
		}
	}
	memcpy(h->data + s->offset, nal, bytes);
	s->bytes = bytes;
	s->parent = parent;
	h->used = rest + bytes;
	return 0;
}

/* Return the offset and length of a three- or four-byte start code. */
static size_t
start_code(const uint8_t *p, size_t size, size_t at, size_t *length)
{
	for (size_t i = at; size - i >= 3; i++) {
		if (p[i] || p[i + 1])
			continue;
		if (p[i + 2] == 1) {
			*length = 3;
			return i;
		}
		if (size - i >= 4 && !p[i + 2] && p[i + 3] == 1) {
			*length = 4;
			return i;
		}
	}
	return size;
}

int
cixvpu_hevc_repeat_headers(struct cixvpu_hevc_headers *h, uint8_t *au,
    size_t capacity, size_t *bytes)
{
	if (h == NULL || au == NULL || bytes == NULL)
		return EINVAL;
	size_t size = *bytes, prefix = 0;
	if (!size || size > capacity)
		return EINVAL;
	size_t at = start_code(au, size, 0, &prefix);
	for (size_t i = 0; i < at; i++)
		if (au[i])
			return EPROTO;
	bool present[16 + 16 + 64] = { false };
	size_t insert[3] = { size, size, size };
	while (at < size) {
		size_t payload = at + prefix;
		if (size - payload < 3 || (au[payload] & 0x80) || !(au[payload + 1] & 7))
			return EPROTO;
		unsigned int type = au[payload] >> 1;
		/* The negotiated stream contains one layer. Do not substitute
		 * parameters from a different layer with the same numeric ID. */
		if ((au[payload] & 1) || (au[payload + 1] & 0xf8))
			return EOPNOTSUPP;
		if (type != AUD) {
			for (unsigned int i = 0; i < 3; i++)
				if (insert[i] == size && !(type >= VPS && type <= VPS + i))
					insert[i] = at;
		}
		if (type < 32) {
			if (type < 16 || type > 23)
				return 0;
			unsigned int tmp, ids[3];
			size_t end = start_code(au, size, payload + 2, &prefix);
			struct rbsp r = { .p = au + payload + 2, .end = au + end };
			if (bits(&r, 2, &tmp) || !(tmp & 2) || read_id(&r, 63, &ids[2]))
				return EPROTO;
			/* Resolve the exact PPS -> SPS -> VPS chain for this picture. */
			size_t extra = 0;
			for (int i = 2; i >= 0; i--) {
				ids[i] += first_id[i];
				const struct cixvpu_hevc_set *s = &h->sets[ids[i]];
				if (!s->bytes)
					return EPROTO;
				if (i)
					ids[i - 1] = s->parent;
				if (!present[ids[i]])
					extra += s->bytes;
			}
			if (extra > capacity - size)
				return ENOSPC;
			/* Insert from back to front. Existing headers retain their
			 * byte order, including leading AUD and any prefix SEI. */
			for (int i = 2; i >= 0; i--) {
				if (present[ids[i]])
					continue;
				const struct cixvpu_hevc_set *s = &h->sets[ids[i]];
				uint8_t *dst = au + insert[i];
				memmove(dst + s->bytes, dst, size - insert[i]);
				memcpy(dst, h->data + s->offset, s->bytes);
				size += s->bytes;
			}
			*bytes = size;
			return 0;
		}
		size_t next_prefix = 0;
		size_t next = start_code(au, size, payload + 2, &next_prefix);
		if (type >= VPS && type <= PPS) {
			unsigned int id, parent = 0, group = type - VPS;
			struct rbsp r = { .p = au + payload + 2, .end = au + next };
			int error = parameter_ids(type, &r, &id, &parent);
			if (error != 0)
				return error;
			unsigned int index = first_id[group] + id;
			error = remember(h, index, parent, au + at, next - at);
			if (error != 0)
				return error;
			present[index] = true;
		}
		at = next;
		prefix = next_prefix;
	}
	return EPROTO;
}
