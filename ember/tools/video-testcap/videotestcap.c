/*
 * Origin: EmberBSD - a video(4) capture source without hardware.
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * A test module for the buffer lifetime rules of sys/dev/video.c.  A callout
 * delivers frames.  Each byte of a frame after the frame counter is the number
 * of the open session, so a test sees which session wrote a page.
 *
 * VIDIOC_S_FMT selects 1 to 8 rows, so the frame size can change.  A width of
 * 1 pixel stops the frames: then read() sleeps.  Each open resets both.
 */

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/callout.h>
#include <sys/device.h>
#include <sys/kmem.h>
#include <sys/module.h>
#include <sys/videoio.h>

#include <dev/video_if.h>

#define	TESTCAP_WIDTH	PAGE_SIZE
#define	TESTCAP_HEIGHT	3
#define	TESTCAP_MAXROWS	8
#define	TESTCAP_SIZE	(TESTCAP_WIDTH * TESTCAP_MAXROWS)

struct testcap_softc {
	device_t	sc_video;
	callout_t	sc_callout;
	uint8_t		*sc_frame;
	uint32_t	sc_count;
	uint8_t		sc_session;
	uint32_t	sc_rows;
	bool		sc_stalled;
	bool		sc_running;
};

static void
testcap_tick(void *arg)
{
	struct testcap_softc *sc = arg;
	struct video_payload payload;

	if (sc->sc_stalled)
		goto again;
	sc->sc_count++;
	memset(sc->sc_frame, sc->sc_session, TESTCAP_SIZE);
	memcpy(sc->sc_frame, &sc->sc_count, sizeof(sc->sc_count));
	payload.data = sc->sc_frame;
	payload.size = TESTCAP_WIDTH * sc->sc_rows;
	payload.frameno = sc->sc_count & 1;
	payload.end_of_frame = true;
	video_submit_payload(sc->sc_video, &payload);
again:
	if (sc->sc_running)
		callout_schedule(&sc->sc_callout, mstohz(20));
}

static int
testcap_open(void *arg, int flags)
{
	struct testcap_softc *sc = arg;

	sc->sc_session++;
	sc->sc_rows = TESTCAP_HEIGHT;
	sc->sc_stalled = false;
	return 0;
}

static void
testcap_close(void *arg)
{
}

static const char *
testcap_name(void *arg)
{

	return "videotestcap";
}

static int
testcap_get_format(void *arg, struct video_format *fmt)
{
	struct testcap_softc *sc = arg;

	memset(fmt, 0, sizeof(*fmt));
	fmt->pixel_format = VIDEO_FORMAT_YUY2;
	fmt->width = sc->sc_stalled ? 1 : TESTCAP_WIDTH / 2;
	fmt->height = sc->sc_rows;
	fmt->stride = TESTCAP_WIDTH;
	fmt->sample_size = TESTCAP_WIDTH * sc->sc_rows;
	return 0;
}

static int
testcap_set_format(void *arg, struct video_format *fmt)
{
	struct testcap_softc *sc = arg;

	sc->sc_stalled = fmt->width == 1;
	sc->sc_rows = uimax(1, uimin(fmt->height, TESTCAP_MAXROWS));
	return testcap_get_format(arg, fmt);
}

static int
testcap_start(void *arg)
{
	struct testcap_softc *sc = arg;

	sc->sc_running = true;
	callout_schedule(&sc->sc_callout, mstohz(20));
	return 0;
}

static int
testcap_stop(void *arg)
{
	struct testcap_softc *sc = arg;

	sc->sc_running = false;
	callout_halt(&sc->sc_callout, NULL);
	return 0;
}

static const struct video_hw_if testcap_hw_if = {
	.open = testcap_open,
	.close = testcap_close,
	.get_devname = testcap_name,
	.get_businfo = testcap_name,
	.get_format = testcap_get_format,
	.set_format = testcap_set_format,
	.try_format = testcap_get_format,
	.start_transfer = testcap_start,
	.stop_transfer = testcap_stop,
};

static void
testcap_attach(device_t parent, device_t self, void *aux)
{
	struct testcap_softc *sc = device_private(self);

	aprint_naive("\n");
	aprint_normal(": video test source\n");
	sc->sc_frame = kmem_alloc(TESTCAP_SIZE, KM_SLEEP);
	callout_init(&sc->sc_callout, CALLOUT_MPSAFE);
	callout_setfunc(&sc->sc_callout, testcap_tick, sc);
	sc->sc_video = video_attach_mi(&testcap_hw_if, self, sc);
}

static int
testcap_detach(device_t self, int flags)
{
	struct testcap_softc *sc = device_private(self);
	int error;

	error = config_detach_children(self, flags);
	if (error != 0)
		return error;
	sc->sc_running = false;
	callout_halt(&sc->sc_callout, NULL);
	callout_destroy(&sc->sc_callout);
	kmem_free(sc->sc_frame, TESTCAP_SIZE);
	return 0;
}

static const struct cfiattrdata testcap_videobus = { "videobus", 0, {
	{ NULL, NULL, 0 } } };
static const struct cfiattrdata * const testcap_attrs[] = {
	&testcap_videobus, NULL
};

CFDRIVER_DECL(videotestcap, DV_DULL, testcap_attrs);
CFATTACH_DECL_NEW(videotestcap, sizeof(struct testcap_softc),
    NULL, testcap_attach, testcap_detach, NULL);

static cfdata_t testcap_cfdata;
static device_t testcap_device;

MODULE(MODULE_CLASS_DRIVER, videotestcap, NULL);

static int
videotestcap_modcmd(modcmd_t cmd, void *arg)
{
	int error;

	switch (cmd) {
	case MODULE_CMD_INIT:
		error = config_cfdriver_attach(&videotestcap_cd);
		if (error != 0)
			return error;
		error = config_cfattach_attach(videotestcap_cd.cd_name,
		    &videotestcap_ca);
		if (error != 0) {
			(void)config_cfdriver_detach(&videotestcap_cd);
			return error;
		}
		testcap_cfdata = kmem_zalloc(sizeof(*testcap_cfdata),
		    KM_SLEEP);
		testcap_cfdata->cf_name = videotestcap_cd.cd_name;
		testcap_cfdata->cf_atname = videotestcap_ca.ca_name;
		testcap_cfdata->cf_fstate = FSTATE_NOTFOUND;
		testcap_device = config_attach_pseudo(testcap_cfdata);
		if (testcap_device != NULL)
			return 0;
		kmem_free(testcap_cfdata, sizeof(*testcap_cfdata));
		(void)config_cfattach_detach(videotestcap_cd.cd_name,
		    &videotestcap_ca);
		(void)config_cfdriver_detach(&videotestcap_cd);
		return ENXIO;
	case MODULE_CMD_FINI:
		error = config_detach(testcap_device, 0);
		if (error != 0)
			return error;
		kmem_free(testcap_cfdata, sizeof(*testcap_cfdata));
		(void)config_cfattach_detach(videotestcap_cd.cd_name,
		    &videotestcap_ca);
		(void)config_cfdriver_detach(&videotestcap_cd);
		return 0;
	default:
		return ENOTTY;
	}
}
