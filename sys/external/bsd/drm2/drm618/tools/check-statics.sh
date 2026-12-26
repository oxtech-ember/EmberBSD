#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
#
# check-statics.sh [drm2-dir]  -- the DEFINE_MUTEX/SPINLOCK/XARRAY_ALLOC/
# STATIC_SRCU objects of the built files must be exactly the ones in the
# tables of the modules:
#   - drmkms618: the table of drm618/drm618_statics.c, against the built
#     files of dist618 (not drm/ttm, not tools/not-built.txt) and the own
#     sources drm618/drm618_*.c; each of the i915 and Nouveau drivers is not
#     part of drmkms618;
#   - i915drm618: the table of drm618/drm618_i915_module.c, against the files
#     of drm618/files.i915drm618;
#   - drmkms618_ttm: the drm618_static_init_* declarations of
#     drm618/drm618_ttm_module.c, against dist618/drm/ttm.
# See include/drm618_statics.h.  Exit 0 and "ok" if they agree.
D=$(cd "${1:-$(dirname "$0")/../..}" && pwd)
objects() {
	grep -hE '^[[:space:]]*(static[[:space:]]+)?DEFINE_(MUTEX|SPINLOCK|XARRAY_ALLOC|STATIC_SRCU)\(' "$@" |
	    sed 's/.*DEFINE_[A-Z_]*(\([A-Za-z0-9_]*\)).*/\1/'
}
want=$(sed -n '/drm618-static-objects: begin/,/drm618-static-objects: end/p' "$D/drm618/drm618_statics.c" |
    sed -n 's/^[[:space:]]*X(\([A-Za-z0-9_]*\)).*/\1/p' | sort)
# Each owner has a separate module lifetime. Read each list in one pass.
have=$( (cd "$D/dist618" &&
    objects $(awk 'NR == FNR { omit[$1]; next }
        $1 ~ /^(drm|gpu)\/.*\.c$/ && $1 !~ /^drm\/(ttm|i915|nouveau)\// &&
        !($1 in omit) { print $1 }' "$D/drm618/tools/not-built.txt" MANIFEST.tsv)
    cd "$D/drm618" &&
    objects drm618_*.c) | sort)
module_objects() {
    sed -n 's/^void[[:space:]]*drm618_static_init_\([A-Za-z0-9_]*\)(void);.*/\1/p' "$1" | sort
}
want_ttm=$(module_objects "$D/drm618/drm618_ttm_module.c")
have_ttm=$( (cd "$D/dist618" && objects $(awk '$1 ~ /^drm\/ttm\/.*\.c$/ {print $1}' MANIFEST.tsv)) | sort)
want_i915=$(sed -n '/drm618-i915-static-objects: begin/,/drm618-i915-static-objects: end/p' \
    "$D/drm618/drm618_i915_module.c" | sed -n 's/^[[:space:]]*X(\([A-Za-z0-9_]*\)).*/\1/p' | sort)
have_i915=$( (cd "$D/../../.." && objects $(awk '$1 == "file" { print $2 }' "$D/drm618/files.i915drm618")) | sort)
want_nouveau=$(module_objects "$D/drm618/drm618_nouveau_module.c")
have_nouveau=$( (cd "$D/dist618/drm/nouveau" && objects $(cat "$D/../../../modules/nouveau618/sources")) | sort)
rc=0
if [ "$want" != "$have" ]; then
	echo "drmkms618 table:"; echo "$want"; echo "sources:"; echo "$have"; rc=1
fi
if [ "$want_ttm" != "$have_ttm" ]; then
	echo "drmkms618_ttm table:"; echo "$want_ttm"; echo "dist618/drm/ttm:"; echo "$have_ttm"; rc=1
fi
if [ "$want_i915" != "$have_i915" ]; then
	echo "i915drm618 table:"; echo "$want_i915"; echo "files.i915drm618:"; echo "$have_i915"; rc=1
fi
if [ "$want_nouveau" != "$have_nouveau" ]; then
	echo "nouveau618 table:"; echo "$want_nouveau"; echo "nouveau618 sources:"; echo "$have_nouveau"; rc=1
fi
if [ $rc = 0 ]; then echo ok; exit 0; fi
echo "check-statics: MISMATCH"; exit 1
