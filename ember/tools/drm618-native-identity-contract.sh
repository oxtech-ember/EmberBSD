#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Exercise the real DRM 6.18 registration with the shared native identity.
set -eu
src=${1:-$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)}
work=$(mktemp -d "${TMPDIR:-/tmp}/drm618-identity.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
identity="$src/sys/external/bsd/drm2/drm/drm_native_sysctl.c"
extract() {
	awk -v name="$1" -v type="$3" '
	    $0 ~ "^((static )?(void|int) )?" name "[(]" && $0 !~ /;[[:space:]]*$/ {
	        print type; sub(/^(static )?(void|int) /, ""); copying = 1
	    }
	    copying { print }
	    copying && /^}/ { exit }
	' "$2"
}
sed -n '/^struct drm_native_identity {/,/^};/p' "$identity" > "$work/identity-body.h"
extract drm_sysctl_identity_register "$identity" int >> "$work/identity-body.h"
extract drm_sysctl_identity_unregister "$identity" void >> "$work/identity-body.h"
extract drm_dev_register "$src/sys/external/bsd/drm2/dist618/drm/drm_drv.c" int > "$work/core-body.h"
extract drm_dev_unregister "$src/sys/external/bsd/drm2/dist618/drm/drm_drv.c" void >> "$work/core-body.h"
"${CC:-cc}" -std=c11 -D_XOPEN_SOURCE=700 -Wall -Wextra -Werror -pthread ${CFLAGS:-} \
	-I"$work" -I"$src/sys/external/bsd/drm2/include/drm" \
	"$src/ember/tools/drm618-native-identity-contract.c" -o "$work/contract"
"$work/contract"
