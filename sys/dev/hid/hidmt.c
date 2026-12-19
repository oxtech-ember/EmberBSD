/* $OpenBSD: hidmt.c,v 1.16 2025/07/21 21:46:40 bru Exp $ */
/*
 * HID multitouch driver for devices conforming to Windows Precision Touchpad
 * standard
 *
 * https://msdn.microsoft.com/en-us/library/windows/hardware/dn467314%28v=vs.85%29.aspx
 * https://docs.microsoft.com/en-us/windows-hardware/design/component-guidelines/touchscreen-packet-reporting-modes
 *
 * Copyright (c) 2016 joshua stein <jcs@openbsd.org>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

/* NetBSD wscons adaptation. Pointer policy is independent of the I2C transport. */
#include <sys/param.h>
#include <sys/systm.h>
#include <dev/hid/hidmtvar.h>

static bool
hidmt_location_valid(const struct hid_location *loc, unsigned bytes)
{
	return loc->size > 0 && loc->size <= 32 && loc->count == 1 &&
	    loc->pos <= bytes * 8 && loc->size <= bytes * 8 - loc->pos;
}

/*
 * Physical extent of one axis in 1/10 mm, zero when its HID item gives no
 * usable extent.
 */
static int
hidmt_axis_extent(const struct hid_item *h)
{
	int64_t tenths;
	unsigned exponent;

	tenths = (int64_t)h->physical_maximum - h->physical_minimum;
	if (tenths <= 0)
		return 0;
	/* Centimetres or inches, 10^0 to 10^-4. */
	if (h->unit == 0x11)
		tenths *= 100;
	else if (h->unit == 0x13)
		tenths *= 254;
	else
		return 0;
	exponent = h->unit_exponent & 0xf;
	if (exponent != 0 && exponent < 12)
		return 0;
	for (; exponent != 0 && exponent < 16; exponent++)
		tenths /= 10;
	/* No touchpad is smaller than 1 cm or larger than 50 cm. */
	return tenths < 100 || tenths > 5000 ? 0 : (int)tenths;
}

/*
 * Convert both axes of a low-resolution pad, or neither: one converted axis
 * would skew directions and distances.
 */
static void
hidmt_select_scale(struct hidmt_config *cfg, int xext, int yext)
{
	int xrange = cfg->maxx - cfg->minx, yrange = cfg->maxy - cfg->miny;

	cfg->xnum = cfg->xden = cfg->ynum = cfg->yden = 0;
	if (xext == 0 || yext == 0)
		return;
	if (xrange * 10 >= xext * HIDMT_MIN_UNITS_PER_MM &&
	    yrange * 10 >= yext * HIDMT_MIN_UNITS_PER_MM)
		return;
	cfg->xnum = xext * HIDMT_UNITS_PER_MM;
	cfg->xden = xrange * 10;
	cfg->ynum = yext * HIDMT_UNITS_PER_MM;
	cfg->yden = yrange * 10;
}

static int
hidmt_scale(int v, int min, int num, int den)
{
	return den == 0 ? v : (int)((int64_t)(v - min) * num / den);
}

/* Pad height in contact units. */
int
hidmt_height(const struct hidmt_config *cfg)
{
	return cfg->yden == 0 ? cfg->maxy - cfg->miny :
	    hidmt_scale(cfg->maxy, cfg->miny, cfg->ynum, cfg->yden);
}

int
hidmt_parse(const void *desc, int len, struct hidmt_config *cfg)
{
	struct hid_data *hd;
	struct hid_item h;
	int xext = 0, yext = 0;
	struct hidmt_slot *slot = NULL;
	int touchlevel = 0, fingerlevel = 0, configlevel = 0;
	unsigned i;
	unsigned feature_fields, mode_fields;
	bool mode_range_ok;

	memset(cfg, 0, sizeof(*cfg));
	cfg->input_id = cfg->config_id = -1;
	if (len <= 0 || len > 65535)
		return 1;
	hd = hid_start_parse(desc, len, hid_input);
	if (hd == NULL)
		return 1;
	while (hid_get_item(hd, &h)) {
		if (h.kind == hid_collection) {
			if (h.usage == HID_USAGE2(HUP_DIGITIZERS, HUD_TOUCHPAD))
				touchlevel = h.collevel;
			if (touchlevel && h.usage ==
			    HID_USAGE2(HUP_DIGITIZERS, HUD_FINGER)) {
				if (cfg->nslots >= HIDMT_MAX_CONTACTS)
					goto fail;
				slot = &cfg->slots[cfg->nslots++];
				fingerlevel = h.collevel;
			}
			continue;
		}
		if (h.kind == hid_endcollection) {
			if (h.collevel < fingerlevel) {
				fingerlevel = 0;
				slot = NULL;
			}
			if (h.collevel < touchlevel)
				touchlevel = 0;
			continue;
		}
		if (h.kind != hid_input || !touchlevel ||
		    (h.flags & HIO_CONST))
			continue;
		if (slot != NULL) {
			if (cfg->input_id < 0)
				cfg->input_id = h.report_ID;
			if ((unsigned)cfg->input_id != h.report_ID)
				goto fail;
			switch (h.usage) {
			case HID_USAGE2(HUP_GENERIC_DESKTOP, HUG_X):
				if (h.flags & HIO_RELATIVE)
					goto fail;
				slot->x = h.loc;
				cfg->minx = h.logical_minimum;
				cfg->maxx = h.logical_maximum;
				xext = hidmt_axis_extent(&h);
				break;
			case HID_USAGE2(HUP_GENERIC_DESKTOP, HUG_Y):
				if (h.flags & HIO_RELATIVE)
					goto fail;
				slot->y = h.loc;
				cfg->miny = h.logical_minimum;
				cfg->maxy = h.logical_maximum;
				yext = hidmt_axis_extent(&h);
				break;
			case HID_USAGE2(HUP_DIGITIZERS, HUD_TIP_SWITCH):
				slot->tip = h.loc;
				break;
			case HID_USAGE2(HUP_DIGITIZERS, HUD_CONFIDENCE):
				slot->confidence = h.loc;
				break;
			case HID_USAGE2(HUP_DIGITIZERS, HUD_CONTACTID):
				slot->id = h.loc;
				break;
			default:
				break;
			}
		} else if ((unsigned)cfg->input_id == h.report_ID) {
			if (h.usage == HID_USAGE2(HUP_DIGITIZERS, HUD_CONTACTCOUNT))
				cfg->count = h.loc;
			if (h.usage == HID_USAGE2(HUP_BUTTON, 1))
				cfg->button = h.loc;
			if (h.usage == HID_USAGE2(HUP_DIGITIZERS, HUD_SCAN_TIME))
				cfg->scantime = h.loc;
		}
	}
	hid_end_parse(hd);
	hd = hid_start_parse(desc, len, hid_feature);
	if (hd == NULL)
		return 1;
	while (hid_get_item(hd, &h)) {
		if (h.kind == hid_collection && h.usage ==
		    HID_USAGE2(HUP_DIGITIZERS, HUD_CONFIG))
			configlevel = h.collevel;
		if (h.kind == hid_endcollection && h.collevel < configlevel)
			configlevel = 0;
		if (configlevel && h.kind == hid_feature && h.usage ==
		    HID_USAGE2(HUP_DIGITIZERS, HUD_INPUT_MODE)) {
			cfg->config_id = h.report_ID;
			cfg->mode = h.loc;
		}
	}
	hid_end_parse(hd);
	if (cfg->input_id < 0 || cfg->config_id < 0 || cfg->nslots == 0 ||
	    cfg->minx < 0 || cfg->miny < 0 || cfg->maxx <= cfg->minx ||
	    cfg->maxy <= cfg->miny || cfg->maxx > 65535 || cfg->maxy > 65535)
		return 1;
	hidmt_select_scale(cfg, xext, yext);
	cfg->input_size = hid_report_size(desc, len, hid_input, cfg->input_id);
	cfg->config_size = hid_report_size(desc, len, hid_feature, cfg->config_id);
	if (cfg->input_size > 1024 || cfg->config_size > 1024 ||
	    cfg->mode.size < 2 ||
	    !hidmt_location_valid(&cfg->mode, cfg->config_size) ||
	    !hidmt_location_valid(&cfg->count, cfg->input_size))
		return 1;
	if (cfg->button.size &&
	    !hidmt_location_valid(&cfg->button, cfg->input_size))
		return 1;
	/* Scan Time only refines hybrid frames; an unusable one is ignored. */
	if (cfg->scantime.size &&
	    !hidmt_location_valid(&cfg->scantime, cfg->input_size))
		memset(&cfg->scantime, 0, sizeof(cfg->scantime));
	for (i = 0; i < cfg->nslots; i++) {
		slot = &cfg->slots[i];
		if (!hidmt_location_valid(&slot->x, cfg->input_size) ||
		    !hidmt_location_valid(&slot->y, cfg->input_size) ||
		    !hidmt_location_valid(&slot->tip, cfg->input_size) ||
		    !hidmt_location_valid(&slot->confidence, cfg->input_size) ||
		    !hidmt_location_valid(&slot->id, cfg->input_size))
			return 1;
	}
	/*
	 * A direct SET is safe only when Input Mode is the sole variable in
	 * its complete feature report.  Scan the whole report, including items
	 * outside the configuration collection; constant padding is harmless.
	 */
	feature_fields = mode_fields = 0;
	mode_range_ok = false;
	hd = hid_start_parse(desc, len, hid_feature);
	if (hd == NULL)
		return 1;
	while (hid_get_item(hd, &h)) {
		if (h.kind != hid_feature || h.report_ID != (unsigned)cfg->config_id ||
		    (h.flags & HIO_CONST))
			continue;
		feature_fields++;
		if (h.usage == HID_USAGE2(HUP_DIGITIZERS, HUD_INPUT_MODE) &&
		    (h.flags & HIO_VARIABLE) &&
		    h.loc.size == cfg->mode.size && h.loc.pos == cfg->mode.pos &&
		    h.loc.count == cfg->mode.count) {
			mode_fields++;
			mode_range_ok = h.logical_minimum <= 3 &&
			    h.logical_maximum >= 3;
		}
	}
	hid_end_parse(hd);
	cfg->config_mode_only = feature_fields == 1 && mode_fields == 1 &&
	    mode_range_ok;
	return 0;
fail:
	hid_end_parse(hd);
	return 1;
}

/* Is any contact slot of this report touching? */
static bool
hidmt_any_tip(const struct hidmt_config *cfg, const uint8_t *data)
{
	unsigned i;

	for (i = 0; i < cfg->nslots; i++)
		if (hid_get_udata(data, &cfg->slots[i].tip))
			return true;
	return false;
}

/*
 * Append contacts from slots 0..n-1 of one report. Returns non-zero for a
 * malformed contact.
 */
static int
hidmt_decode_slots(const struct hidmt_config *cfg, const uint8_t *data,
    unsigned n, struct hidmt_frame *frame)
{
	unsigned i, j;
	const struct hidmt_slot *slot;
	struct hidmt_contact *contact;

	for (i = 0; i < n; i++) {
		slot = &cfg->slots[i];
		if (!hid_get_udata(data, &slot->tip))
			continue;
		if (!hid_get_udata(data, &slot->confidence)) {
			frame->cancel_tap = true;
			continue;
		}
		contact = &frame->contacts[frame->ncontacts];
		contact->id = hid_get_udata(data, &slot->id);
		contact->x = hid_get_udata(data, &slot->x);
		contact->y = hid_get_udata(data, &slot->y);
		if (contact->x < cfg->minx || contact->x > cfg->maxx ||
		    contact->y < cfg->miny || contact->y > cfg->maxy)
			return 1;
		for (j = 0; j < frame->ncontacts; j++)
			if (frame->contacts[j].id == contact->id)
				return 1;
		contact->x = hidmt_scale(contact->x, cfg->minx, cfg->xnum,
		    cfg->xden);
		contact->y = hidmt_scale(contact->y, cfg->miny, cfg->ynum,
		    cfg->yden);
		frame->ncontacts++;
	}
	return 0;
}

int
hidmt_decode(const struct hidmt_config *cfg, const uint8_t *data, unsigned len,
    struct hidmt_frame *frame)
{
	unsigned count;

	memset(frame, 0, sizeof(*frame));
	if (len != cfg->input_size)
		return 1;
	count = hid_get_udata(data, &cfg->count);
	/* This transport accepts complete parallel frames, not hybrid frames. */
	if (count > cfg->nslots)
		return 1;
	frame->buttons = cfg->button.size && hid_get_udata(data, &cfg->button);
	return hidmt_decode_slots(cfg, data, count, frame);
}

/*
 * Feed one input report to the hybrid frame assembler. A report whose
 * Contact Count fits the parallel slots is a complete frame, exactly as for
 * hidmt_decode(). A larger count starts a hybrid frame: the contacts of
 * this and of the following reports (Contact Count 0) are collected until
 * the announced number is reached. An unfinished frame is dropped when a new
 * frame starts, when the Scan Time changes, or when it is older than
 * HIDMT_HYBRID_TIMEOUT_US; a dropped frame never yields contacts.
 */
int
hidmt_assemble(const struct hidmt_config *cfg, struct hidmt_assembler *as,
    const uint8_t *data, unsigned len, uint64_t now, struct hidmt_frame *frame)
{
	unsigned count, scantime = 0, n;
	bool have_st, dropped = false;

	if (len != cfg->input_size) {
		if (as->pending) {
			as->drops++;
			as->lost = true;
		}
		as->pending = false;
		memset(frame, 0, sizeof(*frame));
		return HIDMT_ASM_ERROR;
	}
	count = hid_get_udata(data, &cfg->count);
	have_st = cfg->scantime.size != 0;
	if (have_st)
		scantime = hid_get_udata(data, &cfg->scantime);

	if (as->pending && (count != 0 || now < as->started ||
	    now - as->started > HIDMT_HYBRID_TIMEOUT_US ||
	    (have_st && scantime != as->scantime))) {
		as->pending = false;
		as->drops++;
		as->lost = true;
		as->have_dropped = true;
		as->dropped_scantime = as->scantime;
		dropped = true;
	}

	if (as->pending) {
		/* Continuation report (Contact Count 0) of the same frame. */
		n = cfg->nslots;
		if (n > as->expected - as->have)
			n = as->expected - as->have;
		if (hidmt_decode_slots(cfg, data, n, &as->frame) != 0) {
			as->pending = false;
			as->drops++;
			as->lost = true;
			memset(frame, 0, sizeof(*frame));
			return HIDMT_ASM_ERROR;
		}
		as->have += n;
		if (as->have < as->expected)
			return HIDMT_ASM_MORE;
		as->pending = false;
		*frame = as->frame;
		as->last_scantime = scantime;
		return HIDMT_ASM_READY;
	}

	/*
	 * Contact Count 0 is either the tail of a hybrid frame (Microsoft
	 * Precision Touchpad: Contact Count only in the first report of a
	 * frame, 0 in the following ones, the same Scan Time) or a release.
	 * A tail always carries contacts that are still down; a report that
	 * has none is a release even when a frame was just dropped or the
	 * Scan Time changed (otherwise the release is swallowed and the
	 * pointer and gesture stay active).  Confirm the layout with a
	 * hw.imt0.rawlog capture on the hardware.
	 */
	if (count == 0 && (((dropped || (have_st && as->have_dropped &&
	    scantime == as->dropped_scantime)) && hidmt_any_tip(cfg, data)) ||
	    (have_st && as->have_scantime && scantime == as->last_scantime))) {
		/* Orphan tail of a lost or dropped hybrid frame. */
		as->last_scantime = scantime;
		return HIDMT_ASM_MORE;
	}
	as->have_scantime = have_st;
	as->last_scantime = scantime;
	if (count == 0)
		as->have_dropped = false;
	if (count <= cfg->nslots) {
		if (hidmt_decode(cfg, data, len, frame) != 0)
			return HIDMT_ASM_ERROR;
		return HIDMT_ASM_READY;
	}
	if (count > HIDMT_MAX_CONTACTS) {
		memset(frame, 0, sizeof(*frame));
		return HIDMT_ASM_ERROR;
	}
	/* First report of a hybrid frame. */
	memset(&as->frame, 0, sizeof(as->frame));
	as->frame.buttons = cfg->button.size &&
	    hid_get_udata(data, &cfg->button);
	if (hidmt_decode_slots(cfg, data, cfg->nslots, &as->frame) != 0) {
		as->drops++;
		memset(frame, 0, sizeof(*frame));
		return HIDMT_ASM_ERROR;
	}
	as->pending = true;
	as->expected = count;
	as->have = cfg->nslots;
	as->scantime = scantime;
	as->started = now;
	return HIDMT_ASM_MORE;
}

static void
hidmt_pointer_core(struct hidmt_pointer *ptr, const struct hidmt_frame *frame,
    uint64_t now, unsigned tap_flags, unsigned click, struct hidmt_motion *motion)
{
	const struct hidmt_contact *contact;
	unsigned i, tap_fingers, fingers, allowed;
	int dx, dy;
	bool same_contact, want_left, want_right;
	const bool drag_held = ptr->drag_held, dragging = ptr->dragging;
	const uint64_t drag_deadline = ptr->drag_deadline;
	const int unit = (tap_flags & HIDMT_FINE_MOTION) != 0 ?
	    1 : HIDMT_MOTION_SUBUNITS;

	want_left = (tap_flags & HIDMT_TAP_LEFT) != 0;
	want_right = (tap_flags & HIDMT_TAP_RIGHT) != 0;
	memset(motion, 0, sizeof(*motion));
	motion->buttons = click;
	/* A held tap keeps the left button down (HIDMT_TAP_DRAG). */
	if (drag_held)
		motion->buttons |= 1u;
	if (frame->cancel_tap)
		ptr->tap_candidate = false;
	if (dragging && frame->ncontacts >= 2) {
		/*
		 * A second finger during a drag means scroll or a two-finger
		 * tap: end the synthetic drag, preserving a physical click.
		 */
		motion->buttons = click;
		ptr->drag_held = ptr->dragging = false;
		ptr->drag_deadline = 0;
	}
	if (frame->ncontacts == 0) {
		tap_fingers = ptr->tap_fingers;
		allowed = tap_fingers >= 2 ? HIDMT_TAP_RIGHT : HIDMT_TAP_LEFT;
		motion->tap = ptr->active && ptr->tap_candidate &&
		    (tap_flags & allowed) != 0 && !frame->buttons &&
		    now >= ptr->started && now - ptr->started <= 250000;
		if (motion->tap)
			motion->tap_button = tap_fingers >= 2 ? 4u : 1u;
		if (ptr->dragging) {
			/*
			 * The drag touch ended: release the left button.  A
			 * short still touch was the second tap of a double
			 * tap, so add one more click after the release.
			 */
			if ((click & 1u) == 0)
				motion->buttons &= ~1u;
			motion->click_after = motion->tap &&
			    motion->tap_button == 1u;
			motion->tap = false;
			memset(ptr, 0, sizeof(*ptr));
			return;
		}
		if (motion->tap && motion->tap_button == 1u &&
		    (tap_flags & HIDMT_TAP_DRAG) != 0) {
			/* Press now; release on expiry or after a drag. */
			motion->tap = false;
			motion->buttons |= 1u;
			memset(ptr, 0, sizeof(*ptr));
			ptr->drag_held = true;
			ptr->drag_deadline = now + HIDMT_DRAG_US;
			return;
		}
		memset(ptr, 0, sizeof(*ptr));
		ptr->drag_held = drag_held;
		ptr->drag_deadline = drag_deadline;
		return;
	}
	contact = &frame->contacts[0];
	for (i = 0; i < frame->ncontacts; i++)
		if (ptr->active && frame->contacts[i].id == ptr->id) {
			contact = &frame->contacts[i];
			break;
		}
	same_contact = ptr->active && ptr->id == contact->id;
	if (!ptr->active) {
		memset(ptr, 0, sizeof(*ptr));
		ptr->active = true;
		if (drag_held) {
			if (now <= drag_deadline && frame->ncontacts == 1 &&
			    !frame->buttons) {
				ptr->drag_held = ptr->dragging = true;
				ptr->drag_deadline = drag_deadline;
			} else if ((click & 1u) == 0)
				motion->buttons &= ~1u;	/* came too late */
		}
		/*
		 * HIDMT_TAP_LEFT: one-finger tap → left.
		 * HIDMT_TAP_RIGHT: two-finger tap → right. A right-only
		 * candidate may start on one finger and grow to two.
		 * More than two contacts are gestures, not taps.
		 */
		ptr->tap_candidate = !frame->buttons && !frame->cancel_tap &&
		    frame->ncontacts >= 1 && frame->ncontacts <= 2 &&
		    ((want_left && frame->ncontacts == 1) ||
			(want_right && frame->ncontacts <= 2));
		ptr->tap_fingers = frame->ncontacts;
		ptr->id = contact->id;
		ptr->x = ptr->startx = contact->x;
		ptr->y = ptr->starty = contact->y;
		ptr->started = now;
		return;
	}
	if (!same_contact) {
		/*
		 * Fingers leave the pad asynchronously. Keep the tap
		 * candidate and finger count when the tracked contact ends
		 * and another contact from the same gesture remains.
		 */
		ptr->id = contact->id;
		ptr->x = contact->x;
		ptr->y = contact->y;
		ptr->startx = contact->x;
		ptr->starty = contact->y;
		ptr->remx = ptr->remy = 0;
		if (frame->ncontacts > 2 || frame->buttons ||
		    frame->cancel_tap)
			ptr->tap_candidate = false;
		else if (frame->ncontacts > ptr->tap_fingers)
			ptr->tap_fingers = frame->ncontacts;
		return;
	}
	fingers = frame->ncontacts;
	if (frame->ncontacts > 2 || frame->buttons ||
	    abs(contact->x - ptr->startx) > 50 ||
	    abs(contact->y - ptr->starty) > 50)
		ptr->tap_candidate = false;
	else if (fingers > ptr->tap_fingers)
		ptr->tap_fingers = fingers;
	dx = contact->x - ptr->x + ptr->remx;
	dy = ptr->y - contact->y + ptr->remy;
	motion->dx = dx / unit;
	motion->dy = dy / unit;
	ptr->remx = dx % unit;
	ptr->remy = dy % unit;
	ptr->x = contact->x;
	ptr->y = contact->y;
}

/*
 * Drag with the mechanical button, as on macOS: one finger presses the
 * switch as the left button and stays on it, a second finger moves the
 * pointer.  The contact tracker keeps the pressing finger (ptr->id); the
 * other contact is tracked by its own increments from where it landed, so
 * a new second finger never makes the pointer jump.  In each frame the
 * contact that moved more moves the pointer: the pressing finger can still
 * drag by itself while another finger rests.  Lifting the second finger
 * keeps the button down; opening the switch ends the drag at once.  A press
 * with two contacts is the right button (clickfinger) and stays a plain
 * right press.
 */
static void
hidmt_button_drag(struct hidmt_pointer *ptr, const struct hidmt_frame *frame,
    unsigned click, int unit, struct hidmt_motion *motion)
{
	const struct hidmt_contact *mover = NULL;
	unsigned i;
	int dx, dy;

	if (click == 1u && frame->ncontacts == 2 && ptr->active)
		for (i = 0; i < 2; i++)
			if (frame->contacts[i].id != ptr->id)
				mover = &frame->contacts[i];
	if (mover == NULL) {
		ptr->bdrag_valid = false;
		return;
	}
	motion->bdrag = true;
	if (!ptr->bdrag_valid || ptr->bdrag_id != mover->id) {
		ptr->bdrag_valid = true;
		ptr->bdrag_id = mover->id;
		ptr->bdrag_x = mover->x;
		ptr->bdrag_y = mover->y;
		ptr->bdrag_remx = ptr->bdrag_remy = 0;
		motion->dx = motion->dy = 0;
		return;
	}
	/* Contact Y grows downwards; positive dy means up. */
	dx = mover->x - ptr->bdrag_x + ptr->bdrag_remx;
	dy = ptr->bdrag_y - mover->y + ptr->bdrag_remy;
	ptr->bdrag_x = mover->x;
	ptr->bdrag_y = mover->y;
	ptr->bdrag_remx = dx % unit;
	ptr->bdrag_remy = dy % unit;
	dx /= unit;
	dy /= unit;
	/* The core already set the motion of the pressing finger. */
	if (abs(dx) + abs(dy) > abs(motion->dx) + abs(motion->dy)) {
		motion->dx = dx;
		motion->dy = dy;
	}
}

/*
 * Pointer policy with three-finger drag (HIDMT_DRAG3), as on macOS.  Three
 * contacts without a physical button arm the drag; the pointer stays still
 * while armed, so the button goes down where the pointer was.  After
 * HIDMT_DRAG3_SETTLE_US, once the mean of the three contacts has travelled
 * HIDMT_DRAG3_START, the left button goes down and the tracked contact moves
 * the pointer.  Lifting fingers one by one stops the pointer; the button
 * goes up when every finger is lifted.  A touch sequence that had four or
 * more contacts, scrolled, or got its third contact more than
 * HIDMT_DRAG3_LAND_US after the first never arms, so four-finger swipes,
 * scrolling and pinching are not taken over.  A new set of three contacts
 * re-arms from its own position.  A drag in progress ends only on the last
 * lift or on a release (lifecycle, lost frame, stall timer).
 */
static void
hidmt_pointer_base(struct hidmt_pointer *ptr, const struct hidmt_frame *frame,
    uint64_t now, unsigned tap_flags, struct hidmt_motion *motion)
{
	const bool drag3 = ptr->drag3, armed = ptr->drag3_armed;
	const bool blocked = ptr->drag3_blocked;
	const int ax = ptr->drag3_x, ay = ptr->drag3_y;
	const uint64_t armed_at = ptr->drag3_armed_at;
	unsigned ids[3], i, click;
	int64_t cx, cy;
	bool same;

	memcpy(ids, ptr->drag3_ids, sizeof(ids));
	/*
	 * Classify the mechanical press once. Contacts may arrive or lift
	 * separately while the same switch stays closed.
	 */
	click = ptr->click_button;
	if (!frame->buttons)
		click = 0;
	else if (click == 0) {
		if (drag3)
			click = 1u;
		else if (frame->ncontacts >= 3)
			click = 2u;
		else if (frame->ncontacts == 2)
			click = 4u;
		else
			click = frame->buttons;
	}
	hidmt_pointer_core(ptr, frame, now, tap_flags, click, motion);
	/* The contact tracker can reset while the switch is still closed. */
	ptr->click_button = click;
	ptr->drag3 = ptr->drag3_armed = false;
	ptr->drag3_blocked = blocked && frame->ncontacts != 0;
	if (drag3) {
		motion->tap = motion->click_after = false;
		motion->tap_button = 0;
		if (frame->ncontacts == 0) {
			/* Last lift: up, unless the physical button is down. */
			if ((click & 1u) == 0)
				motion->buttons &= ~1u;
			return;
		}
		ptr->drag3 = true;
		ptr->tap_candidate = false;
		motion->drag3 = true;
		/* A physical click during the drag is the same left button. */
		motion->buttons = 1u;
		if (frame->ncontacts < 3)
			motion->dx = motion->dy = 0;
		return;
	}
	hidmt_button_drag(ptr, frame, click,
	    (tap_flags & HIDMT_FINE_MOTION) != 0 ? 1 : HIDMT_MOTION_SUBUNITS,
	    motion);
	if ((tap_flags & HIDMT_DRAG3) == 0 || frame->ncontacts == 0)
		return;
	if (frame->ncontacts > 3 || ptr->scrolling ||
	    (frame->ncontacts == 3 && !armed &&
	    (now < ptr->started || now - ptr->started > HIDMT_DRAG3_LAND_US)))
		ptr->drag3_blocked = true;
	if (ptr->drag3_blocked || frame->ncontacts != 3 || frame->buttons)
		return;
	cx = cy = 0;
	same = armed;
	for (i = 0; i < 3; i++) {
		cx += frame->contacts[i].x;
		cy += frame->contacts[i].y;
		if (frame->contacts[i].id != ids[0] &&
		    frame->contacts[i].id != ids[1] &&
		    frame->contacts[i].id != ids[2])
			same = false;
	}
	cx /= 3;
	cy /= 3;
	motion->drag3 = true;
	motion->dx = motion->dy = 0;
	ptr->drag3_armed = true;
	if (!same) {
		/* Arm, or re-arm for a new set of contacts. */
		for (i = 0; i < 3; i++)
			ptr->drag3_ids[i] = frame->contacts[i].id;
		ptr->drag3_x = (int)cx;
		ptr->drag3_y = (int)cy;
		ptr->drag3_armed_at = now;
		return;
	}
	memcpy(ptr->drag3_ids, ids, sizeof(ids));
	ptr->drag3_x = ax;
	ptr->drag3_y = ay;
	ptr->drag3_armed_at = armed_at;
	if (now < armed_at || now - armed_at < HIDMT_DRAG3_SETTLE_US ||
	    (cx - ax < HIDMT_DRAG3_START && ax - cx < HIDMT_DRAG3_START &&
	    cy - ay < HIDMT_DRAG3_START && ay - cy < HIDMT_DRAG3_START))
		return;
	/* Press without motion in this frame: the press lands in place. */
	ptr->drag3 = true;
	ptr->drag3_armed = false;
	ptr->tap_candidate = false;
	motion->buttons |= 1u;
}

/* Contact distance (sum of two contacts, i.e. twice the mean) to start. */
#define HIDMT_SCROLL_START	40

void
hidmt_pointer_update(struct hidmt_pointer *ptr, const struct hidmt_frame *frame,
    uint64_t now, unsigned tap_flags, struct hidmt_motion *motion)
{
	hidmt_pointer_base(ptr, frame, now, tap_flags, motion);
}

/*
 * Pointer policy with two-finger scrolling. With exactly two contacts the
 * pointer does not move; once the mean position has travelled
 * HIDMT_SCROLL_START the gesture becomes a scroll and stops being a tap
 * candidate. The scroll stays latched until every finger is lifted, so the
 * remaining finger does not jerk the pointer.
 */
void
hidmt_pointer_update_scroll(struct hidmt_pointer *ptr,
    const struct hidmt_frame *frame, uint64_t now, unsigned tap_flags,
    const struct hidmt_scroll *sc, struct hidmt_motion *motion)
{
	const struct hidmt_contact *a, *b;
	int sumx, sumy, dx, dy, den;
	int64_t acc;
	bool same;

	hidmt_pointer_base(ptr, frame, now, tap_flags, motion);
	if (motion->drag3 || motion->bdrag) {
		/* The fingers of a drag never scroll. */
		ptr->scroll_valid = false;
		return;
	}
	if (sc == NULL || !sc->enable || sc->scale == 0 || sc->range <= 0 ||
	    frame->ncontacts == 0)
		return;
	if (frame->ncontacts != 2) {
		if (frame->ncontacts == 1 && ptr->scrolling)
			motion->dx = motion->dy = 0;
		ptr->scroll_valid = false;
		return;
	}
	motion->dx = motion->dy = 0;
	ptr->remx = ptr->remy = 0;
	if (frame->buttons)
		return;
	a = &frame->contacts[0];
	b = &frame->contacts[1];
	sumx = a->x + b->x;
	sumy = a->y + b->y;
	same = ptr->scroll_valid &&
	    ((ptr->scroll_id[0] == a->id && ptr->scroll_id[1] == b->id) ||
	    (ptr->scroll_id[0] == b->id && ptr->scroll_id[1] == a->id));
	if (!same) {
		ptr->scroll_valid = true;
		ptr->scroll_id[0] = a->id;
		ptr->scroll_id[1] = b->id;
		ptr->scroll_x = ptr->scroll_startx = sumx;
		ptr->scroll_y = ptr->scroll_starty = sumy;
		ptr->scroll_remx = ptr->scroll_remy = 0;
		return;
	}
	if (!ptr->scrolling) {
		if (abs(sumx - ptr->scroll_startx) < HIDMT_SCROLL_START &&
		    abs(sumy - ptr->scroll_starty) < HIDMT_SCROLL_START)
			return;
		ptr->scrolling = true;
		ptr->tap_candidate = false;
		ptr->scroll_x = sumx;
		ptr->scroll_y = sumy;
		return;
	}
	/* Touch Y grows downwards; positive output means fingers moved up. */
	dx = sumx - ptr->scroll_x;
	dy = ptr->scroll_y - sumy;
	ptr->scroll_x = sumx;
	ptr->scroll_y = sumy;
	if (sc->natural) {
		dx = -dx;
		dy = -dy;
	}
	/* The sums are twice the mean, hence the factor two in the divisor. */
	den = 2 * sc->range;
	acc = (int64_t)dx * sc->scale + ptr->scroll_remx;
	motion->scroll_x = (int)(acc / den);
	ptr->scroll_remx = (int)(acc % den);
	acc = (int64_t)dy * sc->scale + ptr->scroll_remy;
	motion->scroll_y = (int)(acc / den);
	ptr->scroll_remy = (int)(acc % den);
}

static void
hidmt_gesture_quiet(struct hidmt_motion *motion)
{
	motion->dx = motion->dy = 0;
	motion->scroll_x = motion->scroll_y = 0;
	motion->tap = false;
	motion->tap_button = 0;
}

/* Integer Euclidean distance. Clamp hostile coordinates before squaring. */
static uint64_t
hidmt_distance(const struct hidmt_contact *a, const struct hidmt_contact *b)
{
	int64_t x = (int64_t)a->x - b->x, y = (int64_t)a->y - b->y;
	uint64_t n, root = 0, bit = (uint64_t)1 << 62;

	if (x < -INT_MAX)
		x = -INT_MAX;
	if (x > INT_MAX)
		x = INT_MAX;
	if (y < -INT_MAX)
		y = -INT_MAX;
	if (y > INT_MAX)
		y = INT_MAX;
	n = (uint64_t)(x * x) + (uint64_t)(y * y);
	while (bit > n)
		bit >>= 2;
	while (bit != 0) {
		if (n >= root + bit) {
			n -= root + bit;
			root = (root >> 1) + bit;
		} else
			root >>= 1;
		bit >>= 2;
	}
	return root;
}

/* Called only for two contacts, before a gesture has been latched. */
static void
hidmt_pinch_candidate(struct hidmt_gstate *gs,
    const struct hidmt_frame *frame, struct hidmt_motion *motion)
{
	const struct hidmt_contact *a = &frame->contacts[0];
	const struct hidmt_contact *b = &frame->contacts[1];
	int64_t x = (int64_t)a->x + b->x, y = (int64_t)a->y + b->y;
	uint64_t distance = hidmt_distance(a, b), change, travel;
	bool same;

	if (gs->two_scroll)
		return;
	same = gs->two_valid &&
     ((gs->two_id[0] == a->id && gs->two_id[1] == b->id) ||
      (gs->two_id[0] == b->id && gs->two_id[1] == a->id));
	if (frame->buttons || frame->cancel_tap || (gs->two_valid && !same)) {
		gs->two_scroll = true;
		return;
	}
	if (!gs->two_valid) {
		gs->two_valid = true;
		gs->two_id[0] = a->id;
		gs->two_id[1] = b->id;
		gs->two_x = x;
		gs->two_y = y;
		gs->two_distance = distance;
		return;
	}
	/* Zero separation is not a usable scale origin. */
	if (gs->two_distance == 0) {
		gs->two_scroll = true;
		return;
	}
	change = distance > gs->two_distance ? distance - gs->two_distance :
     gs->two_distance - distance;
	travel = (uint64_t)(x > gs->two_x ? x - gs->two_x : gs->two_x - x);
	travel += (uint64_t)(y > gs->two_y ? y - gs->two_y : gs->two_y - y);
	if (change >= HIDMT_SCROLL_START && change * 2 > travel) {
		gs->latched = gs->started = true;
		gs->fingers = 2;
		gs->pinch_scale = 65536;
		motion->gesture |= HIDMT_GESTURE_BEGIN;
		motion->gesture_fingers = 2;
	} else if (travel >= HIDMT_SCROLL_START)
		gs->two_scroll = true;
}

static void
hidmt_pinch_update(struct hidmt_gstate *gs,
    const struct hidmt_frame *frame, struct hidmt_motion *motion)
{
	const struct hidmt_contact *a = &frame->contacts[0];
	const struct hidmt_contact *b = &frame->contacts[1];
	uint64_t scale;
	bool same;

	hidmt_gesture_quiet(motion);
	if (!gs->started)
		return;
	same = frame->ncontacts == 2 &&
     ((gs->two_id[0] == a->id && gs->two_id[1] == b->id) ||
      (gs->two_id[0] == b->id && gs->two_id[1] == a->id));
	if (!same || frame->buttons || frame->cancel_tap) {
		motion->gesture |= frame->ncontacts < 2 ? HIDMT_GESTURE_END :
      HIDMT_GESTURE_CANCEL;
		gs->started = false;
		return;
	}
	scale = hidmt_distance(a, b) * 65536 / gs->two_distance;
	if (scale == 0)
		scale = 1;
	if (scale > INT_MAX)
		scale = INT_MAX;
	if ((int)scale != gs->pinch_scale) {
		gs->pinch_scale = (int)scale;
		motion->gesture_scale = (int)scale;
		motion->gesture |= HIDMT_GESTURE_UPDATE;
	}
}

/*
 * Three- and four-finger gesture stage; call after the pointer policy with
 * the same frame. Contacts 3 and 4 never move the pointer or synthesise a
 * tap, and the pointer stays still until every finger is lifted, so the
 * last finger does not jerk it. A gesture begins once the mean of the
 * contacts has travelled gc->start; BEGIN and the first UPDATE come in one
 * frame, so the start distance is not lost. Fewer fingers or all lifted end
 * the gesture (END), and no new gesture starts until all fingers lift; more
 * fingers cancel it (CANCEL), a new candidate then starts from the new
 * position. A gesture that never reached the threshold produces no events.
 * With gc->drag3, three contacts never start a swipe.
 */
void
hidmt_gesture_update(struct hidmt_gstate *gs, const struct hidmt_gconf *gc,
    const struct hidmt_frame *frame, struct hidmt_motion *motion)
{
	unsigned i, n = frame->ncontacts;
	int sumx = 0, sumy = 0, x, y, dx, dy, start;

	if (gc == NULL || !gc->enable) {
		/*
		 * Switched off: a started swipe is cancelled and a candidate
		 * that has not started is forgotten too, so that re-enabling
		 * does not resume from stale state.
		 */
		if (gs->started)
			motion->gesture |= HIDMT_GESTURE_CANCEL;
		memset(gs, 0, sizeof(*gs));
		return;
	}
	if (motion->drag3) {
		/* A three-finger drag owns the frame; drop any candidate. */
		if (gs->started)
			motion->gesture |= HIDMT_GESTURE_CANCEL;
		memset(gs, 0, sizeof(*gs));
		return;
	}
	if (n == 0) {
		if (gs->started)
			motion->gesture |= HIDMT_GESTURE_END;
		if (gs->latched)
			hidmt_gesture_quiet(motion);
		memset(gs, 0, sizeof(*gs));
		return;
	}
	if (gs->latched && gs->fingers == 2) {
		hidmt_pinch_update(gs, frame, motion);
		return;
	}
	if (n == 2 && !gs->latched) {
		hidmt_pinch_candidate(gs, frame, motion);
		if (gs->started)
			hidmt_pinch_update(gs, frame, motion);
		return;
	}
	if (n != 2) {
		gs->two_valid = false;
	}
	if (n < 3 || n > 4) {
		if (!gs->latched)
			return;
		if (gs->started && n < 3) {
			motion->gesture |= HIDMT_GESTURE_END;
			gs->lifting = true;
		} else if (gs->started)
			motion->gesture |= HIDMT_GESTURE_CANCEL;
		gs->started = false;
		gs->fingers = 0;
		hidmt_gesture_quiet(motion);
		return;
	}
	for (i = 0; i < n; i++) {
		sumx += frame->contacts[i].x;
		sumy += frame->contacts[i].y;
	}
	x = sumx / (int)n;
	y = sumy / (int)n;
	gs->latched = true;
	hidmt_gesture_quiet(motion);
	if (gc->drag3 && n == 3 && !gs->started) {
		/*
		 * Three contacts belong to the drag even when it did not
		 * arm. A four-finger swipe can still start later. The origin
		 * follows them: the drag can be switched off under the hand.
		 */
		gs->fingers = n;
		gs->startx = gs->lastx = x;
		gs->starty = gs->lasty = y;
		return;
	}
	if (gs->fingers != n) {
		/*
		 * Fingers seldom lift at the same moment: a smaller count ends
		 * the swipe, and no new one starts until all fingers lift. An
		 * added finger cancels it.
		 */
		if (gs->started && n < gs->fingers) {
			motion->gesture |= HIDMT_GESTURE_END;
			gs->lifting = true;
		} else if (gs->started)
			motion->gesture |= HIDMT_GESTURE_CANCEL;
		gs->started = false;
		gs->fingers = n;
		gs->startx = gs->lastx = x;
		gs->starty = gs->lasty = y;
		return;
	}
	if (gs->lifting)
		return;
	if (!gs->started && (frame->buttons || gs->click_settle > 0)) {
		/*
		 * Pressing and releasing the switch move the contacts a
		 * little: no swipe starts during a click or in the frames
		 * just after it, and travel counts from there.
		 */
		if (frame->buttons)
			gs->click_settle = HIDMT_GESTURE_CLICK_SETTLE;
		else
			gs->click_settle--;
		gs->startx = gs->lastx = x;
		gs->starty = gs->lasty = y;
		return;
	}
	if (!gs->started) {
		start = gc->start > 0 ? gc->start : HIDMT_GESTURE_START;
		if (abs(x - gs->startx) < start && abs(y - gs->starty) < start)
			return;
		gs->started = true;
		motion->gesture |= HIDMT_GESTURE_BEGIN;
		motion->gesture_fingers = n;
	}
	/*
	 * Contact units (1/8 pointer unit) in every frame: a compositor that
	 * moves the desktop with the fingers gets a step per frame, not a
	 * pointer unit every few frames.  Fingers at rest can now give small
	 * updates too; there are up to eight times more swipe events.  Contact
	 * Y grows downwards; positive output means fingers moved up.
	 */
	dx = x - gs->lastx;
	dy = gs->lasty - y;
	gs->lastx = x;
	gs->lasty = y;
	motion->gesture_dx = dx;
	motion->gesture_dy = dy;
	if (motion->gesture_dx != 0 || motion->gesture_dy != 0)
		motion->gesture |= HIDMT_GESTURE_UPDATE;
}

/*
 * Common reset on lifecycle events (disable, suspend, resume, enable) and on
 * a mode change (hybrid, scroll, gestures): pointer and gesture state are
 * dropped.  Returns HIDMT_GESTURE_CANCEL when a swipe had begun, so the
 * caller can tell the consumer.  hidmt_release() leaves the assembler alone
 * (a frame may just have started in it); hidmt_reset() drops its frame in
 * progress as well, keeping counters and Scan Time history.
 */
unsigned
hidmt_release(struct hidmt_pointer *ptr, struct hidmt_gstate *gs)
{
	unsigned r = gs->started ? HIDMT_GESTURE_CANCEL : 0;

	memset(ptr, 0, sizeof(*ptr));
	memset(gs, 0, sizeof(*gs));
	return r;
}

unsigned
hidmt_reset(struct hidmt_pointer *ptr, struct hidmt_assembler *as,
    struct hidmt_gstate *gs)
{
	/*
	 * Forget the frame in progress only; the Scan Time history and the
	 * counters stay, they classify late tails of dropped frames.
	 */
	as->pending = as->lost = false;
	as->expected = as->have = 0;
	as->started = 0;
	memset(&as->frame, 0, sizeof(as->frame));
	return hidmt_release(ptr, gs);
}

/* Is there state that a missing report would leave hanging? */
bool
hidmt_live(const struct hidmt_pointer *ptr, const struct hidmt_assembler *as,
    const struct hidmt_gstate *gs)
{
	return ptr->active || ptr->tap_candidate || hidmt_holds(ptr) ||
	    as->pending || gs->latched || gs->started;
}

/* A reset must release either a physical or a synthesized press. */
bool
hidmt_holds(const struct hidmt_pointer *ptr)
{
	return ptr->click_button != 0 || ptr->drag_held || ptr->drag3;
}

/*
 * Timer rule for tap and drag: a tap whose button is held and that got no
 * new touch by drag_deadline becomes a plain click.  Returns true when the
 * caller must report the left button up.  A drag in progress waits for its
 * touch to end.
 */
bool
hidmt_drag_expire(struct hidmt_pointer *ptr, uint64_t now)
{
	if (!ptr->drag_held || ptr->dragging || now < ptr->drag_deadline)
		return false;
	ptr->drag_held = false;
	ptr->drag_deadline = 0;
	return true;
}

/*
 * Timer rule for a device that has gone quiet.  now and last are the time
 * of this check and of the last report (microseconds).  A hybrid frame that
 * did not get its remaining reports within HIDMT_HYBRID_TIMEOUT_US is
 * dropped, and a frame lost this way (or earlier, as->lost) means the
 * contacts can no longer be tracked: everything is released.  Contacts that
 * stay silent for HIDMT_STALL_US are released too.  A release never
 * synthesises a tap.  Returns HIDMT_GESTURE_CANCEL when a swipe had begun
 * and sets *released when anything was dropped.  A touchpad that reports
 * continuously while a finger rests is assumed (Microsoft Precision
 * Touchpad); to be confirmed by hw.imt0.rawlog on the hardware.
 */
unsigned
hidmt_stall(struct hidmt_pointer *ptr, struct hidmt_assembler *as,
    struct hidmt_gstate *gs, uint64_t now, uint64_t last, bool *released)
{
	/* A three-finger drag may rest; it uses the longer drag limit. */
	const uint64_t limit = ptr->drag3 ? HIDMT_DRAG_STALL_US : HIDMT_STALL_US;
	bool silent = now >= last && now - last >= limit;

	*released = false;
	if (as->pending && (now < as->started ||
	    now - as->started > HIDMT_HYBRID_TIMEOUT_US)) {
		as->pending = false;
		as->drops++;
		as->lost = true;
		as->have_dropped = true;
		as->dropped_scantime = as->scantime;
	}
	if (!as->lost && !(silent && hidmt_live(ptr, as, gs)))
		return 0;
	as->lost = false;
	*released = true;
	return hidmt_reset(ptr, as, gs);
}
