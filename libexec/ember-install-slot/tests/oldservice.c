/* SPDX-License-Identifier: BSD-2-Clause */
/* Do to one root what a rollback does to the service of an older client. */
#include "install.h"

int
main(int argc, char *argv[])
{
	if (argc != 2)
		return 2;
	if (!install_client_holds(argv[1]))
		install_stop_old_service(argv[1]);
	return 0;
}
