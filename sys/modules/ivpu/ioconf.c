/*	$NetBSD$	*/

/*
 * Hand-written ioconf for the ivpu module (cfdata for "ivpu* at pci?").
 * This mirrors the sys/modules/if_iwx form.
 */

#include <sys/param.h>
#include <sys/conf.h>
#include <sys/device.h>
#include <sys/mount.h>

CFDRIVER_DECL(ivpu, DV_DULL, NULL);

struct cfdriver * const cfdriver_ioconf_ivpu[] = {
	&ivpu_cd,
	NULL
};

extern struct cfattach ivpu_ca;

/* locators */
static int loc[2] = {
	-1, -1,
};

static const struct cfparent pspec0 = {
	"pci", "pci", DVUNIT_ANY
};

#define NORM FSTATE_NOTFOUND
#define STAR FSTATE_STAR

struct cfdata cfdata_ioconf_ivpu[] = {
    /* driver           attachment    unit state      loc   flags  pspec */
/*  0: ivpu* at pci? dev -1 function -1 */
    { "ivpu",		"ivpu",		 0, STAR, loc+  0,      0, &pspec0 },
    { NULL,		NULL,		 0,    0,    NULL,      0, NULL }
};

static struct cfattach * const ivpu_cfattachinit[] = {
	&ivpu_ca, NULL
};

const struct cfattachinit cfattach_ioconf_ivpu[] = {
	{ "ivpu", ivpu_cfattachinit, NULL },
	{ NULL, NULL, NULL }
};
