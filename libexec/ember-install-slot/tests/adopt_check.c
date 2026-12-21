/* SPDX-License-Identifier: BSD-2-Clause */
/* Check the pure parts of adoption: labels, menus, paths and the EFI loader. */
#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "../adopt_check.h"

static void
pe(unsigned char *d, size_t n, unsigned machine)
{
	memset(d, 0, n);
	d[0] = 'M';
	d[1] = 'Z';
	d[0x3c] = 128;
	memcpy(d + 128, "PE\0\0", 4);
	d[132] = machine & 0xff;
	d[133] = machine >> 8;
	d[148] = 240;
	d[152] = 0x0b;
	d[153] = 0x02;
	d[220] = 10;
}

int
main(void)
{
	unsigned char loader[4096];
	char menu[1024];
	const char *args[] = {"console=plcom0", "-v"};

	assert(adopt_label_ok("ember-cix-main-b") && adopt_label_ok("EFI"));
	assert(!adopt_label_ok("") && !adopt_label_ok("EFI SYSTEM") && !adopt_label_ok("-x") &&
	    !adopt_label_ok("a\nb") && !adopt_label_ok(NULL));
	assert(!adopt_label_ok("0123456789012345678901234567890123456"));
	assert(adopt_provider_ok("none") && adopt_provider_ok("bcm2712-pm"));
	assert(!adopt_provider_ok("none\n") && !adopt_provider_ok("-x") && !adopt_provider_ok("A"));

	assert(adopt_arg_ok("aarch64", "-v") && adopt_arg_ok("x86_64", "-v"));
	assert(adopt_arg_ok("aarch64", "console=plcom0"));
	assert(!adopt_arg_ok("x86_64", "console=com0"));
	assert(!adopt_arg_ok("aarch64", "console=plcom0\nmenu=x") && !adopt_arg_ok("aarch64", "-s"));
	assert(!adopt_arg_ok("aarch64", "console="));

	assert(adopt_path_ok("etc/rc.conf") && adopt_path_ok("etc/ifconfig.*") &&
	    adopt_path_ok("var/osv"));
	assert(!adopt_path_ok("/etc/rc.conf") && !adopt_path_ok("etc/../x") &&
	    !adopt_path_ok("etc//x") && !adopt_path_ok("./etc") && !adopt_path_ok("etc/x y") &&
	    !adopt_path_ok("") && !adopt_path_ok("etc/"));
	assert(adopt_path_reserved("etc/fstab") && adopt_path_reserved("netbsd") &&
	    adopt_path_reserved("var/db/ember-update/state.json") && adopt_path_reserved("usr/sbin/x") &&
	    adopt_path_reserved("dev"));
	assert(!adopt_path_reserved("etc/rc.conf") && !adopt_path_reserved("var/osv") &&
	    !adopt_path_reserved("etc/fstab.local") && !adopt_path_reserved("netbsd.old"));

	assert(!strcmp(adopt_loader_name("aarch64"), "bootaa64.efi"));
	assert(!strcmp(adopt_loader_name("x86_64"), "bootx64.efi"));
	assert(adopt_loader_name("earmv7hf") == NULL && adopt_loader_name(NULL) == NULL);

	pe(loader, sizeof(loader), 0xaa64);
	assert(adopt_efi_ok(loader, sizeof(loader), "aarch64"));
	assert(!adopt_efi_ok(loader, sizeof(loader), "x86_64"));
	assert(!adopt_efi_ok(loader, 100, "aarch64"));
	loader[220] = 11;
	assert(!adopt_efi_ok(loader, sizeof(loader), "aarch64"));
	loader[220] = 10;
	memcpy(loader + 2000, "EFIBOOT_SLOT_TEST_ONLY", 22);
	assert(!adopt_efi_ok(loader, sizeof(loader), "aarch64"));
	pe(loader, sizeof(loader), 0x8664);
	assert(adopt_efi_ok(loader, sizeof(loader), "x86_64"));
	loader[0] = 'X';
	assert(!adopt_efi_ok(loader, sizeof(loader), "x86_64"));

	/* Partition 4 is bootpartd; the aarch64 kernel names its root by label. */
	assert(adopt_menu(menu, sizeof(menu), 'A', 4, "ember-cix-main", "aarch64", args, 2) > 0);
	assert(!strcmp(menu, "menu=Boot EmberBSD slot A:boot bootpartd:netbsd console=plcom0 -v "
	    "root=NAME=ember-cix-main\ndefault=1\ntimeout=0\n"));
	assert(adopt_menu(menu, sizeof(menu), 'B', 5, "newroot-b", "x86_64", NULL, 0) > 0);
	assert(!strcmp(menu, "menu=Boot EmberBSD slot B:boot bootparte:netbsd\n"
	    "default=1\ntimeout=0\n"));
	assert(adopt_menu(menu, sizeof(menu), 'C', 4, "x", "x86_64", NULL, 0) < 0);
	assert(adopt_menu(menu, sizeof(menu), 'A', 0, "x", "x86_64", NULL, 0) < 0);
	assert(adopt_menu(menu, sizeof(menu), 'A', 17, "x", "x86_64", NULL, 0) < 0);
	assert(adopt_menu(menu, 20, 'A', 1, "x", "x86_64", NULL, 0) < 0);
	return 0;
}
