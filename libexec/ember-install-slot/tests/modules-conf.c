/* SPDX-License-Identifier: BSD-2-Clause */
/* Run against a private fixture tree as an unprivileged user. */
#include "install.h"

int
main(int argc, char **argv)
{
	if (argc != 4)
		return 2;
	install_rename_module(argv[1], argv[2], argv[3]);
	return 0;
}
