/* SPDX-License-Identifier: BSD-2-Clause */
/* The debug entry of a slot menu. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "install.h"

#define PLAIN "menu=Boot EmberBSD slot A:gop 2560x1600;rndseed /var/db/entropy-file;" \
    "boot bootpartd:netbsd\ndefault=1\ntimeout=0\n"
#define BOTH "menu=Boot EmberBSD slot A:gop 2560x1600;rndseed /var/db/entropy-file;" \
    "boot bootpartd:netbsd\nmenu=Boot EmberBSD slot A debug:gop 2560x1600;" \
    "rndseed /var/db/entropy-file;boot bootpartd:netbsd.debug/kernel\n" \
    "default=1\ntimeout=3\n"

static void
check(const char *old, const char *want, char slot, int debug, int rv)
{
	char out[1024];
	int got = install_debug_menu(old, out, sizeof(out), slot, debug);

	if (got != rv || (rv >= 0 && strcmp(out, want))) {
		fprintf(stderr, "menu %d, want %d:\n%s---\n%s", got, rv, out, want);
		assert(0);
	}
}

int
main(void)
{
	char small[64];

	check(PLAIN, BOTH, 'A', 1, 1);
	check(BOTH, BOTH, 'A', 1, 0);
	check(BOTH, PLAIN, 'A', 0, 1);
	check(PLAIN, PLAIN, 'A', 0, 0);
	/* Flags stay, and a chosen wait stays. */
	check("menu=Boot EmberBSD slot B:boot bootparte:netbsd -v\ntimeout=10\n",
	    "menu=Boot EmberBSD slot B:boot bootparte:netbsd -v\n"
	    "menu=Boot EmberBSD slot B debug:boot bootparte:netbsd.debug/kernel -v\n"
	    "timeout=10\n", 'B', 1, 1);
	check("menu=Boot EmberBSD slot B:boot bootparte:netbsd -v\ntimeout=3\n",
	    "menu=Boot EmberBSD slot B:boot bootparte:netbsd -v\ntimeout=3\n",
	    'B', 0, 0);
	check("menu=Boot EmberBSD slot A:boot bootpartd:netbsd",
	    "menu=Boot EmberBSD slot A:boot bootpartd:netbsd\n"
	    "menu=Boot EmberBSD slot A debug:boot bootpartd:netbsd.debug/kernel\n",
	    'A', 1, 1);
	/* A site menu without the slot entry is not rewritten. */
	check("menu=Other:boot netbsd\n", "", 'A', 1, -1);
	check("menu=Boot EmberBSD slot A:boot bootpartd:netbsd.old\n", "", 'A', 1, -1);
	check("menu=Boot EmberBSD slot A:boot netbsd\n", "", 'A', 1, -1);
	check(PLAIN, "", 'B', 1, -1);
	assert(install_debug_menu(PLAIN, small, sizeof(small), 'A', 1) == -1);
	puts("PASS: debug kernel menu entry");
	return 0;
}
