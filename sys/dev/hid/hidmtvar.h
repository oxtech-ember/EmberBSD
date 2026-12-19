/* SPDX-License-Identifier: BSD-2-Clause */
/* Origin: EmberBSD Precision Touchpad feature-report safety metadata. */
#ifndef _DEV_HID_HIDMTVAR_H_
#define _DEV_HID_HIDMTVAR_H_

#include <dev/hid/hid.h>

#define HIDMT_MAX_CONTACTS 10

/*
 * Resolution of the contact policy.  Pointer motion (contact units / 8) and
 * the tap, scroll and gesture thresholds are set for the ELAN 04f3:31fd pad
 * (31 units/mm).  A pad with a lower resolution than HIDMT_MIN_UNITS_PER_MM
 * is converted when its contacts are decoded; other pads are unchanged.
 */
#define HIDMT_UNITS_PER_MM	31
#define HIDMT_MIN_UNITS_PER_MM	24

struct hidmt_slot {
	struct hid_location x, y, tip, confidence, id;
};

struct hidmt_config {
	int input_id, config_id;
	unsigned input_size, config_size, nslots;
	bool config_mode_only;
	int minx, maxx, miny, maxy;
	/*
	 * Conversion of a low-resolution pad to HIDMT_UNITS_PER_MM, the unit
	 * of the contact policy: (x - minx) * xnum / xden.  Zero xden: the
	 * reported coordinates are the contact units.
	 */
	int xnum, xden, ynum, yden;
	struct hid_location mode, count, button;
	/* Optional Scan Time; size is zero when the descriptor has none. */
	struct hid_location scantime;
	struct hidmt_slot slots[HIDMT_MAX_CONTACTS];
};

struct hidmt_contact {
	int x, y;
	unsigned id;
};

struct hidmt_frame {
	unsigned ncontacts, buttons;
	bool cancel_tap;
	struct hidmt_contact contacts[HIDMT_MAX_CONTACTS];
};

struct hidmt_pointer {
	unsigned click_button;	/* clickfinger choice until switch release */
	bool active, tap_candidate;
	unsigned id, tap_fingers;
	int x, y, startx, starty, remx, remy;
	uint64_t started;
	/*
	 * Tap and drag (HIDMT_TAP_DRAG): after a one-finger tap the left
	 * button stays down until drag_deadline.  A touch that starts before
	 * the deadline drags with it; the button goes up when that touch ends.
	 */
	bool drag_held, dragging;
	uint64_t drag_deadline;
	/*
	 * Three-finger drag (HIDMT_DRAG3): three contacts arm a drag at
	 * their mean position (drag3_x, drag3_y) at drag3_armed_at.  After
	 * HIDMT_DRAG3_SETTLE_US, travel beyond HIDMT_DRAG3_START presses the
	 * left button; it goes up when every finger is lifted.  drag3_ids
	 * are the armed contacts.  drag3_blocked keeps a touch sequence that
	 * had more than three contacts, scrolled, or got its third contact
	 * late from arming until every finger is lifted.
	 */
	bool drag3_armed, drag3, drag3_blocked;
	int drag3_x, drag3_y;
	unsigned drag3_ids[3];
	uint64_t drag3_armed_at;
	/*
	 * Drag with the mechanical button: a finger pressed the switch as
	 * the left button and holds it; a second contact (bdrag_id) moves
	 * the pointer from its own position (bdrag_x, bdrag_y).
	 */
	bool bdrag_valid;
	unsigned bdrag_id;
	int bdrag_x, bdrag_y, bdrag_remx, bdrag_remy;
	/* Two-finger scroll state; cleared with the rest on release. */
	bool scroll_valid, scrolling;
	unsigned scroll_id[2];
	int scroll_x, scroll_y;		/* sum of both contacts, last frame */
	int scroll_startx, scroll_starty;
	int scroll_remx, scroll_remy;
};

/*
 * Assembler for hybrid Precision Touchpad frames: the first report of a
 * frame carries Contact Count N > nslots, the following reports of the same
 * frame carry Contact Count 0 (and the same Scan Time) with the remaining
 * contacts.
 */
struct hidmt_assembler {
	bool pending, have_scantime, have_dropped;
	bool lost;			/* a pending frame was dropped; consumer clears */
	unsigned expected, have;
	unsigned scantime;		/* Scan Time of the pending frame */
	unsigned last_scantime;		/* Scan Time of the previous report */
	unsigned dropped_scantime;	/* Scan Time of the last dropped frame */
	uint64_t started;
	struct hidmt_frame frame;
	unsigned drops;			/* frames dropped by the assembler */
};

#define HIDMT_ASM_READY	0	/* *frame holds a complete frame */
#define HIDMT_ASM_MORE	1	/* report absorbed, need more reports */
#define HIDMT_ASM_ERROR	(-1)	/* malformed report, state reset */

/* An incomplete hybrid frame older than this (microseconds) is dropped. */
#define HIDMT_HYBRID_TIMEOUT_US	50000

/* Contacts silent for this long (microseconds) are released by hidmt_stall(). */
#define HIDMT_STALL_US		250000

/* Two-finger scroll parameters; all-zero means scrolling is off. */
struct hidmt_scroll {
	bool enable, natural;
	/* Precision-scroll units for a swipe over the whole pad height. */
	int scale;
	/* Pad height in contact units (maxy - miny). */
	int range;
};

struct hidmt_motion {
	int dx, dy;
	unsigned buttons;
	bool tap;
	/* wscons button bit: 1 = left, 4 = right */
	unsigned tap_button;
	/*
	 * Tap and drag ended with a second tap: after reporting buttons
	 * (left up), report one more left click (down and up).
	 */
	bool click_after;
	/*
	 * A three-finger drag owns this frame (HIDMT_DRAG3): scrolling and
	 * gestures must leave it alone.
	 */
	bool drag3;
	/*
	 * The second finger of a drag with the mechanical button moves the
	 * pointer in this frame: two-finger scrolling must leave it alone.
	 */
	bool bdrag;
	/* Precision scroll units for wsmouse_precision_scroll(). */
	int scroll_x, scroll_y;
	/*
	 * Three/four-finger gesture (hidmt_gesture_update()): a mask of
	 * HIDMT_GESTURE_* phases in the order END/CANCEL, BEGIN, UPDATE;
	 * gesture_fingers is valid with BEGIN, gesture_dx/dy (contact units,
	 * that is 1/8 pointer unit, dy positive upwards) with UPDATE.
	 */
	unsigned gesture;
	unsigned gesture_fingers;
	int gesture_dx, gesture_dy;
	/* Absolute pinch scale since candidate start, unsigned 16.16. */
	int gesture_scale;
};

#define HIDMT_GESTURE_BEGIN	0x01u
#define HIDMT_GESTURE_UPDATE	0x02u
#define HIDMT_GESTURE_END	0x04u
#define HIDMT_GESTURE_CANCEL	0x08u

/*
 * Mean contact travel (contact units) before a gesture begins: about
 * 1.3 mm on the ELAN 04f3:31fd pad (31 units/mm).  The first UPDATE
 * carries this distance, so a desktop that follows the fingers jumps by
 * it: keep it small, but well above the jitter of fingers at rest.
 */
#define HIDMT_GESTURE_START	40
/* Frames after a click in which a swipe candidate keeps re-anchoring. */
#define HIDMT_GESTURE_CLICK_SETTLE	3

struct hidmt_gconf {
	bool enable;
	bool drag3;			/* three contacts drag: no swipe */
	int start;			/* 0 means HIDMT_GESTURE_START */
};

struct hidmt_gstate {
	bool latched;			/* 3+ contacts seen, until all lift */
	bool started;			/* BEGIN has been sent */
	bool lifting;			/* swipe ended by a lift, until all lift */
	unsigned click_settle;		/* frames to re-anchor after a click */
	unsigned fingers;		/* 3 or 4 while a candidate exists */
	int startx, starty, lastx, lasty;
	/* Two-contact candidates arbitrate pinch against centroid scrolling. */
	bool two_valid, two_scroll;
	unsigned two_id[2];
	int64_t two_x, two_y;
	uint64_t two_distance;
	int pinch_scale;
};

/* Tap synthesis flags for hidmt_pointer_update(). */
#define HIDMT_TAP_LEFT	0x01u	/* one-finger tap → left button */
#define HIDMT_TAP_RIGHT	0x02u	/* two-finger tap → right button */
#define HIDMT_TAP_DRAG	0x04u	/* one-finger tap, then touch: left drag */
#define HIDMT_DRAG3	0x08u	/* three contacts move: left drag */
/*
 * Pointer motion in contact units, HIDMT_MOTION_SUBUNITS in one pointer
 * unit, for a consumer that scales it down and keeps the fraction.
 */
#define HIDMT_FINE_MOTION	0x10u

/* Contact units in one pointer unit. */
#define HIDMT_MOTION_SUBUNITS	8

/* Mean travel of three contacts (contact units) before a drag starts. */
#define HIDMT_DRAG3_START	50
/* Three contacts must stay this long before the press (microseconds). */
#define HIDMT_DRAG3_SETTLE_US	80000
/* The third contact must land this soon after the first (microseconds). */
#define HIDMT_DRAG3_LAND_US	200000

/* Time after a tap in which a new touch starts a drag (microseconds). */
#define HIDMT_DRAG_US	250000
/*
 * A drag whose touch sends no reports for this long is released (a lost
 * lift report).  Longer than HIDMT_STALL_US: some pads may stay silent
 * while a finger rests.
 */
#define HIDMT_DRAG_STALL_US	2000000

int	hidmt_height(const struct hidmt_config *);
int hidmt_parse(const void *, int, struct hidmt_config *);
int hidmt_decode(const struct hidmt_config *, const uint8_t *, unsigned,
    struct hidmt_frame *);
int hidmt_assemble(const struct hidmt_config *, struct hidmt_assembler *,
    const uint8_t *, unsigned, uint64_t, struct hidmt_frame *);
void hidmt_pointer_update(struct hidmt_pointer *, const struct hidmt_frame *,
    uint64_t, unsigned, struct hidmt_motion *);
void hidmt_pointer_update_scroll(struct hidmt_pointer *,
    const struct hidmt_frame *, uint64_t, unsigned,
    const struct hidmt_scroll *, struct hidmt_motion *);
void hidmt_gesture_update(struct hidmt_gstate *, const struct hidmt_gconf *,
    const struct hidmt_frame *, struct hidmt_motion *);
unsigned hidmt_release(struct hidmt_pointer *, struct hidmt_gstate *);
unsigned hidmt_reset(struct hidmt_pointer *, struct hidmt_assembler *,
    struct hidmt_gstate *);
bool hidmt_live(const struct hidmt_pointer *, const struct hidmt_assembler *,
    const struct hidmt_gstate *);
unsigned hidmt_stall(struct hidmt_pointer *, struct hidmt_assembler *,
    struct hidmt_gstate *, uint64_t, uint64_t, bool *);
bool hidmt_drag_expire(struct hidmt_pointer *, uint64_t);
bool hidmt_holds(const struct hidmt_pointer *);

#endif
