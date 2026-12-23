#!/bin/sh
# Build a target kernel and its matched modules, images and device trees.
set -eu
unset EMBER_VERSION
src=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
fail() { echo "$*" >&2; exit 1; }
[ "$#" -ge 1 ] && [ "$#" -le 2 ] ||
    fail 'usage: build-kernel.sh ABSOLUTE_OUTPUT [CONFIG | ABSOLUTE_CONFIG_PATH] | --outputs [CONFIG]; see ember/image/ for boot sets and sets postprocessing'
out=$1
# EMBER_KERNEL_TARGET names the SDK target of the kernel.
target=${EMBER_KERNEL_TARGET:-aarch64}
check_modules=
lyra_dtb=rk3506b-luckfox-lyra-zero-w.dtb
case "$target" in
aarch64)
    # kernel_image: the build also publishes netbsd-CONFIG.img.
    machine=evbarm arch=aarch64 default_config=EMBER64 kernel_image=yes
    # The board modules built against each kernel.
    modules='bcm2712btcom bcmexpgpio rp1wmcodec rpi5button'
    case ${2:-$default_config} in
    EMBER64_A133|EMBER64_A133_DEBUG)
        modules="$modules sun50i_a133_camera" ;;
    esac ;;
earmv7hf)
    machine=evbarm arch=earmv7hf default_config=GENERIC kernel_image=yes
    modules='' ;;
amd64)
    machine=amd64 arch=x86_64 default_config=GENERIC kernel_image=no
    # The two DRM cores export overlapping symbols. Build one display stack
    # and clear the other when reusing an output directory across profiles.
    drm618_modules='drmkms618 drmkms618_sched drmkms618_ttm efidrm618 nouveau618'
    # The DRM 6.18 modules that this configuration does not install are still
    # compiled, so that a change elsewhere in the tree cannot break them unseen.
    case ${2:-$default_config} in
    GENERIC_ARL_DRM618|GENERIC_ARL_DRM618_DEBUG)
        modules="$drm618_modules usbverbose"
        check_modules=i915drm618 ;;
    MSI_VECTOR_17HX_DRM618|MSI_VECTOR_17HX_DRM618_DEBUG)
        modules="$drm618_modules if_iwx ivpu usbverbose"
        check_modules=i915drm618 ;;
    *) modules='efidrm usbverbose'
        check_modules="$drm618_modules i915drm618" ;;
    esac ;;
*) fail 'EMBER_KERNEL_TARGET must be aarch64, amd64 or earmv7hf' ;;
esac
# --outputs [CONFIG]: print the kernel files of a build for this target, one
# per line, and build nothing. The SDK plan reads them.
if [ "$out" = --outputs ]; then
    config=${2:-$default_config}
    config=${config##*/}
    case "$config" in ''|*[!A-Za-z0-9_]*) fail 'invalid kernel configuration' ;; esac
    printf 'netbsd-%s\n' "$config"
    [ "$kernel_image" = no ] || printf 'netbsd-%s.img\n' "$config"
    if [ "$target" = earmv7hf ]; then
        printf 'netbsd-%s.ub\n%s\n' "$config" "$lyra_dtb"
    fi
    exit 0
fi
# CONFIG names a configuration of sys/arch/MACHINE/conf. A local trial
# configuration is given by its absolute path.
conf_dir="$src/sys/arch/$machine/conf"
config_arg=${2:-$default_config}
config=${config_arg##*/}
case "$out" in /*) ;; *) fail 'output must be an absolute path' ;; esac
case "$config" in ''|*[!A-Za-z0-9_]*) fail 'invalid kernel configuration' ;; esac
case "$config_arg" in
/*)
    case "$config_arg" in *[!A-Za-z0-9_./+@%=-]*) fail 'invalid kernel configuration path' ;; esac
    # The kernel objects and outputs are named by the configuration name.
    [ ! -e "$conf_dir/$config" ] ||
        fail "the external configuration has the name of the OS configuration $config"
    [ -f "$config_arg" ] || fail 'kernel configuration missing' ;;
*/*) fail 'give a configuration name or an absolute configuration path' ;;
*) [ -f "$conf_dir/$config" ] || fail 'kernel configuration missing' ;;
esac
sets_objects=${EMBER_KERNEL_SETS_OBJECTS:-}
sets_tools=${EMBER_KERNEL_SETS_TOOLS:-}
sets_routing=${EMBER_KERNEL_SETS_ROUTING:-}
sets_postprocess=no
boot_set=${EMBER_KERNEL_BOOT_SET:-}
if [ -n "$boot_set" ]; then
    case $boot_set:$target in
    msi-vector-17hx-amd64:amd64|msi-vector-17hx-amd64-drm618:amd64) ;;
    a133-ys-m33:aarch64) ;;
    *) fail 'EMBER_KERNEL_BOOT_SET requires an msi-vector-17hx-amd64 profile on amd64 or a133-ys-m33 on aarch64' ;;
    esac
    [ -z "$sets_objects$sets_tools$sets_routing" ] ||
        fail 'a release boot set requires a kernel build, not sets postprocessing'
    boot_tool="$src/ember/tools/boot-set.py"
    boot_python="${EMBER_HOST_PREFIX:-}/bin/python3.15"
    case ${EMBER_HOST_PREFIX:-} in
    /*) [ -x "$boot_python" ] || fail 'selected prefix lacks its Python 3.15';;
    *) fail 'set EMBER_HOST_PREFIX to the selected native prefix';;
    esac
    modules=$("$boot_python" -B "$boot_tool" --profile "$boot_set" --list-modules "$config_arg") ||
        fail 'boot set requires the kernel configuration of the release profile'
    # The profile can install a module that other builds only compile.
    unlisted=
    for module in $check_modules; do
        case " $modules " in
        *" $module "*) ;;
        *) unlisted="$unlisted $module" ;;
        esac
    done
    check_modules=$unlisted
    release_git=$(command -v git) || fail 'a release boot set requires Git'
    release_revision=$("$release_git" -C "$src" rev-parse --verify 'HEAD^{commit}')
    check_release_source() {
        release_head=$("$release_git" -C "$src" rev-parse --verify 'HEAD^{commit}') ||
            fail 'cannot read the OS source commit'
        release_status=$("$release_git" -C "$src" status --porcelain --untracked-files=normal) ||
            fail 'cannot check the OS source checkout'
        [ "$release_head" = "$release_revision" ] && [ -z "$release_status" ] ||
            fail 'a release boot set requires a clean, unchanged OS checkout'
    }
    check_release_source
fi
# A release boot set for efiboot also carries the debug kernel of its
# configuration, so that the two kernels of a machine always come from one
# commit. A U-Boot slot selector has no menu to choose it.
debug_config=
debug_obj=
if [ -n "$boot_set" ] && [ "$target" = amd64 ] && [ -f "$conf_dir/${config}_DEBUG" ]; then
    debug_config=${config}_DEBUG
fi
if [ -n "$sets_objects$sets_tools$sets_routing" ]; then
    [ -n "$sets_objects" ] && [ -n "$sets_tools" ] && [ -n "$sets_routing" ] ||
        fail 'set all of EMBER_KERNEL_SETS_OBJECTS, EMBER_KERNEL_SETS_TOOLS and EMBER_KERNEL_SETS_ROUTING together'
    [ "$config_arg" = "$default_config" ] ||
        fail 'sets kernel postprocess only accepts the target release default configuration'
    case "$target" in aarch64|earmv7hf) ;; *) fail 'sets kernel postprocess requires aarch64 or earmv7hf';; esac
    for value in "$sets_objects" "$sets_tools" "$sets_routing"; do
        case "$value" in
        /*) case "$value" in *[!A-Za-z0-9_./+@%=-]*) fail 'invalid sets path';; esac;;
        *) fail 'sets paths must be absolute';;
        esac
    done
    [ -d "$sets_objects" ] && [ -d "$sets_tools" ] && [ -d "$sets_routing" ] ||
        fail 'sets object, tool and routing directories must exist'
    sets_objects=$(CDPATH= cd -- "$sets_objects" && pwd -P)
    sets_tools=$(CDPATH= cd -- "$sets_tools" && pwd -P)
    sets_routing=$(CDPATH= cd -- "$sets_routing" && pwd -P)
    case "$sets_objects/" in "$src/"*) fail 'sets object directory must be outside the OS source';; esac
    case "$sets_tools/" in "$src/"*) fail 'sets tool directory must be outside the OS source';; esac
    case "$sets_routing/" in "$sets_tools/"*) ;; *) fail 'sets routing must be inside the selected sets TOOLDIR';; esac
    case "$sets_objects/" in "$sets_tools/"*) fail 'sets object and tool directories overlap';; esac
    case "$sets_tools/" in "$sets_objects/"*) fail 'sets object and tool directories overlap';; esac
    sets_kernel_obj="$sets_objects/kernels/$config"
    [ -d "$sets_objects/kernels" ] && [ ! -L "$sets_objects/kernels" ] &&
        [ -d "$sets_kernel_obj" ] && [ ! -L "$sets_kernel_obj" ] &&
        [ -f "$sets_kernel_obj/netbsd" ] && [ ! -L "$sets_kernel_obj/netbsd" ] ||
        fail 'sets kernel object directory or netbsd kernel is missing or unsafe'
    [ -x "$sets_tools/bin/nbmake-$machine" ] && [ -f "$sets_tools/bin/nbmake-$machine" ] ||
        fail 'sets TOOLDIR lacks its target nbmake'
    [ -f "$sets_routing/contract" ] && [ -x "$sets_routing/make" ] && [ -x "$sets_routing/sh" ] ||
        fail 'sets native routing lacks its contract, make or shell wrapper'
    [ ! -e "$sets_kernel_obj/netbsd.img" ] || [ ! -L "$sets_kernel_obj/netbsd.img" ] ||
        fail 'sets kernel image must not be a symbolic link'
    [ -f "$sets_kernel_obj/netbsd.img" ] || fail 'sets kernel image is missing'
    if [ "$target" = earmv7hf ]; then
        [ -f "$sets_kernel_obj/netbsd.ub" ] && [ ! -L "$sets_kernel_obj/netbsd.ub" ] ||
            fail 'sets ARMv7 U-Boot kernel is missing or unsafe'
    fi
    sets_postprocess=yes
fi
if [ -n "$boot_set" ]; then
    out_parent=$(CDPATH= cd -- "$(dirname -- "$out")" && pwd -P) ||
        fail 'boot set output parent must exist'
    out="$out_parent/$(basename -- "$out")"
    case "$out_parent/" in "$src/"*) fail 'boot set output must be outside the source tree';; esac
    # An old object tree can contain modules from another source revision.
    mkdir "$out" || fail 'a release boot set requires a new build output directory'
else
    mkdir -p "$out"
fi
out=$(CDPATH= cd -- "$out" && pwd -P)
case "$out/" in //|"$src/"*) fail 'output must be outside the source tree' ;; esac
if [ "$sets_postprocess" = yes ]; then
    case "$out/" in "$sets_objects/"*|"$sets_tools/"*) fail 'kernel postprocess output must not overlap sets objects or tools';; esac
    case "$sets_objects/" in "$out/"*) fail 'kernel postprocess output must not contain sets objects';; esac
    case "$sets_tools/" in "$out/"*) fail 'kernel postprocess output must not contain sets tools';; esac
fi
mkdir "$out/.build-lock" 2>/dev/null || fail 'output is already in use (or has a stale .build-lock)'
# The tools and objects of an output belong to one target machine.
target_record="$out/.ember-kernel-target"
if [ -f "$target_record" ] && [ "$(cat "$target_record")" != "$target" ]; then
    rmdir "$out/.build-lock"
    fail "output holds a $(cat "$target_record") build; use another output for $target"
fi
printf '%s\n' "$target" > "$target_record"
stage=
success=no
clear_outputs() {
    rm -f "$out/netbsd-$config" "$out/netbsd-$config.img"
    rm -rf "$out/netbsd.debug"
    if [ "$target" = aarch64 ]; then
        rm -f "$out/bcm2837-rpi-zero-2-w.dtb" "$out/sun60i-a733-orangepi-zero4.dtb" \
            "$out/sun60i-a733-orangepi-zero3w.dtb" \
            "$out/sun60i-a733-orangepi-zero3w-diagnostic.dtb" \
            "$out/sun60i-a733-orangepi-zero4-graphics.dtb" \
            "$out/sun60i-a733-orangepi-zero4-npu-observe.dtb" \
            "$out/sun50i-a133-ys-m33.dtb"
        # Also remove if_cemac_acpi.kmod: EMBER64 has CEMAC built in.
        rm -f "$out/if_cemac_acpi.kmod"
    fi
    if [ "$target" = earmv7hf ]; then
        rm -f "$out/netbsd-$config.ub" "$out/$lyra_dtb"
    fi
    case "$target" in
    amd64) outputs="efidrm $drm618_modules i915drm618 usbverbose if_iwx ivpu" ;;
    *) outputs=$modules ;;
    esac
    for module in $outputs; do
        rm -f "$out/$module.kmod"
    done
}
cleanup() {
    test "$success" = yes || clear_outputs
    test -z "$stage" || rm -rf "$stage"
    rmdir "$out/.build-lock"
}
trap cleanup EXIT
# mksh can skip the EXIT trap after a signal trap. Clean up here.
trap 'cleanup; trap - EXIT; exit 1' HUP INT TERM
# Never expose an earlier candidate or a partially copied result after failure.
clear_outputs
llvm_source=${EMBER_LLVM_SOURCE:-}
case "$llvm_source" in
/*) case "$llvm_source" in *[!A-Za-z0-9_./+@%=-]*) fail 'invalid EMBER_LLVM_SOURCE path';; esac;;
*) fail 'set EMBER_LLVM_SOURCE to the absolute Ports-prepared LLVM root';;
esac
[ -f "$llvm_source/runtimes/CMakeLists.txt" ] &&
    [ -f "$llvm_source/compiler-rt/lib/builtins/int_lib.h" ] ||
    fail 'EMBER_LLVM_SOURCE does not contain the prepared compiler-rt sources'
export EMBER_LLVM_SOURCE
# The host yacc in tools builds from the byacc source prepared by Ports.
byacc_source=${EMBER_BYACC_SOURCE:-}
case "$byacc_source" in
/*) case "$byacc_source" in *[!A-Za-z0-9_./+@%=-]*) fail 'invalid EMBER_BYACC_SOURCE path';; esac;;
*) fail 'set EMBER_BYACC_SOURCE to the absolute Ports-prepared byacc source';;
esac
[ -f "$byacc_source/emberbsd-prepared-source.json" ] && [ -f "$byacc_source/main.c" ] ||
    fail 'EMBER_BYACC_SOURCE does not contain the prepared byacc source'
# The tools phase builds the host ASN.1 compiler from the common Heimdal source.
heimdal_source=${EMBER_HEIMDAL_SOURCE:-}
case "$heimdal_source" in
/*) case "$heimdal_source" in *[!A-Za-z0-9_./+@%=-]*) fail 'invalid EMBER_HEIMDAL_SOURCE path';; esac;;
*) fail 'set EMBER_HEIMDAL_SOURCE to the absolute Ports-prepared Heimdal source';;
esac
[ -f "$heimdal_source/emberbsd-prepared-source.json" ] && [ -d "$heimdal_source/lib/asn1" ] ||
    fail 'EMBER_HEIMDAL_SOURCE does not contain the prepared Heimdal source'
# A kernel with libz reads the prepared common zlib source of the base
# system. The EMBER kernels do not; ember/shared-sources.json names the
# configurations that do.
zlib_source=${EMBER_ZLIB_SOURCE:-}
case "$zlib_source" in
'') ;;
/*) case "$zlib_source" in *[!A-Za-z0-9_./+@%=-]*) fail 'invalid EMBER_ZLIB_SOURCE path';; esac
    for input in zlib.h zconf.h zutil.h inflate.c inftrees.c emberbsd-prepared-source.json; do
        [ -f "$zlib_source/$input" ] ||
            fail "EMBER_ZLIB_SOURCE is missing prepared zlib input: $input"
    done;;
*) fail 'EMBER_ZLIB_SOURCE must be the absolute Ports-prepared zlib source';;
esac
mode=${EMBER_BUILD_MODE:-cross}
compiler_family=${EMBER_COMPILER_FAMILY:-clang}
case "$compiler_family" in
clang|gcc) ;;
*) fail 'EMBER_COMPILER_FAMILY must be clang or gcc' ;;
esac
if [ "$mode" = auto ]; then
    mode=cross
    if [ "$(uname -s)" = NetBSD ] && [ "$(uname -p)" = "$arch" ]; then
        mode=native
    fi
fi
case "$mode" in
native)
    [ "$(uname -s)" = NetBSD ] && [ "$(uname -p)" = "$arch" ] ||
        fail "native mode requires a $arch NetBSD host; use EMBER_BUILD_MODE=cross"
    ;;
cross) ;;
*) fail 'EMBER_BUILD_MODE must be auto, native or cross' ;;
esac
[ -f "$src/tools/Makefile" ] && [ -f "$src/share/mk/bsd.own.mk" ] ||
    fail 'kernel builds require a full source export, including tools and share/mk'
case ${EMBER_EXTERNAL_TOOLCHAIN:-} in
/*) ;;
*) fail 'set EMBER_EXTERNAL_TOOLCHAIN to the absolute selected target compiler prefix';;
esac
sdk_source=${EMBERBSD_SDK_SOURCE:-}
host_prefix=${EMBER_HOST_PREFIX:-}
host_family=${EMBER_HOST_COMPILER_FAMILY:-clang}
case "$sdk_source" in /*) ;; *) fail 'set EMBERBSD_SDK_SOURCE to the SDK source root';; esac
case "$host_prefix" in /*) ;; *) fail 'set EMBER_HOST_PREFIX to the selected native prefix';; esac
case "$host_family" in clang|gcc) ;; *) fail 'EMBER_HOST_COMPILER_FAMILY must be clang or gcc';; esac
native_check="$sdk_source/scripts/run-native-check.py"
[ -f "$native_check" ] || fail 'SDK source lacks the shared native-check runner'
native_os="$sdk_source/scripts/run-native-os.py"
[ -f "$native_os" ] || fail 'SDK source lacks the shared native-OS runner'
python="$host_prefix/bin/python3.15"
[ -x "$python" ] || fail 'selected prefix lacks its Python 3.15'
if [ "$sets_postprocess" = yes ]; then
    "$python" - "$sets_kernel_obj/netbsd" "$target" <<'PY'
import sys
with open(sys.argv[1], 'rb') as stream:
    header = stream.read(20)
if len(header) != 20 or header[:4] != b'\x7fELF' or header[5] != 1:
    raise SystemExit('sets kernel is not a little-endian ELF image')
expected = {'aarch64': (2, 183), 'earmv7hf': (1, 40)}[sys.argv[2]]
if (header[4], int.from_bytes(header[18:20], 'little')) != expected:
    raise SystemExit('sets kernel ELF class or machine does not match the requested target')
PY
fi
host_sysroot=${EMBER_HOST_SYSROOT:-}
case "$host_sysroot" in
    '') ;;
    /*) [ -d "$host_sysroot" ] || fail 'EMBER_HOST_SYSROOT directory missing' ;;
    *) fail 'EMBER_HOST_SYSROOT must be an absolute path' ;;
esac
host_abi=
if [ -n "$host_sysroot" ]; then
    case "$host_sysroot" in *[!A-Za-z0-9_./+@-]*) fail 'invalid host sysroot path' ;; esac
    host_abi="-isysroot $host_sysroot"
fi
run_native_os() {
    "$python" "$native_os" --host-prefix "$host_prefix" \
        --host-abi-cflags="$host_abi" --host-abi-cxxflags="$host_abi" \
        --host-abi-cppflags="$host_abi" --host-abi-ldflags="$host_abi" \
        --compiler-family "$host_family" --source "$src" \
        --routing "$native_routing" --cwd "$(pwd -P)" "$@"
}
run_artifact_check() {
    log=$1
    shift
    # Preserve the wrapper's overwrite behavior while the SDK creates the
    # current check log exclusively. Only our two named output logs reach here.
    rm -f "$log"
    "$python" "$native_check" --host-prefix "$host_prefix" \
        --compiler-family "$host_family" \
        --cppflag="-I$host_prefix/include" --ldflag="-L$host_prefix/lib" \
        --ldflag="-Wl,-rpath,$host_prefix/lib" \
        --tool python --cwd "$src" --bindings "$out/native-check-commands" \
        --log "$log" -- "$@"
}
jobs=$(PYTHONPATH="$sdk_source/src" "$python" -B -c '
import os, sys
from emberbsd_sdk.cpu_capacity import resolve_jobs
from emberbsd_sdk.errors import SDKError
try:
    print(resolve_jobs(os.environ.get("NETBSD2_JOBS"), option="NETBSD2_JOBS"))
except SDKError as exc:
    print(exc, file=sys.stderr)
    sys.exit(2)
') || fail 'cannot select build parallelism; set NETBSD2_JOBS if CPU capacity is unavailable'
# These caller-owned bindings contain generated routing, not build objects.
# Refresh them once under .build-lock, because the selected flags or the OS
# native-tool contract can change between invocations. The SDK still
# validates their reuse within this invocation.
rm -rf "$out/native-check-commands" "$out/native-build-tools"
native_routing=$out/native-build-tools
if [ "$sets_postprocess" = yes ]; then native_routing=$sets_routing; fi
stage=$(mktemp -d "$out/.artifacts.XXXXXX")
: > "$out/build.log"
if [ "$sets_postprocess" = yes ]; then
    kernel_obj=$sets_kernel_obj
    make="$sets_tools/bin/nbmake-$machine"
else
kernel_obj="$out/obj/kernels/$config"
# The kernel records its source revision in kern.buildinfo. The builder reads
# it from the Git checkout of this source tree; a caller cannot supply another.
[ -z "${BUILDINFO+x}" ] ||
    fail 'BUILDINFO is not an input: the kernel records the revision of its Git checkout'
git_top=$(git -C "$src" rev-parse --show-toplevel 2>/dev/null) || git_top=
[ "$git_top" = "$src" ] || fail 'build the kernel from a Git checkout of the OS source'
revision=$(git -C "$src" rev-parse -q --verify 'HEAD^{commit}') ||
    fail 'the OS source checkout has no commit'
# Uncommitted changes of tracked files are part of the built source.
git -C "$src" diff --quiet HEAD -- || revision="$revision-modified"
buildinfo="EmberBSD:$revision"
# MKREPRO removes host paths, user, host, build number and build time.
# Use MKREPRO_TIMESTAMP if set. Else use the time of the source commit.
repro_timestamp=${MKREPRO_TIMESTAMP:-}
if [ -z "$repro_timestamp" ]; then
    repro_timestamp=$(git -c log.showSignature=false -C "$src" log -1 --format=%ct HEAD) ||
        fail 'cannot read the source commit time; set MKREPRO_TIMESTAMP'
fi
case $repro_timestamp in ''|*[!0-9]*) fail 'invalid MKREPRO_TIMESTAMP';; esac
# build.sh handles both a native build host and cross compilation. Its generated
# wrapper retains target settings and the shared runner's native HOST_* flags.
set -- -U -u -j"$jobs" -c "$compiler_family" -m "$machine" -a "$arch" \
    -O "$out/obj" -T "$out/tools" -D "$out/dest" \
    -V "KERNOBJDIR=$out/obj/kernels" -V MKCROSSGDB=no \
    -V "EMBER_LLVM_SOURCE=$llvm_source" -V "EMBER_BYACC_SOURCE=$byacc_source" \
    -V "EMBER_HEIMDAL_SOURCE=$heimdal_source" \
    -V "EXTERNAL_TOOLCHAIN=$EMBER_EXTERNAL_TOOLCHAIN" -V TOOLCHAIN_MISSING=yes \
    -V MKREPRO=yes -V "MKREPRO_TIMESTAMP=$repro_timestamp"
case ${EMBER_HOST_BFD_CONFIG:-} in
/*) [ -f "$EMBER_HOST_BFD_CONFIG" ] || fail 'common host BFD configuration missing';;
*) fail 'EMBER_HOST_BFD_CONFIG must be an absolute file path';;
esac
set -- "$@" -V "EMBER_HOST_BFD_CONFIG=$EMBER_HOST_BFD_CONFIG"
if [ -n "$zlib_source" ]; then set -- "$@" -V "EMBER_ZLIB_SOURCE=$zlib_source"; fi
set -- "$@" -V "BUILDINFO=$buildinfo"
# The debug kernel is built by the same tools and from the same source.
debug_kernels=
if [ -n "$debug_config" ]; then
    debug_obj="$out/obj/kernels/$debug_config"
    debug_kernels="kernel=$debug_config"
fi
# newvers.mk does not track BUILDINFO or MKREPRO_TIMESTAMP under -u. Remember
# the values accepted by the previous successful kernel build and invalidate
# only the version object when they change (or its outputs are missing).
version_record="$kernel_obj/.ember-version-inputs"
# Objects of a build without this record can hold host paths, and make -u
# does not rebuild objects for new flags. Remove the object directory one
# time. An empty record prevents a second removal after a failed build.
if [ ! -f "$version_record" ]; then
    rm -rf "$kernel_obj"
    mkdir -p "$kernel_obj"
    : > "$version_record"
fi
previous_version=
if [ -f "$version_record" ]; then
    previous_version=$(cat "$version_record"; printf 'x')
fi
current_version=$(printf '%s\n%s' "$repro_timestamp" "$buildinfo"; printf 'x')
if [ ! -f "$version_record" ] || [ "$previous_version" != "$current_version" ] ||
    [ ! -f "$kernel_obj/vers.c" ] || [ ! -f "$kernel_obj/vers.o" ]; then
    rm -f "$kernel_obj/vers.c" "$kernel_obj/vers.o"
fi
(cd "$src"; run_native_os --log "$out/build.log" --append-log --build-sh -- "$@" tools "kernel=$config_arg" $debug_kernels)
printf '%s\n%s' "$repro_timestamp" "$buildinfo" > "$version_record.new"
mv -f "$version_record.new" "$version_record"
fi
# Keep using the native routing, tools and objects selected by the sets build
# when postprocessing; normal builds use the private tools and kernel objects.
PATH="$native_routing:$host_prefix/bin:$host_prefix/sbin:$host_prefix/gnu/bin"
export PATH
if [ "$sets_postprocess" != yes ]; then make="$out/tools/bin/nbmake-$machine"; fi
if [ -n "$boot_set" ]; then
    [ -f "$kernel_obj/netbsd" ] && [ ! -L "$kernel_obj/netbsd" ] ||
        fail 'boot set kernel must be a regular build output'
    if [ -n "$debug_config" ]; then
        [ -f "$debug_obj/netbsd" ] && [ ! -L "$debug_obj/netbsd" ] ||
            fail 'boot set debug kernel must be a regular build output'
    fi
fi
cp "$kernel_obj/netbsd" "$stage/netbsd-$config"
[ "$kernel_image" = no ] || cp "$kernel_obj/netbsd.img" "$stage/netbsd-$config.img"
# Select the native toolchain once for the complete artifact group.
selected="EMBER_BYACC_SOURCE=$byacc_source EMBER_HEIMDAL_SOURCE=$heimdal_source"
[ -z "$zlib_source" ] || selected="$selected EMBER_ZLIB_SOURCE=$zlib_source"
run_native_os --log "$out/build.log" --append-log --shell -- \
    "$src/ember/tools/kernel-artifacts.sh" "$src" "$out" "$stage" "$target" \
    "$config" "$kernel_obj" "$make" "$jobs" "$modules" "$lyra_dtb" \
    "$boot_set" "$llvm_source" "$selected" "$check_modules" \
    "$debug_config" "$debug_obj"
if [ "$target" = aarch64 ]; then
    run_artifact_check "$out/dtb-modes.log" \
        "$src/ember/tools/a733-boot-modes-contract.py" "$stage"
fi
registered=$(cat "$stage/.registered")
rm -f "$stage/.registered"
set -f
run_artifact_check "$out/shared-sources.log" \
    "$src/ember/tools/shared-sources.py" check-kernel "$src/ember/shared-sources.json" \
    "$config" $registered
set +f
cp -R "$stage/"* "$out/"
if [ -n "$boot_set" ]; then
    check_release_source
    "$python" -B -c 'import runpy, sys; runpy.run_path(sys.argv[1])["publish"](*sys.argv[2:])' \
        "$boot_tool" "$stage" "$out" "$release_revision" "$repro_timestamp" "$boot_set"
fi
success=yes
echo "kernel and modules built ($mode): $out"
echo "check the kernel sources: ember/check-kernel.sh $out [BASE_COMMIT]"
