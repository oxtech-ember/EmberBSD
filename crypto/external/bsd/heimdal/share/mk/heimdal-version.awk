# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.

/^AC_INIT\(\[/ {
	init_count++
	rest = substr($0, 10)
	p_end = index(rest, "],[")
	if (p_end <= 1)
		next
	package = substr(rest, 1, p_end - 1)
	rest = substr(rest, p_end + 3)
	v_end = index(rest, "],")
	if (v_end <= 1)
		next
	version = substr(rest, 1, v_end - 1)
}

END {
	if (init_count != 1 ||
	    package == "" || version == "" ||
	    package !~ /^[A-Za-z0-9._ +-]+$/ ||
	    version !~ /^[A-Za-z0-9._+-]+$/) {
		print "invalid literal AC_INIT package/version in selected Heimdal configure.ac" > "/dev/stderr"
		exit 1
	}
	printf "#ifndef VERSION_HIDDEN\n#define VERSION_HIDDEN\n#endif\n"
	printf "VERSION_HIDDEN const char *heimdal_long_version = \"@(#)$Version: %s %s $\";\n", package, version
	printf "VERSION_HIDDEN const char *heimdal_version = \"%s %s\";\n", package, version
}
