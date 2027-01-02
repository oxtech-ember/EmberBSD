#!/bin/sh
# Origin: EmberBSD (AI-assisted), kernel build orchestration regression.
# Exercise build orchestration without substituting these fixtures for a build.
set -eu
# An ambient product version must not replace the selected source version.
export EMBER_VERSION=9.9
# Fixtures select their own build mode and toolchain, independent of the shell.
unset EMBER_KERNEL_SETS_OBJECTS EMBER_KERNEL_SETS_ROUTING EMBER_KERNEL_SETS_TOOLS
unset EMBER_KERNEL_BOOT_SET
unset EMBER_KERNEL_TARGET EMBER_HOST_BFD_CONFIG EMBERBSD_SDK_SOURCE EMBER_HOST_PREFIX EMBER_HOST_COMPILER_FAMILY EMBER_BUILD_MODE EMBER_EXTERNAL_TOOLCHAIN EMBER_COMPILER_FAMILY EMBER_LLVM_SOURCE EMBER_BYACC_SOURCE EMBER_HEIMDAL_SOURCE EMBER_ZLIB_SOURCE PVR_QUERY_FIRMWARE EMBER_WPA_SOURCE EMBER_NATIVE_ASAN_RESOURCE_DIR MKREPRO_TIMESTAMP
# A fixed source timestamp keeps the fixture kernels reproducible.
export MKREPRO_TIMESTAMP=1700000000
# Most cases check the dispatch order, so run one contract at a time.
export EMBER_CONTRACT_JOBS=1
repo=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TEST_SHELL=${EMBER_TEST_SHELL:-$(command -v sh)}
TEST_PYTHON=${EMBER_TEST_PYTHON:-$(command -v python3)}
test -x "$TEST_SHELL" && test -x "$TEST_PYTHON"
export TEST_SHELL TEST_PYTHON
work=$(mktemp -d "${TMPDIR:-/tmp}/ember-build-kernel.XXXXXX")
work=$(CDPATH= cd -- "$work" && pwd -P)
export EMBER_WPA_SOURCE="$work/prepared WPA"
mkdir -p "$EMBER_WPA_SOURCE/src/drivers" "$EMBER_WPA_SOURCE/src/common"
: > "$EMBER_WPA_SOURCE/src/drivers/driver_bsd.c"
: > "$EMBER_WPA_SOURCE/src/common/ieee802_11_defs.h"
show_failure_logs() {
    for log in "$work/run.log" "${TEST_OUT:-$work}/build.log" \
        "${TEST_OUT:-$work}/contracts.log" "$work/commands"; do
        if [ -f "$log" ]; then
            printf '\n%s\n' "$log" >&2
            cat "$log" >&2
        fi
    done
}
cleanup() {
    status=$?
    if [ "$status" -ne 0 ]; then
        show_failure_logs
    fi
    rm -rf "$work"
    exit "$status"
}
trap cleanup EXIT
trap 'trap - EXIT; rm -rf "$work"; exit 1' HUP INT TERM
export TEST_ROOT="$work" TEST_LOG="$work/commands"
mkdir -p "$work/src/ember/tools" "$work/bin" "$work/src/tools" \
    "$work/src/ember/tests" \
    "$work/src/share/mk" "$work/src/sys/arch/evbarm/conf" "$work/src/sys/arch/amd64/conf" \
    "$work/src/sys/external/gpl2/dts/dist"
mkdir -p "$work/llvm/runtimes" "$work/llvm/compiler-rt/lib/builtins"
: > "$work/llvm/runtimes/CMakeLists.txt"
: > "$work/llvm/compiler-rt/lib/builtins/int_lib.h"
export EMBER_LLVM_SOURCE="$work/llvm"
mkdir -p "$work/byacc"
: > "$work/byacc/emberbsd-prepared-source.json"
: > "$work/byacc/main.c"
export EMBER_BYACC_SOURCE="$work/byacc"
mkdir -p "$work/heimdal/lib/asn1"
: > "$work/heimdal/emberbsd-prepared-source.json"
export EMBER_HEIMDAL_SOURCE="$work/heimdal"
mkdir -p "$work/zlib"
for input in zlib.h zconf.h zutil.h inflate.c inftrees.c emberbsd-prepared-source.json; do
    : > "$work/zlib/$input"
done
cp "$repo/ember/build-kernel.sh" "$work/src/ember/"
cp "$repo/ember/tools/kernel-artifacts.sh" "$work/src/ember/tools/"
mkdir -p "$work/src/ember/image/os-profiles"
cp "$repo/ember/image/os-profiles/msi-vector-17hx-amd64.json" \
    "$repo/ember/image/os-profiles/msi-vector-17hx-amd64-drm618.json" \
    "$repo/ember/image/os-profiles/a133-ys-m33.json" "$work/src/ember/image/os-profiles/"
# The tablet profile names rc.d scripts, which its boot set carries.
mkdir -p "$work/src/ember/boot"
cp "$repo/ember/boot"/a133-*.rc "$work/src/ember/boot/"
cp "$repo/ember/tools/boot-set.py" "$work/src/ember/tools/"
cp "$repo/ember/shared-sources.json" "$work/src/ember/"
cp "$repo/ember/tools/shared-sources.py" "$work/src/ember/tools/"
cp "$repo/ember/check-kernel.sh" "$work/src/ember/"
cp "$repo/ember/tools/kernel-contracts.sh" "$repo/ember/tools/kernel-contracts-select.py" \
    "$repo/ember/tools/kernel-contracts-inputs.txt" "$work/src/ember/tools/"
# Model the native-check contract dispatch without compiling against a partial
# source fixture. Keep the call and selected host compiler visible to the test.
cat > "$work/src/ember/tools/dma-memory-contract.sh" <<'SH'
#!/bin/sh
set -eu
echo "dma-contract ${0##*/} $*" >> "$TEST_LOG"
test "$#" -eq 0
test "$CC" = "$TEST_ROOT/bin/host-cc"
test "$CXX" = "$TEST_ROOT/bin/host-cxx"
test "$CFLAGS" = -Dfixture_host
test "$CXXFLAGS" = -Dfixture_cxx
test "$LDFLAGS" = -Lfixture-host
if [ "${FAIL_AT:-}" = dma-memory-contract.sh ]; then
    echo 'injected contract failure: dma-memory-contract.sh' >&2
    exit 1
fi
SH
chmod +x "$work/src/ember/tools/dma-memory-contract.sh"
# Check the source root for contracts that read files outside this fixture.
sys_root_contracts='tools/device-property-contract.sh tools/raw-bus-dma-contract.sh
    tests/acpi-pci-link-irq-contract.sh tests/efi-fdt-select.sh
    tests/pci-interrupt-routing.sh tests/xhci-bulk-zlp-contract.sh'
for contract in $sys_root_contracts; do
cat > "$work/src/ember/$contract" <<'SH'
#!/bin/sh
set -eu
echo "sys-contract ${0##*/} $*" >> "$TEST_LOG"
test "$#" -eq 1
test -d "$1/sys"
if [ "${FAIL_AT:-}" = "${0##*/}" ]; then
    echo "injected contract failure: ${0##*/}" >&2
    exit 1
fi
SH
done
cat > "$work/src/ember/tools/dw-apb-uart-fifo-contract.sh" <<'SH'
#!/bin/sh
set -eu
echo "sys-contract ${0##*/} $*" >> "$TEST_LOG"
test "$#" -eq 0
test "$CC" = "$TEST_ROOT/bin/host-cc"
test "$CFLAGS" = -Dfixture_host
if [ "${FAIL_AT:-}" = "${0##*/}" ]; then
    echo "injected contract failure: ${0##*/}" >&2
    exit 1
fi
SH
for contract in specfs-rdev pglist-single pglist-wait; do
cat > "$work/src/ember/tools/$contract-contract.sh" <<'SH'
#!/bin/sh
set -eu
echo "sys-contract ${0##*/} $*" >> "$TEST_LOG"
test "$#" -eq 0
test "$CC" = "$TEST_ROOT/bin/host-cc"
test "$CFLAGS" = -Dfixture_host
if [ "${FAIL_AT:-}" = "${0##*/}" ]; then
    echo "injected contract failure: ${0##*/}" >&2
    exit 1
fi
SH
done
cp "$repo/sys/arch/evbarm/conf/EMBER64" "$repo/sys/arch/evbarm/conf/GENERIC" \
    "$work/src/sys/arch/evbarm/conf/"
for config in EMBER64_A133 EMBER64_A133_DEBUG; do
    printf '# tablet fixture configuration\n' > "$work/src/sys/arch/evbarm/conf/$config"
done
for config in GENERIC GENERIC_ARL_TOUCHPAD_HZ1000 GENERIC_ARL_DRM618 GENERIC_ARL_DRM618_DEBUG MSI_VECTOR_17HX_HZ1000 \
    MSI_VECTOR_17HX_DRM618 MSI_VECTOR_17HX_DRM618_DEBUG; do
    printf '# amd64 fixture configuration\n' > "$work/src/sys/arch/amd64/conf/$config"
done
mkdir -p "$work/src/sys/external/gpl2/dts/dist/arch/arm64/boot/dts/allwinner"
: > "$work/src/sys/external/gpl2/dts/dist/arch/arm64/boot/dts/allwinner/sun50i-a133-ys-m33.dts"
# Model only dispatcher arguments and exit status. These fixtures do not
# execute A733, GPU, Ruby, CEMAC, or Wi-Fi production-code contracts.
for contract in a133-gpu-preflight a733-accelerator-clock a733-power a733-display-observer a733-gpu-identification \
    a733-gpu-fwinfo a733-gpu-fwimage a733-gpu-mips a733-gpu-fwabi \
    a733-gpu-fwmem a733-gpu-fwinit a733-gpu-fwstart a733-gpu-fwboot \
    a733-gpu-fwprobe a733-gpu-fwcompute a733-gpu-fwfile a733-gpu-mmu \
    a733-gpu-vm pvr-freelist pvr-exec-hwrt a733-gpu-fwbridge \
    a733-gpu-fwservice a733-gpu-fwcompute-vm a733-gpu-fwheap-observe pvr-exec \
    cpu-acpi-capacity dwc-mmc-clock; do
    cat > "$work/src/ember/tools/$contract-contract.sh" <<'SH'
#!/bin/sh
set -eu
echo "a733-contract ${0##*/} $*" >> "$TEST_LOG"
test "$#" -eq 0
test "$CC" = "$TEST_ROOT/bin/host-cc"
test "$CXX" = "$TEST_ROOT/bin/host-cxx"
test "$CFLAGS" = -Dfixture_host
test "$CXXFLAGS" = -Dfixture_cxx
test "$LDFLAGS" = -Lfixture-host
if [ "${FAIL_AT:-}" = a733-contract ] || [ "${FAIL_AT:-}" = "${0##*/}" ]; then
    echo "injected contract failure: ${0##*/}" >&2
    exit 1
fi
SH
done
for contract in bcm2712-display bcm2712-display-irq bcm2712-display-hsm bcm2712-display-dvp \
    bcm2712-v3d bcm2712-v3d-takeover bcm2712-v3d-dma \
    bcm2712-v3d-queue bcm2712-v3d-irq bcm2712-v3d-fault \
    bcm2712-v3d-uapi bcm2712-v3d-bo bcm2712-v3d-sg bcm2712-v3d-job bcm2712-v3d-csd \
    bcm2712-v3d-cl bcm2712-v3d-wait bcm2712-v3d-sync drm-sync-file drm-syncobj-wait \
    drm-syncobj-dispatch drm-syncobj-find drm-syncobj-flatten dma-fence-chain drm-jiffies \
    linux-idr ww-mutex i915-elsq-desc i915-rps-lifetime drm-pci-identity \
    drm-native-identity drm618-native-identity linux-rcu-replace \
    pvr-render pvr-heap pvr-bo pvr-vm pvr-file pvr-stream pvr-context pvr-hwrt drm-scheduler pvr-submit pvr-render-attach; do
    cat > "$work/src/ember/tools/$contract-contract.sh" <<'SH'
#!/bin/sh
set -eu
echo "gpu-contract ${0##*/} $*" >> "$TEST_LOG"
test "$#" -eq 1
test "$1" = "$TEST_ROOT/src"
if [ "${FAIL_AT:-}" = gpu-contract ] || [ "${FAIL_AT:-}" = "${0##*/}" ]; then
    echo "injected contract failure: ${0##*/}" >&2
    exit 1
fi
SH
done
cat > "$work/src/ember/tools/pvr-query-contract.sh" <<'SH'
#!/bin/sh
set -eu
echo "pvr-query-contract $*" >> "$TEST_LOG"
test "$#" -eq 1
test "$1" = "$TEST_ROOT/src"
test "$PVR_QUERY_FIRMWARE" = "$TEST_ROOT/pinned firmware"
test -f "$PVR_QUERY_FIRMWARE"
if [ "${FAIL_AT:-}" = pvr-query-contract.sh ]; then
    echo 'injected contract failure: pvr-query-contract.sh' >&2
    exit 1
fi
SH
for contract in cemac-stop bwfm-link-events bwfm-link-check bwfm-sta aicwf-command aicwf-usb-id aicwf-sta aicwf-vht \
    bwfm-scan-padding bwfm-key-epoch drm2-linux-compat; do
cat > "$work/src/ember/tests/$contract.sh" <<'SH'
#!/bin/sh
set -eu
echo "network-contract ${0##*/} $*" >> "$TEST_LOG"
case ${0##*/} in
    aicwf-command.sh|aicwf-usb-id.sh|aicwf-sta.sh|aicwf-vht.sh|drm2-linux-compat.sh) test "$#" -eq 0;;
    *) test "$#" -eq 1; test "$1" = "$TEST_ROOT/src";;
esac
case ${0##*/} in
    bwfm-sta.sh|aicwf-sta.sh)
        test "$EMBER_WPA_SOURCE" = "$TEST_ROOT/prepared WPA"
        test -f "$EMBER_WPA_SOURCE/src/drivers/driver_bsd.c"
        test -f "$EMBER_WPA_SOURCE/src/common/ieee802_11_defs.h"
        ;;
esac
if [ "${FAIL_AT:-}" = network-contract ] || [ "${FAIL_AT:-}" = "${0##*/}" ]; then
    echo "injected contract failure: ${0##*/}" >&2
    exit 1
fi
SH
done
device_count=0
for contract in dwc2-port-reset rk3506-radio net80211-eapol-protect imt-touchpad \
    drm2-firmware-path efidrm-kver genfb-pci-pwm x86-fb-owner amd64-intr-stack \
    usb-hub-reset-changes usb-hub-address-retry xhci-command-abort acpi-sleep-disabled \
    psci-poweroff virtio-dequeue; do
device_count=$((device_count + 1))
cat > "$work/src/ember/tests/$contract.sh" <<'SH'
#!/bin/sh
set -eu
echo "device-contract ${0##*/}" >> "$TEST_LOG"
test "$#" -eq 0
if [ "${FAIL_AT:-}" = "${0##*/}" ]; then
    echo "injected contract failure: ${0##*/}" >&2
    exit 1
fi
SH
done
# The CIX VPU contracts run only on NetBSD and receive the source root.
for contract in cixvpu-queue cixvpu-m2m-format cixvpu-m2m-stream; do
    cat > "$work/src/ember/tools/$contract-contract.sh" <<'SH'
#!/bin/sh
set -eu
echo "cix-contract ${0##*/} $*" >> "$TEST_LOG"
test "$#" -eq 1
test -d "$1/ember"
SH
done
ruby_without_source='bcm2712-v3d-prime simplefb drm-hotplug bcm2712-v3d-bo-stats'
ruby_with_source='drm-gem-fb bcmv3d-resv bcmv3d-read bcmv3d-vblank
bcmv3d-vblank-native bcmv3d-flip bcmv3d-scanout bcmv3d-job-resv
late-splash serial-console-ready bootfb-serial-handoff'
for contract in $ruby_without_source $ruby_with_source; do
    : > "$work/src/ember/tools/$contract-contract.rb"
done
cat > "$work/bin/ruby" <<'SCRIPT'
#!/bin/sh
set -eu
echo "ruby-contract $*" >> "$TEST_LOG"
case $1 in "$TEST_ROOT/src/ember/tools/"*-contract.rb) ;; *) exit 1;; esac
case ${1##*/} in
    bcm2712-v3d-prime-contract.rb|simplefb-contract.rb|drm-hotplug-contract.rb|bcm2712-v3d-bo-stats-contract.rb)
        test "$#" -eq 1;;
    drm-gem-fb-contract.rb|bcmv3d-resv-contract.rb|bcmv3d-read-contract.rb|bcmv3d-vblank-contract.rb|bcmv3d-vblank-native-contract.rb|bcmv3d-flip-contract.rb|bcmv3d-scanout-contract.rb|bcmv3d-job-resv-contract.rb|late-splash-contract.rb|serial-console-ready-contract.rb|bootfb-serial-handoff-contract.rb)
        test "$#" -eq 2
        test "$2" = "$TEST_ROOT/src";;
    *) echo "unexpected Ruby contract: ${1##*/}" >&2; exit 1;;
esac
test -f "$1"
if [ "${FAIL_AT:-}" = ruby-contract ] || [ "${FAIL_AT:-}" = "${1##*/}" ]; then
    echo "injected contract failure: ${1##*/}" >&2
    exit 1
fi
SCRIPT
: > "$work/src/tools/Makefile"
: > "$work/src/share/mk/bsd.own.mk"
cp "$repo/share/mk/bsd.sys.mk" "$work/src/share/mk/"
for module in bcm2712btcom bcmexpgpio rp1wmcodec rpi5button efidrm if_iwx ivpu usbverbose drmkms618 drmkms618_sched drmkms618_ttm efidrm618 nouveau618 i915drm618; do
    mkdir -p "$work/src/sys/modules/$module"
done
cat > "$work/bin/uname" <<'SH'
#!/bin/sh
case $1 in -s) echo "${TEST_HOST:-Darwin}";; -m|-p) echo "${TEST_ARCH:-aarch64}";; -r) echo 11.0;; esac
SH
cat > "$work/bin/python3" <<'SH'
#!/bin/sh
case $1 in
    */scripts/run-native-check.py|*/scripts/run-native-os.py) runner=$1; shift; exec "$TEST_PYTHON" "$runner" "$@";;
esac
echo "contract $*" >> "$TEST_LOG"
case $1 in
    */ember/tools/shared-sources.py) exec "$TEST_PYTHON" -B "$@";;
    */health-grace.py|*/aic8800dc-u02-kit.py|*/firmload-contract.py|*/usb-xhci-port-change-contract.py)
        test "$#" -eq 1 || exit 1
        if [ "${FAIL_AT:-}" = "${1##*/}" ]; then
            echo "injected contract failure: ${1##*/}" >&2
            exit 1
        fi
        ;;
    */drm-dmabuf-contract.py)
        [ "$#" -eq 2 ] || exit 1
        case $2 in map|lifetime|array|sync) ;; *) exit 1;; esac
        [ "${FAIL_AT:-}" != "dmabuf-$2" ] || exit 1
        ;;
esac
if [ "${TEST_HOST:-Darwin}" != NetBSD ]; then
    case $1 in */btuart-contract.py|*/codec-contract.py|*/bluetooth-control-contract.py|*/bluetooth-pair-contract.py) exit 1;; esac
fi

[ "${FAIL_AT:-}" != contract ]
SH
cat > "$work/src/build.sh" <<'SH'
#!/bin/sh
set -eu
echo "build.sh $*" >> "$TEST_LOG"
[ -z "${EMBER_VERSION:-}" ]
[ "${MAKECONF:-}" = /dev/null ]
[ "${HOST_CC:-}" = "$TEST_ROOT/bin/host-cc" ]
[ "${HOST_CFLAGS:-}" = -Dfixture_host ]
[ -z "${CC:-}" ] && [ -z "${CFLAGS:-}" ]
case " $* " in *" -V HOST_CC=$TEST_ROOT/bin/host-cc "*) ;; *) exit 83;; esac
case " $* " in *" -V HOST_CFLAGS=-Dfixture_host "*) ;; *) exit 84;; esac
# The SDK discards arbitrary environment variables; zlib must be make data.
if [ -n "${TEST_ZLIB:-}" ]; then
    case " $* " in *" -V EMBER_ZLIB_SOURCE=$TEST_ROOT/zlib "*) ;; *)
        echo 'missing explicit prepared zlib source' >&2; exit 87;; esac
else
    case " $* " in *" EMBER_ZLIB_SOURCE="*) echo 'unselected zlib source' >&2; exit 88;; esac
fi
for argument do case $argument in BUILDINFO=*) BUILDINFO=${argument#BUILDINFO=};; esac; done
[ "${FAIL_AT:-}" != tools ]
if [ "${FAIL_AT:-}" = interrupt ]; then
    trap 'exit 1' INT
    : > "$TEST_ROOT/interrupt-ready"
    "$TEST_PYTHON" -c "import time; time.sleep(60)"
fi
config=
debug_config=
machine=
previous=
for argument do
    case $argument in kernel=*)
        if [ -z "$config" ]; then config=${argument#kernel=}
        else debug_config=${argument#kernel=}; fi;;
    esac
    [ "$previous" != -m ] || machine=$argument
    previous=$argument
done
[ -n "$config" ] && [ -n "$machine" ]
# build.sh names the kernel by the last component of a configuration path.
[ -f "$config" ] || [ -f "sys/arch/$machine/conf/$config" ]
config=${config##*/}
mkdir -p "$TEST_OUT/tools/bin" "$TEST_OUT/obj/kernels/$config"
cp "$TEST_ROOT/bin/nbmake-evbarm" "$TEST_OUT/tools/bin/nbmake-$machine"
cp "$TEST_ROOT/bin/cpp" "$TEST_OUT/tools/bin/target-cpp"
cp "$TEST_ROOT/bin/cpp" "$TEST_OUT/tools/bin/target cpp"
cp "$TEST_ROOT/bin/dtc" "$TEST_OUT/tools/bin/nbdtc"
# Model make's incremental version object. BUILDINFO is not a dependency.
version_obj="$TEST_OUT/obj/kernels/$config/vers.o"
if [ ! -f "$version_obj" ]; then
    printf '%s\n' "${BUILDINFO:-fixture-kernel}" > "$TEST_OUT/obj/kernels/$config/vers.c"
    cp "$TEST_OUT/obj/kernels/$config/vers.c" "$version_obj"
fi
cp "$version_obj" "$TEST_OUT/obj/kernels/$config/netbsd"
if [ "${TEST_BOOT_SET:-no}" = yes ]; then
    "$TEST_PYTHON" - "$TEST_OUT/obj/kernels/$config/netbsd" \
        "${TEST_BOOT_TAG:-$config}" "${TEST_BOOT_ID:-$BUILDINFO}" "$machine" <<'PY'
from pathlib import Path
import struct
import sys

header = bytearray(64)
header[:6] = b"\x7fELF\x02\x01"
struct.pack_into("<HH", header, 16, 2, 183 if sys.argv[4] == "evbarm" else 62)
Path(sys.argv[1]).write_bytes(header + ("(" + sys.argv[2] + ")\0" + sys.argv[3] + "\0").encode())
PY
fi
if [ -n "$debug_config" ] && [ "${TEST_BOOT_SET:-no}" = yes ]; then
    mkdir -p "$TEST_OUT/obj/kernels/$debug_config"
    "$TEST_PYTHON" - "$TEST_OUT/obj/kernels/$debug_config/netbsd" \
        "${TEST_DEBUG_TAG:-$debug_config}" "$BUILDINFO" <<'PY'
from pathlib import Path
import struct
import sys

header = bytearray(64)
header[:6] = b"\x7fELF\x02\x01"
struct.pack_into("<HH", header, 16, 2, 62)
Path(sys.argv[1]).write_bytes(header + ("(" + sys.argv[2] + ")\0" + sys.argv[3] + "\0").encode())
PY
fi
# evbarm makes a raw image. ARMv7 also makes a legacy U-Boot image.
case " $* " in *" -a earmv7hf "*) printf uboot > "$TEST_OUT/obj/kernels/$config/netbsd.ub";; esac
[ "$machine" != evbarm ] || printf image > "$TEST_OUT/obj/kernels/$config/netbsd.img"
if [ "$machine" = evbarm ] && [ "${TEST_BOOT_SET:-no}" = yes ]; then
    "$TEST_PYTHON" - "$TEST_OUT/obj/kernels/$config/netbsd.img" \
        "${TEST_IMAGE_TAG:-$config}" "$BUILDINFO" <<'PY'
from pathlib import Path
import sys

header = bytearray(64)
header[56:60] = b"ARMd"
Path(sys.argv[1]).write_bytes(header + ("(" + sys.argv[2] + ")\0" + sys.argv[3] + "\0").encode())
PY
fi
SH
cat > "$work/bin/nbmake-evbarm" <<'SH'
#!/bin/sh
set -eu
echo "nbmake $*" >> "$TEST_LOG"
dir=$PWD
query=no
objects=modules
case "$*" in *MAKEOBJDIR=*module-debug*) objects=module-debug;; esac
while [ $# -gt 0 ]; do
    case $1 in
    -C) dir=$2; shift;;
    -V) case $2 in
        '${HOST_CC}') echo "$TEST_ROOT/bin/host-cc";;
        '${HOST_CXX}') echo "$TEST_ROOT/bin/host-cxx";;
        '${HOST_CFLAGS}') echo -Dfixture_host;;
        '${HOST_CXXFLAGS}') echo -Dfixture_cxx;;
        '${HOST_LDFLAGS}') echo -Lfixture-host;;
        CPP) echo '${TOOL_CPP.${ACTIVE_CPP}}';;
        '${CPP}')
            if [ "${TEST_CPP_SINGLE:-no}" = yes ]; then
                echo "${TEST_SETS_TOOLS:-$TEST_OUT/tools}/bin/target cpp"
            else
                echo "${TEST_SETS_TOOLS:-$TEST_OUT/tools}/bin/target-cpp --target=aarch64--netbsd -E"
            fi;;
        TOOL_DTC) echo '${TOOLDIR}/bin/${_TOOL_PREFIX}dtc';;
        REPRO_EXTERNAL_SOURCE_VARS) case $dir in
            */obj/kernels/*) echo EMBER_LLVM_SOURCE;;
            */sys/modules/*) echo "${TEST_MODULE_SOURCE:-}";;
            esac;;
        '${TOOL_DTC}') echo "${TEST_SETS_TOOLS:-$TEST_OUT/tools}/bin/nbdtc";;
        .OBJDIR) echo "$TEST_OUT/obj/$objects/${dir##*/}";;
        esac
        query=yes
        shift;;
    esac
    shift
done
[ "$query" = no ] || exit 0
case "$dir" in */sys/modules/*)
    [ "${FAIL_AT:-}" != module ]
    mkdir -p "$TEST_OUT/obj/$objects/${dir##*/}"
    file="$TEST_OUT/obj/$objects/${dir##*/}/${dir##*/}.kmod"
    if [ "${TEST_BOOT_SET:-no}" = yes ]; then
        "$TEST_PYTHON" - "$file" "${dir##*/}" "${TEST_BOOT_BAD_MODULE:-}" <<'PY'
from pathlib import Path
import struct
import sys

header = bytearray(64)
header[:6] = b"\x7fELF\x02\x01"
struct.pack_into("<HH", header, 16, 1, 183 if sys.argv[2] == sys.argv[3] else 62)
Path(sys.argv[1]).write_bytes(header + (sys.argv[2] + " " + Path(sys.argv[1]).parent.parent.name).encode())
PY
    else
        printf module > "$file"
    fi;;
esac
SH
cat > "$work/bin/config" <<'SH'
#!/bin/sh
mkdir -p "../compile/$1"
SH
cat > "$work/bin/make" <<'SH'
#!/bin/sh
set -eu
echo "native-make $*" >> "$TEST_LOG"
[ -z "${EMBER_VERSION:-}" ]
[ "$1" = -m ] && [ "$2" = "$TEST_ROOT/src/share/mk" ]
shift 2
test "$1" = "EMBER_LLVM_SOURCE=$TEST_ROOT/llvm"
shift
while [ $# -gt 0 ]; do
    case $1 in
    -V) case $2 in
        '${HOST_CC}') echo "$TEST_ROOT/bin/host-cc";;
        '${HOST_CXX}') echo "$TEST_ROOT/bin/host-cxx";;
        '${HOST_CFLAGS}') echo -Dfixture_host;;
        '${HOST_CXXFLAGS}') echo -Dfixture_cxx;;
        '${HOST_LDFLAGS}') echo -Lfixture-host;;
        *) echo "$PWD";;
        esac
        exit;;
    esac
    shift
done
[ "${FAIL_AT:-}" != kernel ]
case $PWD in
*/compile/*) printf kernel > netbsd; printf image > netbsd.img;;
*/modules/*) printf module > "${PWD##*/}.kmod";;
esac
SH
cat > "$work/bin/cpp" <<'SH'
#!/bin/sh
echo "cpp $0 $*" >> "$TEST_LOG"
[ "${FAIL_AT:-}" != cpp ] || exit 1
echo '/* fixture */'
SH
cat > "$work/bin/dtc" <<'SH'
#!/bin/sh
set -eu
echo "dtc $0 $*" >> "$TEST_LOG"
[ "${FAIL_AT:-}" != dtb ]
case "$*" in
*sun60i-a733-orangepi-zero3w-diagnostic.dtb*)
    [ "${FAIL_AT:-}" != diagnostic-dtb ];;
*sun60i-a733-orangepi-zero4-graphics.dtb*)
    [ "${FAIL_AT:-}" != graphics-dtb ];;
*sun50i-a133-ys-m33.dtb*)
    [ "${FAIL_AT:-}" != a133-dtb ];;
esac
while [ $# -gt 0 ]; do
    if [ "$1" = -o ]; then printf dtb > "$2"; exit; fi
    shift
done
exit 1
SH
cat > "$work/bin/cp" <<'SCRIPT'
#!/bin/sh
/bin/cp "$@" || exit
for last do :; done
if [ "$last" = "$(cd "$TEST_OUT" && pwd -P)/" ]; then
    [ "${FAIL_AT:-}" != publish ] || exit 1
fi
SCRIPT
mkdir -p "$work/sdk/scripts" "$work/sdk/src/emberbsd_sdk"
cat > "$work/sdk/src/emberbsd_sdk/__init__.py" <<'PY'
PY
cat > "$work/sdk/src/emberbsd_sdk/errors.py" <<'PY'
class SDKError(Exception):
    pass
PY
cat > "$work/sdk/src/emberbsd_sdk/cpu_capacity.py" <<'PY'
import os
from .errors import SDKError

def resolve_jobs(override=None, *, option='--jobs'):
    if override is not None:
        if (not isinstance(override, str) or not override.isascii() or
                not override.isdecimal() or int(override) <= 0):
            raise SDKError(option + ' must be a positive integer')
        return int(override)
    try:
        count = int(os.environ.get('TEST_CPU_CAPACITY', '10'))
    except ValueError:
        count = 0
    if count <= 0:
        raise SDKError('CPU count is unavailable; select ' + option + ' explicitly')
    return count
PY
cat > "$work/sdk/scripts/run-native-check.py" <<'PY'
import json
from pathlib import Path
import os
import subprocess
import sys

args = sys.argv[1:]
values = {"--host-prefix": "", "--compiler-family": "", "--cwd": "",
          "--bindings": "", "--log": "", "--netbsd-asan-resource-dir": ""}
roles = []
flags = {"--cppflag": [], "--ldflag": []}
role = None
while args:
    item = args.pop(0)
    if item == "--":
        command = args
        break
    if item.startswith(("--cppflag=", "--ldflag=")):
        option, value = item.split("=", 1)
        flags[option].append(value)
    elif item == "--required-role":
        if not args or args[0] not in ("ruby", "awk", "hostname"):
            raise SystemExit(81)
        roles.append(args.pop(0))
    elif item == "--tool":
        role = args.pop(0)
    elif item in values and args:
        values[item] = args.pop(0)
    else:
        raise SystemExit(81)
else:
    raise SystemExit(81)
root = os.environ["TEST_ROOT"]
# Selected native libraries must be reachable through compiler bindings even
# when a source-owner contract does not consume CPPFLAGS or LDFLAGS itself.
if flags != {"--cppflag": ["-I" + root + "/include"],
             "--ldflag": ["-L" + root + "/lib", "-Wl,-rpath," + root + "/lib"]}:
    print("missing selected native include/library search flags", file=sys.stderr)
    raise SystemExit(88)
if (values["--host-prefix"] != root or
        values["--compiler-family"] != os.environ.get("EMBER_HOST_COMPILER_FAMILY", "clang") or
        values["--cwd"] != root + "/src" or
        values["--bindings"] != os.environ["TEST_OUT"] + "/native-check-commands" or
        values["--netbsd-asan-resource-dir"] != os.environ.get("EMBER_NATIVE_ASAN_RESOURCE_DIR", "")):
    raise SystemExit(81)
# Artifact checks run Python only; the separate source suite still uses Ruby and AWK.
expected_roles = {"python": [], "sh": ["awk", "hostname", "ruby"]}
if role not in expected_roles or sorted(roles) != expected_roles[role]:
    print(f"unexpected required native roles for {role}: {roles}", file=sys.stderr)
    raise SystemExit(81)
# Model the SDK's strict reuse contract for caller-owned compiler bindings.
bindings = Path(values["--bindings"])
bindings.mkdir(exist_ok=True)
selection_path = bindings / "selection.json"
selection = json.dumps({"family": values["--compiler-family"], "flags": flags}, sort_keys=True)
if selection_path.exists() and selection_path.read_text() != selection:
    print("compiler binding differs from selected commands", file=sys.stderr)
    raise SystemExit(89)
selection_path.write_text(selection)
with open(os.environ["TEST_LOG"], "a") as stream:
    stream.write("native-check {} {} {}\n".format(
        values["--compiler-family"], role, values["--bindings"]))
env = os.environ.copy()
env.pop("NETBSD2_PYTHON", None)
env.pop("EMBER_WPA_SOURCE", None)
env.update(CC=root + "/bin/host-cc", CXX=root + "/bin/host-cxx",
           CFLAGS="-Dfixture_host", CXXFLAGS="-Dfixture_cxx", LDFLAGS="-Lfixture-host")
if role == "python":
    invocation = [root + "/bin/python3", *command]
elif role == "sh":
    invocation = [os.environ["TEST_SHELL"], *command]
else:
    raise SystemExit(82)
with open(values["--log"], "x") as log:
    result = subprocess.run(invocation, env=env, cwd=values["--cwd"],
                            stdout=log, stderr=subprocess.STDOUT, check=False)
raise SystemExit(result.returncode)
PY
cat > "$work/sdk/scripts/run-native-os.py" <<'PY'
import os
import shutil
import subprocess
import sys

args = sys.argv[1:]
values = {"--host-prefix": "", "--compiler-family": "", "--source": "",
          "--routing": "", "--cwd": "", "--log": ""}
mode = "direct"
capture = False
append = False
while args:
    item = args.pop(0)
    if item == "--":
        command = args
        break
    if item in values and args:
        values[item] = args.pop(0)
    elif item == "--capture":
        capture = True
    elif item == "--append-log":
        append = True
    elif item.startswith("--host-abi-"):
        pass
    elif item in ("--build-sh", "--shell"):
        mode = "build" if item == "--build-sh" else "shell"
    else:
        raise SystemExit(85)
else:
    raise SystemExit(85)
root = os.environ["TEST_ROOT"]
if (values["--host-prefix"] != root or
        values["--compiler-family"] != os.environ.get("EMBER_HOST_COMPILER_FAMILY", "clang") or
        values["--source"] != root + "/src" or
        values["--routing"] != os.environ.get("TEST_ROUTING", os.environ["TEST_OUT"] + "/native-build-tools")):
    raise SystemExit(85)
routing = values["--routing"]
os.makedirs(routing, exist_ok=True)
for name in "sh cp rm rmdir cat mkdir dirname basename uname grep sed awk tr sort touch printf ln pwd".split():
    selected = shutil.which(name)
    if not selected:
        for directory in ("/usr/bin", "/bin", "/usr/sbin", "/sbin"):
            candidate = os.path.join(directory, name)
            if os.access(candidate, os.X_OK):
                selected = candidate
                break
    if not selected:
        raise SystemExit(85)
    link = os.path.join(routing, name)
    if not os.path.lexists(link):
        os.symlink(selected, link)
env = os.environ.copy()
env.update(HOST_SH=os.environ["TEST_SHELL"], HOST_CC=root + "/bin/host-cc", HOST_CXX=root + "/bin/host-cxx",
           HOST_CFLAGS="-Dfixture_host", HOST_CXXFLAGS="-Dfixture_cxx",
           HOST_LDFLAGS="-Lfixture-host", EMBER_NATIVE_TOOLS=routing,
           EMBER_HOST_COMPILER_FAMILY=values["--compiler-family"], MAKECONF="/dev/null")
for name in ("CC", "CXX", "CPP", "CFLAGS", "CXXFLAGS", "CPPFLAGS", "LDFLAGS", "BUILDINFO", "EMBER_ZLIB_SOURCE"):
    env.pop(name, None)
env["PATH"] = routing + ":" + root + "/bin:" + root + "/sbin:" + root + "/gnu/bin"
with open(os.environ["TEST_LOG"], "a") as stream:
    stream.write("native-os {} {} {}\n".format(
        values["--compiler-family"], mode, " ".join(command)))
if mode == "build":
    invocation = [os.environ["TEST_SHELL"], values["--source"] + "/build.sh",
                  "-V", "HOST_CC=" + env["HOST_CC"], "-V", "HOST_CFLAGS=" + env["HOST_CFLAGS"],
                  "-V", "EMBER_HOST_COMPILER_FAMILY=" + env["EMBER_HOST_COMPILER_FAMILY"], *command]
elif mode == "shell":
    invocation = [os.environ["TEST_SHELL"], *command]
else:
    if not command or not command[0].startswith("/"):
        raise SystemExit(86)
    invocation = command
if capture:
    result = subprocess.run(invocation, env=env, cwd=values["--cwd"], check=False)
else:
    log_mode = "a" if append else "x"
    with open(values["--log"], log_mode) as log:
        result = subprocess.run(invocation, env=env, cwd=values["--cwd"],
                                stdout=log, stderr=subprocess.STDOUT, check=False)
raise SystemExit(result.returncode)
PY
ln -s "$TEST_PYTHON" "$work/bin/python3.15"
ln -s "$TEST_SHELL" "$work/bin/sh"
: > "$work/host-bfd.mk"
export EMBER_EXTERNAL_TOOLCHAIN=/cross/clang EMBER_HOST_BFD_CONFIG="$work/host-bfd.mk"
export EMBERBSD_SDK_SOURCE="$work/sdk" EMBER_HOST_PREFIX="$work"
for tool in host-cc host-cxx; do
    printf '#!/bin/sh\nexit 99\n' > "$work/bin/$tool"
done
chmod +x "$work/bin/ruby" "$work/bin/uname" "$work/bin/python3" \
    "$work/bin/host-cc" "$work/bin/host-cxx" "$work/bin/nbmake-evbarm" \
    "$work/bin/config" "$work/bin/make" "$work/bin/cpp" "$work/bin/dtc" \
    "$work/bin/cp" "$work/src/build.sh"
export PATH="$work/bin:$PATH" NETBSD2_PYTHON="$work/bin/python3" TEST_CPU_CAPACITY=10
export RUBY="$work/bin/ruby"
# Deliberately invalid target commands must not be used by host contracts.
export CC=/target/compiler CXX=/target/compiler-cxx CFLAGS=-Dwrong_target CXXFLAGS=-Dwrong_target LDFLAGS=-Lwrong-target
count_contracts() {
    test "$(grep -c '^contract ' "$TEST_LOG")" -eq "$1"
    test "$(grep -c '^contract .*/ember/tests/health-grace.py$' "$TEST_LOG")" -eq 1
    grep -q '^contract .*/ember/tests/aic8800dc-u02-kit.py$' "$TEST_LOG"
    grep -q '^contract .*/ember/tools/firmload-contract.py$' "$TEST_LOG"
    grep -q '^contract .*/ember/tests/usb-xhci-port-change-contract.py$' "$TEST_LOG"
    test "$(grep -c '^a733-contract ' "$TEST_LOG")" -eq 27
    grep -q '^a733-contract a133-gpu-preflight-contract.sh ' "$TEST_LOG"
    test "$(grep -c '^gpu-contract ' "$TEST_LOG")" -eq 44
    test "$(grep -c '^ruby-contract ' "$TEST_LOG")" -eq 15
    test "$(grep -c '^network-contract ' "$TEST_LOG")" -eq 11
    test "$(grep -c '^device-contract ' "$TEST_LOG")" -eq "$device_count"
    test "$(grep -c '^dma-contract ' "$TEST_LOG")" -eq 1
    for sys_script in $sys_root_contracts; do
        test "$(grep -Fxc "sys-contract ${sys_script##*/} $work/src" "$TEST_LOG")" -eq 1
    done
    test "$(grep -c '^sys-contract dw-apb-uart-fifo-contract.sh ' "$TEST_LOG")" -eq 1
    test "$(grep -c '^sys-contract specfs-rdev-contract.sh ' "$TEST_LOG")" -eq 1
    test "$(grep -c '^sys-contract pglist-single-contract.sh ' "$TEST_LOG")" -eq 1
    test "$(grep -c '^sys-contract pglist-wait-contract.sh ' "$TEST_LOG")" -eq 1
}
# The build runs only its DTB boot-mode contract and the shared source check.
# check-kernel.sh then runs the source contracts: $1 Python contracts on
# host ${2:-Darwin}.
check_contract_counts() {
    grep -q '^contract .*/a733-boot-modes-contract.py ' "$TEST_LOG"
    grep -q "^contract .*/ember/tools/shared-sources.py check-kernel .*/ember/shared-sources.json [A-Z0-9_]* EMBER_LLVM_SOURCE\$" "$TEST_LOG"
    ! grep '^contract ' "$TEST_LOG" | grep -v -e '/a733-boot-modes-contract.py ' -e '/shared-sources.py check-kernel ' | grep -q .
    ! grep -Eq '^(a733|gpu|ruby|network|device|cix)-contract ' "$TEST_LOG"
    : > "$TEST_LOG"
    TEST_HOST=${2:-Darwin} sh "$work/src/ember/check-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1
    grep -q '^native-check clang sh ' "$TEST_LOG"
    count_contracts "$1"
    if [ "${2:-Darwin}" = NetBSD ]; then
        test "$(grep -c '^cix-contract ' "$TEST_LOG")" -eq 3
    else
        ! grep -q '^cix-contract ' "$TEST_LOG"
    fi
}
# The kernel records the revision of its Git checkout.
git -C "$work/src" init -q
commit_fixture() {
    git -C "$work/src" add -A
    git -C "$work/src" -c user.name=fixture -c user.email=fixture@example.invalid \
        -c commit.gpgsign=false commit -q --allow-empty -m "$1"
}
commit_fixture fixture
export TEST_OUT="$work/cross"
sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1
# Reuse the sets kernel objects, tools and exact routing for module/DTB postprocess.
sets_out=$TEST_OUT
sets_routing="$sets_out/tools/native-routing-test"
$TEST_PYTHON -c 'from pathlib import Path; import sys
p=Path(sys.argv[1]); h=bytearray(20); h[:6]=b"\x7fELF\x02\x01"; h[18:20]=(183).to_bytes(2,"little"); p.write_bytes(h)' \
    "$sets_out/obj/kernels/EMBER64/netbsd"
cp "$sets_out/obj/kernels/EMBER64/netbsd" "$work/sets-kernel-before"
mkdir -p "$sets_routing"
printf fixture > "$sets_routing/contract"
ln -s "$(command -v sh)" "$sets_routing/sh"
ln -s "$(command -v make)" "$sets_routing/make"
: > "$TEST_LOG"
TEST_OUT="$work/postprocess" TEST_SETS_TOOLS="$sets_out/tools" TEST_ROUTING="$sets_routing" \
    EMBER_KERNEL_SETS_OBJECTS="$sets_out/obj" EMBER_KERNEL_SETS_TOOLS="$sets_out/tools" \
    EMBER_KERNEL_SETS_ROUTING="$sets_routing" \
    sh "$work/src/ember/build-kernel.sh" "$work/postprocess" > "$work/run.log" 2>&1
! grep -q 'build.sh ' "$TEST_LOG"
! grep -q 'kernel=' "$TEST_LOG"
test "$(grep -c '^native-os ' "$TEST_LOG")" -eq 1
grep -q '^native-os clang shell .*/ember/tools/kernel-artifacts.sh ' "$TEST_LOG"
test "$(cat "$work/postprocess/netbsd-EMBER64")" = "$(cat "$sets_out/obj/kernels/EMBER64/netbsd")"
cmp "$sets_out/obj/kernels/EMBER64/netbsd" "$work/sets-kernel-before"
test -s "$work/postprocess/rpi5button.kmod"
test -s "$work/postprocess/sun60i-a733-orangepi-zero3w.dtb"
cp "$sets_out/obj/kernels/EMBER64/netbsd" "$work/aarch64-kernel"
$TEST_PYTHON -c 'from pathlib import Path; import sys
p=Path(sys.argv[1]); h=bytearray(20); h[:6]=b"\x7fELF\x01\x01"; h[18:20]=(40).to_bytes(2,"little"); p.write_bytes(h)' \
    "$sets_out/obj/kernels/EMBER64/netbsd"
if EMBER_KERNEL_SETS_OBJECTS="$sets_out/obj" EMBER_KERNEL_SETS_TOOLS="$sets_out/tools" \
    EMBER_KERNEL_SETS_ROUTING="$sets_routing" sh "$work/src/ember/build-kernel.sh" \
    "$work/wrong-target-kernel" > "$work/run.log" 2>&1; then
    echo 'accepted a kernel for a different target' >&2; exit 1
fi
grep -q 'ELF class or machine does not match' "$work/run.log"
test ! -e "$work/wrong-target-kernel/.build-lock"
cp "$work/aarch64-kernel" "$sets_out/obj/kernels/EMBER64/netbsd"
# ARMv7 reuses only a target-matching GENERIC kernel and preserves its U-Boot image.
mkdir -p "$sets_out/obj/kernels/GENERIC"
$TEST_PYTHON -c 'from pathlib import Path; import sys
p=Path(sys.argv[1]); h=bytearray(20); h[:6]=b"\x7fELF\x01\x01"; h[18:20]=(40).to_bytes(2,"little"); p.write_bytes(h)' \
    "$sets_out/obj/kernels/GENERIC/netbsd"
: > "$sets_out/obj/kernels/GENERIC/netbsd.img"
printf uboot > "$sets_out/obj/kernels/GENERIC/netbsd.ub"
EMBER_KERNEL_TARGET=earmv7hf TEST_OUT="$work/postprocess-armv7" TEST_SETS_TOOLS="$sets_out/tools" TEST_ROUTING="$sets_routing" \
    EMBER_KERNEL_SETS_OBJECTS="$sets_out/obj" EMBER_KERNEL_SETS_TOOLS="$sets_out/tools" \
    EMBER_KERNEL_SETS_ROUTING="$sets_routing" \
    sh "$work/src/ember/build-kernel.sh" "$work/postprocess-armv7" > "$work/run.log" 2>&1
test -s "$work/postprocess-armv7/netbsd-GENERIC"
test -s "$work/postprocess-armv7/netbsd-GENERIC.ub"
if EMBER_KERNEL_SETS_OBJECTS="$sets_out/obj" sh "$work/src/ember/build-kernel.sh" "$work/incomplete" > "$work/run.log" 2>&1; then
    echo 'accepted partial sets postprocess inputs' >&2; exit 1
fi
grep -q 'set all of EMBER_KERNEL_SETS' "$work/run.log"
test ! -e "$work/incomplete/.build-lock"
if EMBER_KERNEL_SETS_OBJECTS="$sets_out/obj" EMBER_KERNEL_SETS_TOOLS="$sets_out/tools" \
    EMBER_KERNEL_SETS_ROUTING="$sets_routing" sh "$work/src/ember/build-kernel.sh" "$work/wrong-config" GENERIC > "$work/run.log" 2>&1; then
    echo 'accepted non-default sets postprocess configuration' >&2; exit 1
fi
grep -q 'only accepts the target release default configuration' "$work/run.log"
test ! -e "$work/wrong-config/.build-lock"
export TEST_OUT="$sets_out"; unset TEST_SETS_TOOLS TEST_ROUTING
: > "$TEST_LOG"
sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1
grep -q '^build.sh .* -j10 ' "$TEST_LOG"
grep -Fq -- "-V BUILDINFO=EmberBSD:$(git -C "$work/src" rev-parse HEAD) " "$TEST_LOG"
test "$(cat "$TEST_OUT/netbsd-EMBER64")" = "EmberBSD:$(git -C "$work/src" rev-parse HEAD)"
# A caller cannot replace the recorded revision.
if BUILDINFO=EmberBSD:foreign sh "$work/src/ember/build-kernel.sh" "$work/foreign" > "$work/run.log" 2>&1; then
    echo 'accepted a caller BUILDINFO' >&2; exit 1
fi
grep -q 'BUILDINFO is not an input' "$work/run.log"
if BUILDINFO= sh "$work/src/ember/build-kernel.sh" "$work/foreign" > "$work/run.log" 2>&1; then
    echo 'accepted an empty caller BUILDINFO' >&2; exit 1
fi
test ! -e "$work/foreign/netbsd-EMBER64"
# A source tree without its Git checkout has no recorded revision.
cp -R "$work/src" "$work/no-git"
rm -rf "$work/no-git/.git"
if sh "$work/no-git/ember/build-kernel.sh" "$work/no-git-out" > "$work/run.log" 2>&1; then
    echo 'accepted a kernel source without a Git checkout' >&2; exit 1
fi
grep -q 'build the kernel from a Git checkout of the OS source' "$work/run.log"
rm -rf "$work/no-git"
test -s "$TEST_OUT/netbsd-EMBER64"
test -s "$TEST_OUT/rpi5button.kmod"
test -s "$TEST_OUT/bcmexpgpio.kmod"
test -s "$TEST_OUT/sun60i-a733-orangepi-zero3w.dtb"
test -s "$TEST_OUT/sun60i-a733-orangepi-zero3w-diagnostic.dtb"
test -s "$TEST_OUT/sun60i-a733-orangepi-zero4-graphics.dtb"
test -s "$TEST_OUT/sun60i-a733-orangepi-zero4-npu-observe.dtb"
test -f "$TEST_OUT/obj/kernels/EMBER64/.ember-version-inputs"
grep -Fq -- "-V MKREPRO=yes -V MKREPRO_TIMESTAMP=1700000000" "$TEST_LOG"
grep -q 'build.sh .* -m evbarm -a aarch64 ' "$TEST_LOG"
grep -q ' -u ' "$TEST_LOG"
grep -q ' -c clang ' "$TEST_LOG"
grep -Fq -- "-V EMBER_LLVM_SOURCE=$EMBER_LLVM_SOURCE" "$TEST_LOG"
grep -Fq -- "-V EMBER_BYACC_SOURCE=$EMBER_BYACC_SOURCE" "$TEST_LOG"
grep -Fq -- "-V EMBER_HEIMDAL_SOURCE=$EMBER_HEIMDAL_SOURCE" "$TEST_LOG"
grep -q 'cpp .*/target-cpp --target=aarch64--netbsd -E ' "$TEST_LOG"
grep -q 'EMBER_KERNEL_OBJDIR=.*/obj/kernels/EMBER64' "$TEST_LOG"
grep -q 'cpp .*/tools/bin/target-cpp ' "$TEST_LOG"
grep -q 'dtc .*/tools/bin/nbdtc ' "$TEST_LOG"
! grep -q native-make "$TEST_LOG"
check_contract_counts 25
# A previous invocation's generated bindings may select older flag arguments,
# and its routing may come from an older OS native-tool contract.
# Only these caller-owned routing directories are refreshed; objects stay reusable.
printf 'previous compiler flags\n' > "$TEST_OUT/native-check-commands/selection.json"
: > "$TEST_OUT/native-build-tools/previous-contract-member"
# An unchanged BUILDINFO must retain the incremental version object.
printf 'same-buildinfo-source\n' > "$TEST_OUT/obj/kernels/EMBER64/vers.c"
printf 'same-buildinfo-object\n' > "$TEST_OUT/obj/kernels/EMBER64/vers.o"
: > "$TEST_LOG"
sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1
test ! -e "$TEST_OUT/native-build-tools/previous-contract-member"
test "$(cat "$TEST_OUT/obj/kernels/EMBER64/vers.c")" = same-buildinfo-source
test "$(cat "$TEST_OUT/obj/kernels/EMBER64/vers.o")" = same-buildinfo-object
# Ctrl-C reaches the whole build. The SDK runner then exits with an error
# status, and the interrupted wrapper must still release its output.
export TEST_OUT="$work/interrupt"
FAIL_AT=interrupt "$TEST_PYTHON" -c 'import os, signal, sys
signal.signal(signal.SIGINT, signal.SIG_DFL)
os.setsid()
os.execv(sys.argv[1], sys.argv[1:])' \
    "$TEST_SHELL" "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1 &
interrupted=$!
tries=0
while [ ! -e "$TEST_ROOT/interrupt-ready" ]; do
    tries=$((tries + 1))
    if [ "$tries" -gt 300 ] || ! kill -0 "$interrupted" 2>/dev/null; then
        kill -KILL -"$interrupted" 2>/dev/null || :
        echo 'interrupt fixture did not start' >&2; exit 1
    fi
    sleep 0.1
done
kill -INT -"$interrupted"
if wait "$interrupted"; then
    echo 'accepted an interrupted build' >&2; exit 1
fi
if [ -e "$TEST_OUT/.build-lock" ]; then
    echo 'interrupted build left .build-lock' >&2; exit 1
fi
test ! -e "$TEST_OUT/netbsd-EMBER64"
# A trial configuration outside the OS is selected by its absolute path.
mkdir -p "$work/trials"
printf 'include "arch/evbarm/conf/EMBER64"\n' > "$work/trials/EMBER64_TRIAL"
export TEST_OUT="$work/external"
# An old CEMAC module must not stay next to a kernel with CEMAC built in.
mkdir -p "$TEST_OUT"
printf stale > "$TEST_OUT/if_cemac_acpi.kmod"
: > "$TEST_LOG"
"$TEST_SHELL" "$work/src/ember/build-kernel.sh" "$TEST_OUT" "$work/trials/EMBER64_TRIAL" \
    > "$work/run.log" 2>&1
test -s "$TEST_OUT/netbsd-EMBER64_TRIAL"
test ! -e "$TEST_OUT/if_cemac_acpi.kmod"
grep -q "kernel=$work/trials/EMBER64_TRIAL" "$TEST_LOG"
# The board DTBs do not depend on the configuration.
test -s "$TEST_OUT/sun50i-a133-ys-m33.dtb"
grep -q 'sun50i-a133-ys-m33.dts' "$TEST_LOG"
cp "$work/trials/EMBER64_TRIAL" "$work/trials/EMBER64"
if "$TEST_SHELL" "$work/src/ember/build-kernel.sh" "$work/clash" "$work/trials/EMBER64" \
    > "$work/run.log" 2>&1; then
    echo 'FAIL: an external configuration replaced an OS configuration name' >&2
    exit 1
fi
grep -q 'has the name of the OS configuration EMBER64' "$work/run.log"
export TEST_OUT="$work/cross"
# Reuse all objects, but the selected kernel must embed the new source revision.
commit_fixture next
printf 'old-source-id\n' > "$TEST_OUT/obj/kernels/EMBER64/vers.c"
printf 'old-object-id\n' > "$TEST_OUT/obj/kernels/EMBER64/vers.o"
printf 'keep-object\n' > "$TEST_OUT/obj/kernels/EMBER64/keep.o"
mkdir -p "$TEST_OUT/obj/kernels/OTHER"
printf 'other-source-id\n' > "$TEST_OUT/obj/kernels/OTHER/vers.c"
printf 'other-object-id\n' > "$TEST_OUT/obj/kernels/OTHER/vers.o"
: > "$TEST_LOG"
sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1
new_id="EmberBSD:$(git -C "$work/src" rev-parse HEAD)"
if [ "$(cat "$TEST_OUT/netbsd-EMBER64")" != "$new_id" ]; then
    echo 'stale kernel BUILDINFO survived the incremental rebuild' >&2
    exit 1
fi
test "$(cat "$TEST_OUT/obj/kernels/EMBER64/vers.c")" = "$new_id"
test "$(cat "$TEST_OUT/obj/kernels/EMBER64/vers.o")" = "$new_id"
test "$(cat "$TEST_OUT/obj/kernels/EMBER64/keep.o")" = keep-object
test "$(cat "$TEST_OUT/obj/kernels/OTHER/vers.c")" = other-source-id
test "$(cat "$TEST_OUT/obj/kernels/OTHER/vers.o")" = other-object-id
check_contract_counts 25
# A firmware-dependent contract is pending by default, never silently passed.
! grep -q '^pvr-query-contract ' "$TEST_LOG"
grep -q 'PowerVR metadata query contract pending:' "$TEST_OUT/contracts.log"
# A new source timestamp regenerates only the version object.
: > "$TEST_LOG"
printf 'old-object-id\n' > "$TEST_OUT/obj/kernels/EMBER64/vers.o"
MKREPRO_TIMESTAMP=1700000001 sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1
if [ "$(cat "$TEST_OUT/obj/kernels/EMBER64/vers.o")" = old-object-id ]; then
    echo 'stale kernel timestamp survived the incremental rebuild' >&2
    exit 1
fi
test "$(cat "$TEST_OUT/obj/kernels/EMBER64/keep.o")" = keep-object
grep -Fq -- "-V MKREPRO_TIMESTAMP=1700000001" "$TEST_LOG"
# Objects of a build before the version record may hold host paths.
rm "$TEST_OUT/obj/kernels/EMBER64/.ember-version-inputs"
printf 'legacy-object\n' > "$TEST_OUT/obj/kernels/EMBER64/legacy.o"
: > "$TEST_LOG"
MKREPRO_TIMESTAMP=1700000001 sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1
test ! -e "$TEST_OUT/obj/kernels/EMBER64/legacy.o"
# A failed build after the cleanup does not remove the objects again.
rm "$TEST_OUT/obj/kernels/EMBER64/.ember-version-inputs"
printf 'survivor\n' > "$TEST_OUT/obj/kernels/EMBER64/survivor.o"
if EMBER_HOST_BFD_CONFIG=relative MKREPRO_TIMESTAMP=1700000001 sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1; then
    echo 'accepted a relative BFD configuration' >&2; exit 1
fi
test -f "$TEST_OUT/obj/kernels/EMBER64/survivor.o"
: > "$TEST_LOG"
MKREPRO_TIMESTAMP=1700000001 sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1
test -f "$TEST_OUT/obj/kernels/EMBER64/.ember-version-inputs"
# Uncommitted changes of tracked files are part of the recorded revision.
printf '# local change\n' >> "$work/src/sys/arch/evbarm/conf/EMBER64"
: > "$TEST_LOG"
(unset MKREPRO_TIMESTAMP; exec sh "$work/src/ember/build-kernel.sh" "$TEST_OUT") > "$work/run.log" 2>&1
grep -Fq -- "-V BUILDINFO=$new_id-modified " "$TEST_LOG"
grep -Fq -- "-V MKREPRO_TIMESTAMP=$(git -C "$work/src" log -1 --format=%ct HEAD) " "$TEST_LOG"
git -C "$work/src" checkout -q -- sys/arch/evbarm/conf/EMBER64
check_contract_counts 25
# A selected zlib source reaches build.sh as make data.
: > "$TEST_LOG"
TEST_ZLIB=yes EMBER_ZLIB_SOURCE="$work/zlib" sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1
grep -Fq -- "-V EMBER_ZLIB_SOURCE=$work/zlib" "$TEST_LOG"
# A module that reads a source which ember/shared-sources.json does not
# declare for the kernel stops the build without a result.
: > "$TEST_LOG"
if TEST_MODULE_SOURCE=EMBER_ZLIB_SOURCE sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1; then
    echo 'accepted an undeclared kernel source' >&2; exit 1
fi
grep -q 'EMBER64 reads EMBER_LLVM_SOURCE EMBER_ZLIB_SOURCE, but ember/shared-sources.json declares EMBER_LLVM_SOURCE' \
    "$TEST_OUT/shared-sources.log"
test ! -e "$TEST_OUT/netbsd-EMBER64"
# Preserve the existing single-executable CPP spelling, including spaces.
: > "$TEST_LOG"
TEST_CPP_SINGLE=yes sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1
grep -q 'cpp .*/tools/bin/target cpp -P ' "$TEST_LOG"
: > "$work/pinned firmware"
: > "$TEST_LOG"
CC="$work/bin/host-cc" CXX="$work/bin/host-cxx" CFLAGS=-Dfixture_host CXXFLAGS=-Dfixture_cxx LDFLAGS=-Lfixture-host PVR_QUERY_FIRMWARE="$work/pinned firmware" sh "$work/src/ember/tools/kernel-contracts.sh" \
    "$work/src" portable > "$work/query.log" 2>&1
test "$(grep -c '^pvr-query-contract ' "$TEST_LOG")" -eq 1
! grep -q 'PowerVR metadata query contract pending:' "$work/query.log"
: > "$TEST_LOG"
if CC="$work/bin/host-cc" CXX="$work/bin/host-cxx" CFLAGS=-Dfixture_host CXXFLAGS=-Dfixture_cxx LDFLAGS=-Lfixture-host PVR_QUERY_FIRMWARE="$work/pinned firmware" FAIL_AT=pvr-query-contract.sh \
    sh "$work/src/ember/tools/kernel-contracts.sh" "$work/src" portable \
    > "$work/query.log" 2>&1; then
    echo 'accepted firmware query failure' >&2; exit 1
fi
grep -q 'injected contract failure: pvr-query-contract.sh' "$work/query.log"
! grep -q '^gpu-contract bcm2712-display-contract.sh ' "$TEST_LOG"
outputs='netbsd-EMBER64 netbsd-EMBER64.img bcm2837-rpi-zero-2-w.dtb
sun60i-a733-orangepi-zero4.dtb sun60i-a733-orangepi-zero3w.dtb
sun60i-a733-orangepi-zero3w-diagnostic.dtb sun60i-a733-orangepi-zero4-graphics.dtb
sun60i-a733-orangepi-zero4-npu-observe.dtb sun50i-a133-ys-m33.dtb
bcm2712btcom.kmod bcmexpgpio.kmod rp1wmcodec.kmod rpi5button.kmod'
export TEST_OUT="$work/a133-dtb-failure"
mkdir -p "$TEST_OUT"
for output in netbsd-EMBER64 netbsd-EMBER64.img sun50i-a133-ys-m33.dtb; do
    printf stale > "$TEST_OUT/$output"
done
if FAIL_AT=a133-dtb "$TEST_SHELL" "$work/src/ember/build-kernel.sh" \
    "$TEST_OUT" EMBER64 > "$work/run.log" 2>&1; then
    echo 'accepted A133 DTB failure' >&2; exit 1
fi
for output in netbsd-EMBER64 netbsd-EMBER64.img sun50i-a133-ys-m33.dtb; do
    test ! -e "$TEST_OUT/$output"
done
test ! -e "$TEST_OUT/.build-lock"
grep -q 'sun50i-a133-ys-m33.dtb' "$TEST_LOG"
export TEST_OUT="$work/cross"
root_argument_failures='linux-idr-contract.sh i915-elsq-desc-contract.sh
i915-rps-lifetime-contract.sh drm-pci-identity-contract.sh drm-native-identity-contract.sh
drm618-native-identity-contract.sh linux-rcu-replace-contract.sh
drm-gem-fb-contract.rb bcmv3d-resv-contract.rb bcmv3d-read-contract.rb
bcmv3d-vblank-contract.rb bcmv3d-vblank-native-contract.rb bcmv3d-flip-contract.rb
bcmv3d-scanout-contract.rb bcmv3d-job-resv-contract.rb serial-console-ready-contract.rb
bootfb-serial-handoff-contract.rb late-splash-contract.rb'
root_argument_failures_checked=0
for failure in tools module cpp dtb diagnostic-dtb graphics-dtb contract publish; do
    : > "$TEST_LOG"
    for output in $outputs; do
        printf stale > "$TEST_OUT/$output"
    done
    if FAIL_AT=$failure sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1; then
        echo "accepted failure: $failure" >&2; exit 1
    fi
    for output in $outputs; do
        test ! -e "$TEST_OUT/$output"
    done
done
echo 'PASS: build failures clear outputs'
sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1
for failure in $root_argument_failures contract a733-contract a133-gpu-preflight-contract.sh \
    a733-gpu-vm-contract.sh a733-gpu-fwcompute-vm-contract.sh \
    a733-gpu-fwheap-observe-contract.sh a733-gpu-fwbridge-contract.sh \
    a733-gpu-fwservice-contract.sh pvr-exec-contract.sh \
    pvr-render-contract.sh pvr-heap-contract.sh pvr-bo-contract.sh pvr-vm-contract.sh pvr-file-contract.sh pvr-stream-contract.sh pvr-context-contract.sh pvr-hwrt-contract.sh pvr-submit-contract.sh pvr-render-attach-contract.sh \
    drm-scheduler-contract.sh gpu-contract drm-sync-file-contract.sh drm-syncobj-flatten-contract.sh bcm2712-display-contract.sh \
    bcm2712-display-irq-contract.sh bcm2712-display-hsm-contract.sh bcm2712-display-dvp-contract.sh dmabuf-map dmabuf-lifetime dmabuf-array dmabuf-sync ruby-contract simplefb-contract.rb drm-hotplug-contract.rb \
    bcm2712-v3d-prime-contract.rb bcm2712-v3d-bo-stats-contract.rb network-contract cemac-stop.sh bwfm-link-check.sh \
    aicwf-command.sh aicwf-usb-id.sh aicwf-sta.sh aicwf-vht.sh drm2-linux-compat.sh \
    usb-xhci-port-change-contract.py firmload-contract.py aic8800dc-u02-kit.py \
    usb-hub-reset-changes.sh usb-hub-address-retry.sh xhci-command-abort.sh acpi-sleep-disabled.sh \
    dwc2-port-reset.sh rk3506-radio.sh net80211-eapol-protect.sh imt-touchpad.sh \
    drm2-firmware-path.sh efidrm-kver.sh genfb-pci-pwm.sh x86-fb-owner.sh amd64-intr-stack.sh; do
    : > "$TEST_LOG"
    if FAIL_AT=$failure sh "$work/src/ember/check-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1; then
        echo "accepted contract failure: $failure" >&2; exit 1
    fi
    # A contract failure does not remove the kernel build outputs.
    test -s "$TEST_OUT/netbsd-EMBER64"
    test ! -e "$TEST_OUT/.build-lock"
    case "$failure" in
    a133-gpu-preflight-contract.sh)
        grep -Fq "injected contract failure: $failure" "$TEST_OUT/contracts.log"
        ! grep -q '^gpu-contract ' "$TEST_LOG"
        ;;
    a733-contract|a733-gpu-vm-contract.sh)
        grep -Fq 'injected contract failure: a733-' "$TEST_OUT/contracts.log"
        ! grep -q '^gpu-contract ' "$TEST_LOG"
        ;;
    a733-gpu-fwcompute-vm-contract.sh|a733-gpu-fwheap-observe-contract.sh|a733-gpu-fwbridge-contract.sh|a733-gpu-fwservice-contract.sh|drm-scheduler-contract.sh|pvr-*-contract.sh)
        grep -Fq "injected contract failure: $failure" "$TEST_OUT/contracts.log"
        ! grep -q '^gpu-contract bcm2712-display-contract.sh ' "$TEST_LOG"
        ;;
    bcm2712-display-contract.sh|bcm2712-display-irq-contract.sh|bcm2712-display-hsm-contract.sh|bcm2712-display-dvp-contract.sh)
        grep -Fq "gpu-contract $failure " "$TEST_LOG"
        grep -Fq "injected contract failure: $failure" "$TEST_OUT/contracts.log"
        ! grep -q '^gpu-contract bcm2712-v3d-contract.sh ' "$TEST_LOG"
        ;;
    drm-sync-file-contract.sh)
        grep -Fq "gpu-contract $failure " "$TEST_LOG"
        grep -Fq "injected contract failure: $failure" "$TEST_OUT/contracts.log"
        ! grep -q '^gpu-contract drm-syncobj-wait-contract.sh ' "$TEST_LOG"
        ;;
    drm-syncobj-flatten-contract.sh)
        grep -Fq "gpu-contract $failure " "$TEST_LOG"
        ! grep -q '^gpu-contract drm-jiffies-contract.sh ' "$TEST_LOG"
        ;;
    cemac-stop.sh)
        grep -Fq "network-contract $failure " "$TEST_LOG"
        grep -Fq "injected contract failure: $failure" "$TEST_OUT/contracts.log"
        ! grep -q '^network-contract bwfm-link-events.sh ' "$TEST_LOG"
        ;;
    drm2-linux-compat.sh)
        grep -Fq "network-contract $failure " "$TEST_LOG"
        grep -Fq "injected contract failure: $failure" "$TEST_OUT/contracts.log"
        ;;
    usb-xhci-port-change-contract.py|firmload-contract.py|aic8800dc-u02-kit.py)
        grep -Fq "injected contract failure: $failure" "$TEST_OUT/contracts.log"
        ! grep -q '^network-contract aicwf-sta.sh ' "$TEST_LOG"
        ;;
    dwc2-port-reset.sh|rk3506-radio.sh|net80211-eapol-protect.sh|imt-touchpad.sh|drm2-firmware-path.sh|efidrm-kver.sh|genfb-pci-pwm.sh|x86-fb-owner.sh|amd64-intr-stack.sh|usb-hub-reset-changes.sh|usb-hub-address-retry.sh|xhci-command-abort.sh|acpi-sleep-disabled.sh)
        grep -Fxq "device-contract $failure" "$TEST_LOG"
        grep -Fq "injected contract failure: $failure" "$TEST_OUT/contracts.log"
        ;;
    aicwf-command.sh|aicwf-usb-id.sh|aicwf-sta.sh|aicwf-vht.sh)
        grep -Fq "network-contract $failure " "$TEST_LOG"
        grep -Fq "injected contract failure: $failure" "$TEST_OUT/contracts.log"
        ! grep -q '^network-contract bwfm-scan-padding.sh ' "$TEST_LOG"
        ;;
    esac
    for root_failure in $root_argument_failures; do
        [ "$failure" = "$root_failure" ] || continue
        case $failure in
        *.rb) expected="ruby-contract $work/src/ember/tools/$failure $work/src";;
        *.sh) expected="gpu-contract $failure $work/src";;
        esac
        test "$(tail -n 1 "$TEST_LOG")" = "$expected"
        grep -Fq "injected contract failure: $failure" "$TEST_OUT/contracts.log"
        root_argument_failures_checked=$((root_argument_failures_checked + 1))
    done
done
test "$root_argument_failures_checked" -eq 18
echo "PASS: $root_argument_failures_checked explicit-root contract failures stop dispatch"
: > "$TEST_LOG"
TEST_HOST=NetBSD EMBER_COMPILER_FAMILY=gcc EMBER_EXTERNAL_TOOLCHAIN=/cross/gcc16 \
    sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1
grep -q 'EXTERNAL_TOOLCHAIN=/cross/gcc16' "$TEST_LOG"
grep -q ' -c gcc ' "$TEST_LOG"
grep -q 'TOOLCHAIN_MISSING=yes' "$TEST_LOG"
! grep -q native-make "$TEST_LOG"
check_contract_counts 29 NetBSD
export TEST_OUT="$work/native"
: > "$TEST_LOG"
TEST_HOST=NetBSD EMBER_BUILD_MODE=native sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1
! grep -q native-make "$TEST_LOG"
grep -q build.sh "$TEST_LOG"
test -s "$TEST_OUT/bcm2712btcom.kmod"
check_contract_counts 29 NetBSD
if EMBER_BUILD_MODE=native sh "$work/src/ember/build-kernel.sh" "$work/wrong-host" > "$work/run.log" 2>&1; then
    echo 'accepted native tools on Darwin' >&2; exit 1
fi
# ARMv7 stages the two boot formats and the device tree from this build.
export TEST_OUT="$work/earmv7hf"
: > "$TEST_LOG"
EMBER_KERNEL_TARGET=earmv7hf sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1
grep -q 'build.sh .* -m evbarm -a earmv7hf ' "$TEST_LOG"
for artifact in netbsd-GENERIC netbsd-GENERIC.img netbsd-GENERIC.ub rk3506b-luckfox-lyra-zero-w.dtb; do
    test -s "$TEST_OUT/$artifact"
done
! grep -q 'a733-boot-modes-contract' "$TEST_LOG"
if FAIL_AT=dtb EMBER_KERNEL_TARGET=earmv7hf sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1; then
    echo 'accepted a failed ARMv7 DTB build' >&2; exit 1
fi
for artifact in netbsd-GENERIC netbsd-GENERIC.img netbsd-GENERIC.ub rk3506b-luckfox-lyra-zero-w.dtb; do
    test ! -e "$TEST_OUT/$artifact"
done
# amd64: the same kernel and module orchestration, without board device trees
# or a kernel image.
export TEST_OUT="$work/amd64"
: > "$TEST_LOG"
EMBER_KERNEL_TARGET=amd64 sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" \
    GENERIC_ARL_TOUCHPAD_HZ1000 > "$work/run.log" 2>&1
grep -q 'build.sh .* -m amd64 -a x86_64 ' "$TEST_LOG"
grep -q ' kernel=GENERIC_ARL_TOUCHPAD_HZ1000' "$TEST_LOG"
test -s "$TEST_OUT/netbsd-GENERIC_ARL_TOUCHPAD_HZ1000"
test ! -e "$TEST_OUT/netbsd-GENERIC_ARL_TOUCHPAD_HZ1000.img"
test -s "$TEST_OUT/efidrm.kmod"
test -s "$TEST_OUT/usbverbose.kmod"
test ! -e "$TEST_OUT/bcm2712btcom.kmod"
! ls "$TEST_OUT"/*.dtb > /dev/null 2>&1
grep -q 'EMBER_KERNEL_OBJDIR=.*/obj/kernels/GENERIC_ARL_TOUCHPAD_HZ1000' "$TEST_LOG"
! grep -Eq '^(cpp|dtc) ' "$TEST_LOG"
! grep -q a733-boot-modes-contract "$TEST_LOG"
grep -q '^contract .*/shared-sources.py check-kernel .* GENERIC_ARL_TOUCHPAD_HZ1000 EMBER_LLVM_SOURCE$' "$TEST_LOG"
# Only a producer run with a new object tree may create a release boot set.
test -z "$(git -C "$work/src" status --porcelain)"
build_boot_set() {
    TEST_OUT=$1 TEST_BOOT_SET=yes EMBER_KERNEL_TARGET=amd64 \
        EMBER_KERNEL_BOOT_SET=msi-vector-17hx-amd64 \
        sh "$work/src/ember/build-kernel.sh" "$1" "${2:-MSI_VECTOR_17HX_HZ1000}" \
        > "$work/run.log" 2>&1
}
if ! build_boot_set "$work/amd64-release"; then
    echo 'MSI boot set producer rejected a clean build' >&2; exit 1
fi
bundle="$work/amd64-release/boot-set"
test -f "$bundle/boot.tar.xz" || { echo 'MSI boot set missing' >&2; exit 1; }
tar -tJf "$bundle/boot.tar.xz" > "$work/members"
test "$(cat "$work/members")" = 'netbsd
modules/efidrm.kmod
modules/if_iwx.kmod
modules/usbverbose.kmod
modules/ivpu.kmod'
mkdir "$work/boot-extract"
tar -xpf "$bundle/boot.tar.xz" -C "$work/boot-extract"
for module in efidrm if_iwx usbverbose ivpu; do
    cmp "$work/boot-extract/modules/$module.kmod" "$work/amd64-release/$module.kmod"
done
cmp "$work/boot-extract/netbsd" "$work/amd64-release/netbsd-MSI_VECTOR_17HX_HZ1000"
commit=$(git -C "$work/src" rev-parse HEAD)
"$TEST_PYTHON" "$repo/ember/tools/boot-set.py" "$bundle" "$commit"
if "$TEST_PYTHON" "$repo/ember/tools/boot-set.py" "$bundle" "$(printf '%040d' 0)"; then
    echo 'verified a boot set for another OS commit' >&2; exit 1
fi
cp -R "$bundle" "$work/changed-boot-set"
printf changed >> "$work/changed-boot-set/boot.tar.xz"
if "$TEST_PYTHON" "$repo/ember/tools/boot-set.py" "$work/changed-boot-set" "$commit"; then
    echo 'verified a changed archive' >&2; exit 1
fi
cp -R "$bundle" "$work/changed-receipt"
"$TEST_PYTHON" - "$work/changed-receipt/receipt.json" <<'PY'
import json
from pathlib import Path
import sys

path = Path(sys.argv[1])
receipt = json.loads(path.read_text())
receipt["unpacked_size"] += 1
path.write_text(json.dumps(receipt))
PY
if "$TEST_PYTHON" "$repo/ember/tools/boot-set.py" "$work/changed-receipt" "$commit"; then
    echo 'verified the wrong unpacked size' >&2; exit 1
fi
if build_boot_set "$work/amd64-release"; then
    echo 'overwrote the existing release output' >&2; exit 1
fi
"$TEST_PYTHON" "$repo/ember/tools/boot-set.py" "$bundle" "$commit"
if build_boot_set "$work/foreign-config" GENERIC_ARL_TOUCHPAD_HZ1000; then
    echo 'accepted the old MSI profile kernel configuration' >&2; exit 1
fi
for failure in config commit module build; do
    case "$failure" in
    config) (TEST_BOOT_TAG=OXV113_TRIAL build_boot_set "$work/boot-$failure") && exit 1;;
    commit) (TEST_BOOT_ID=EmberBSD:$(printf '%040d' 0) build_boot_set "$work/boot-$failure") && exit 1;;
    module) (TEST_BOOT_BAD_MODULE=if_iwx build_boot_set "$work/boot-$failure") && exit 1;;
    build) (FAIL_AT=module build_boot_set "$work/boot-$failure") && exit 1;;
    esac
    test ! -e "$work/boot-$failure/boot-set"
done
touch "$work/src/dirty-source"
if build_boot_set "$work/dirty-boot"; then
    echo 'produced a release boot set from a dirty checkout' >&2; exit 1
fi
rm "$work/src/dirty-source"
test ! -e "$work/dirty-boot/boot-set"
# The tablet set holds the ELF kernel and the image for its U-Boot. It has no
# modules, no trees and no debug kernel.
build_tablet_set() {
    TEST_OUT=$1 TEST_BOOT_SET=yes EMBER_KERNEL_TARGET=aarch64 \
        EMBER_KERNEL_BOOT_SET=a133-ys-m33 \
        sh "$work/src/ember/build-kernel.sh" "$1" "${2:-EMBER64_A133}" \
        > "$work/run.log" 2>&1
}
if ! build_tablet_set "$work/a133-release"; then
    echo 'tablet boot set producer rejected a clean build' >&2; exit 1
fi
bundle="$work/a133-release/boot-set"
tar -tJf "$bundle/boot.tar.xz" > "$work/members"
test "$(cat "$work/members")" = 'netbsd
netbsd.img
rc.d/a133_boot_health
rc.d/a133_gpu
rc.d/a133_private_video
rc.d/a133_wifi_health
rc.d/rtwsdio_keyed
rc.d/rtwsdio_ready'
mkdir "$work/a133-extract"
tar -xpf "$bundle/boot.tar.xz" -C "$work/a133-extract"
cmp "$work/a133-extract/netbsd" "$work/a133-release/netbsd-EMBER64_A133"
cmp "$work/a133-extract/netbsd.img" "$work/a133-release/netbsd-EMBER64_A133.img"
cmp "$work/a133-extract/rc.d/a133_boot_health" "$repo/ember/boot/a133-boot-health.rc"
test -x "$work/a133-extract/rc.d/a133_boot_health"
cmp "$work/a133-extract/rc.d/a133_wifi_health" "$repo/ember/boot/a133-wifi-health.rc"
test -x "$work/a133-extract/rc.d/a133_wifi_health"
"$TEST_PYTHON" "$repo/ember/tools/boot-set.py" "$bundle" "$commit"
if build_tablet_set "$work/a133-config" EMBER64; then
    echo 'accepted a kernel configuration of another profile' >&2; exit 1
fi
if (TEST_IMAGE_TAG=EMBER64 build_tablet_set "$work/a133-image"); then
    echo 'accepted the image of another kernel' >&2; exit 1
fi
test ! -e "$work/a133-image/boot-set"
# The DRM 6.18 profile has its own kernel and ships the i915 module too.
TEST_OUT="$work/amd64-release-618" TEST_BOOT_SET=yes EMBER_KERNEL_TARGET=amd64 \
    EMBER_KERNEL_BOOT_SET=msi-vector-17hx-amd64-drm618 \
    sh "$work/src/ember/build-kernel.sh" "$work/amd64-release-618" MSI_VECTOR_17HX_DRM618 > "$work/run.log" 2>&1
tar -tJf "$work/amd64-release-618/boot-set/boot.tar.xz" > "$work/members"
test "$(cat "$work/members")" = 'netbsd
modules/drmkms618.kmod
modules/drmkms618_sched.kmod
modules/drmkms618_ttm.kmod
modules/efidrm618.kmod
modules/nouveau618.kmod
modules/i915drm618.kmod
modules/if_iwx.kmod
modules/usbverbose.kmod
modules/ivpu.kmod
netbsd.debug/kernel
netbsd.debug/modules/drmkms618.kmod
netbsd.debug/modules/drmkms618_sched.kmod
netbsd.debug/modules/drmkms618_ttm.kmod
netbsd.debug/modules/efidrm618.kmod
netbsd.debug/modules/nouveau618.kmod
netbsd.debug/modules/i915drm618.kmod
netbsd.debug/modules/if_iwx.kmod
netbsd.debug/modules/usbverbose.kmod
netbsd.debug/modules/ivpu.kmod'
# The debug members are the debug build, not copies of the main one.
mkdir "$work/boot-extract-618"
tar -xpf "$work/amd64-release-618/boot-set/boot.tar.xz" -C "$work/boot-extract-618"
grep -q '(MSI_VECTOR_17HX_DRM618_DEBUG)' "$work/boot-extract-618/netbsd.debug/kernel"
! grep -q '(MSI_VECTOR_17HX_DRM618)' "$work/boot-extract-618/netbsd.debug/kernel"
! cmp -s "$work/boot-extract-618/modules/if_iwx.kmod" \
    "$work/boot-extract-618/netbsd.debug/modules/if_iwx.kmod"
"$TEST_PYTHON" "$repo/ember/tools/boot-set.py" "$work/amd64-release-618/boot-set" "$commit"
# A debug kernel of another configuration does not enter the set.
if TEST_DEBUG_TAG=MSI_VECTOR_17HX_DRM618 TEST_OUT="$work/bad-debug" TEST_BOOT_SET=yes \
    EMBER_KERNEL_TARGET=amd64 EMBER_KERNEL_BOOT_SET=msi-vector-17hx-amd64-drm618 \
    sh "$work/src/ember/build-kernel.sh" "$work/bad-debug" MSI_VECTOR_17HX_DRM618 > "$work/run.log" 2>&1; then
    echo 'accepted a debug kernel without the debug configuration' >&2; exit 1
fi
test ! -e "$work/bad-debug/boot-set"
if build_boot_set "$work/foreign-618" MSI_VECTOR_17HX_DRM618; then
    echo 'accepted the DRM 6.18 kernel for the DRM 5.6 profile' >&2; exit 1
fi
echo 'PASS: MSI boot set provenance and installer layout'
# An output keeps the tools and objects of one target.
if sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1; then
    echo 'accepted an aarch64 build into an amd64 output' >&2; exit 1
fi
grep -q 'output holds a amd64 build; use another output for aarch64' "$work/run.log"
test ! -e "$TEST_OUT/.build-lock"
test -s "$TEST_OUT/netbsd-GENERIC_ARL_TOUCHPAD_HZ1000"
# Reuse the output across display stacks. Only the selected drivers may ship.
drm618_modules='drmkms618 drmkms618_sched drmkms618_ttm efidrm618 nouveau618'
for config in GENERIC_ARL_DRM618 GENERIC_ARL_DRM618_DEBUG; do
    EMBER_KERNEL_TARGET=amd64 sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" \
        "$config" > "$work/run.log" 2>&1
    test -s "$TEST_OUT/netbsd-$config"
    test ! -e "$TEST_OUT/efidrm.kmod"
    for module in $drm618_modules usbverbose; do
        test -s "$TEST_OUT/$module.kmod"
    done
done
# The MSI configurations with DRM 6.18 also ship the Wi-Fi and NPU modules.
for config in MSI_VECTOR_17HX_DRM618 MSI_VECTOR_17HX_DRM618_DEBUG; do
    EMBER_KERNEL_TARGET=amd64 sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" \
        "$config" > "$work/run.log" 2>&1
    test -s "$TEST_OUT/netbsd-$config"
    test ! -e "$TEST_OUT/efidrm.kmod"
    for module in $drm618_modules if_iwx ivpu usbverbose; do
        test -s "$TEST_OUT/$module.kmod"
    done
done
EMBER_KERNEL_TARGET=amd64 sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" \
    GENERIC_ARL_TOUCHPAD_HZ1000 > "$work/run.log" 2>&1
test -s "$TEST_OUT/efidrm.kmod"
for module in $drm618_modules if_iwx ivpu; do
    test ! -e "$TEST_OUT/$module.kmod"
done
# A configuration without DRM 6.18 compiles its modules apart from the objects.
grep -q '^nbmake .*MAKEOBJDIR=.*/obj/module-check,}.*EMBER_KERNEL_CONFIG=GENERIC_ARL_TOUCHPAD_HZ1000 .*dependall' "$TEST_LOG"
if FAIL_AT=module EMBER_KERNEL_TARGET=amd64 sh "$work/src/ember/build-kernel.sh" \
    "$TEST_OUT" GENERIC_ARL_DRM618 > "$work/run.log" 2>&1; then
    echo 'published an incomplete DRM 6.18 build' >&2
    exit 1
fi
for module in $drm618_modules efidrm usbverbose; do
    test ! -e "$TEST_OUT/$module.kmod"
done
echo 'PASS: amd64 display module selection'
# The default amd64 configuration is GENERIC. Native mode needs an x86_64 NetBSD host.
export TEST_OUT="$work/amd64-native"
TEST_HOST=NetBSD TEST_ARCH=x86_64 EMBER_KERNEL_TARGET=amd64 EMBER_BUILD_MODE=native \
    sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1
test -s "$TEST_OUT/netbsd-GENERIC"
export TEST_OUT="$work/amd64-refused"
if TEST_HOST=NetBSD EMBER_KERNEL_TARGET=amd64 EMBER_BUILD_MODE=native \
    sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1; then
    echo 'accepted an AArch64 host for a native amd64 kernel' >&2; exit 1
fi
grep -q 'native mode requires a x86_64 NetBSD host' "$work/run.log"
# A configuration of another machine is not selected.
if EMBER_KERNEL_TARGET=amd64 sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" EMBER64 \
    > "$work/run.log" 2>&1; then
    echo 'accepted an evbarm configuration for amd64' >&2; exit 1
fi
grep -q 'kernel configuration missing' "$work/run.log"
if EMBER_KERNEL_TARGET=riscv32 sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" \
    > "$work/run.log" 2>&1; then
    echo 'accepted an unsupported kernel target' >&2; exit 1
fi
grep -q 'EMBER_KERNEL_TARGET must be aarch64, amd64 or earmv7hf' "$work/run.log"
export TEST_OUT="$work/native"
if EMBER_COMPILER_FAMILY=unknown sh "$work/src/ember/build-kernel.sh" "$work/bad-family" > "$work/run.log" 2>&1; then
    echo 'accepted unknown compiler family' >&2; exit 1
fi
grep -q 'EMBER_COMPILER_FAMILY' "$work/run.log"
for llvm in '' relative "$work/missing-llvm" "$work/bad source"; do
    : > "$TEST_LOG"
    if EMBER_LLVM_SOURCE="$llvm" sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1; then
        echo 'accepted missing or invalid common LLVM sources' >&2; exit 1
    fi
    grep -q EMBER_LLVM_SOURCE "$work/run.log"
    ! grep -q '^build.sh ' "$TEST_LOG"
    test ! -e "$TEST_OUT/netbsd-EMBER64"
done
for byacc in '' relative "$work/missing-byacc" "$work/bad source"; do
    : > "$TEST_LOG"
    if EMBER_BYACC_SOURCE="$byacc" sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1; then
        echo 'accepted missing or invalid common byacc source' >&2; exit 1
    fi
    grep -q EMBER_BYACC_SOURCE "$work/run.log"
    ! grep -q '^build.sh ' "$TEST_LOG"
    test ! -e "$TEST_OUT/netbsd-EMBER64"
done
mkdir -p "$work/incomplete-heimdal/lib/asn1"
mkdir -p "$work/receipt-only-heimdal"
: > "$work/receipt-only-heimdal/emberbsd-prepared-source.json"
for heimdal in '' relative "$work/missing-heimdal" "$work/bad source" \
    "$work/incomplete-heimdal" "$work/receipt-only-heimdal"; do
    : > "$TEST_LOG"
    if EMBER_HEIMDAL_SOURCE="$heimdal" sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1; then
        echo 'accepted missing or invalid common Heimdal source' >&2; exit 1
    fi
    grep -q EMBER_HEIMDAL_SOURCE "$work/run.log"
    ! grep -q '^build.sh ' "$TEST_LOG"
    test ! -e "$TEST_OUT/netbsd-EMBER64"
done
for zlib in relative "$work/missing-zlib" "$work/bad source"; do
    : > "$TEST_LOG"
    if EMBER_ZLIB_SOURCE="$zlib" sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1; then
        echo 'accepted missing or invalid common zlib source' >&2; exit 1
    fi
    grep -q EMBER_ZLIB_SOURCE "$work/run.log"
    ! grep -q '^build.sh ' "$TEST_LOG"
    test ! -e "$TEST_OUT/netbsd-EMBER64"
done
# Every required input must be present before starting the tools build.
for input in zlib.h zconf.h zutil.h inflate.c inftrees.c emberbsd-prepared-source.json; do
    rm "$work/zlib/$input"
    : > "$TEST_LOG"
    if EMBER_ZLIB_SOURCE="$work/zlib" sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1; then
        echo "accepted prepared zlib source without $input" >&2; exit 1
    fi
    grep -q EMBER_ZLIB_SOURCE "$work/run.log"
    ! grep -q '^build.sh ' "$TEST_LOG"
    test ! -e "$TEST_OUT/netbsd-EMBER64"
    : > "$work/zlib/$input"
done
# An explicit common BFD input reaches build.sh as ordinary make data.
: > "$work/host-bfd.mk"
: > "$TEST_LOG"
if EMBER_HOST_BFD_CONFIG="$work/host-bfd.mk" FAIL_AT=tools \
    sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1; then
    echo 'accepted injected tools failure' >&2; exit 1
fi
grep -Fq "EMBER_HOST_BFD_CONFIG=$work/host-bfd.mk" "$TEST_LOG"
for bfd in '' relative "$work/missing-bfd.mk"; do
    : > "$TEST_LOG"
    if EMBER_HOST_BFD_CONFIG="$bfd" sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1; then
        echo 'accepted invalid common host BFD input' >&2; exit 1
    fi
    grep -qi 'BFD' "$work/run.log"
    ! grep -q '^build.sh ' "$TEST_LOG"
done
for invalid in sdk prefix family target bfd; do
    : > "$TEST_LOG"
    if (
        case $invalid in
        sdk) EMBERBSD_SDK_SOURCE="$work/missing-sdk"; export EMBERBSD_SDK_SOURCE;;
        prefix) EMBER_HOST_PREFIX=relative; export EMBER_HOST_PREFIX;;
        family) EMBER_HOST_COMPILER_FAMILY=unknown; export EMBER_HOST_COMPILER_FAMILY;;
        target) EMBER_EXTERNAL_TOOLCHAIN=; export EMBER_EXTERNAL_TOOLCHAIN;;
        bfd) unset EMBER_HOST_BFD_CONFIG;;
        esac
        sh "$work/src/ember/build-kernel.sh" "$TEST_OUT"
    ) > "$work/run.log" 2>&1; then
        echo "accepted invalid native-check input: $invalid" >&2; exit 1
    fi
    ! grep -q '^build.sh ' "$TEST_LOG"
    test ! -e "$TEST_OUT/netbsd-EMBER64"
done
export TEST_OUT="$work/host-gcc"
: > "$TEST_LOG"
NETBSD2_PYTHON=/outside/bin/python3 EMBER_HOST_COMPILER_FAMILY=gcc \
    NETBSD2_JOBS=72 sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1
grep -q '^build.sh .* -j72 ' "$TEST_LOG"
grep -q '^native-check gcc python ' "$TEST_LOG"
grep -q ' -c clang ' "$TEST_LOG"
: > "$TEST_LOG"
NETBSD2_PYTHON=/outside/bin/python3 PVR_QUERY_FIRMWARE="$work/pinned firmware" EMBER_HOST_COMPILER_FAMILY=gcc \
    sh "$work/src/ember/check-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1
grep -q '^native-check gcc sh ' "$TEST_LOG"
grep -q '^pvr-query-contract ' "$TEST_LOG"
count_contracts 25
EMBER_NATIVE_ASAN_RESOURCE_DIR="$work/compiler rt/lib/clang/23" \
    sh "$work/src/ember/check-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1
if EMBER_NATIVE_ASAN_RESOURCE_DIR=relative \
    sh "$work/src/ember/check-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1; then
    echo "accepted relative ASan resource directory" >&2; exit 1
fi
grep -q 'EMBER_NATIVE_ASAN_RESOURCE_DIR' "$work/run.log"
for wpa in relative "$work/missing WPA"; do
    : > "$TEST_LOG"
    if EMBER_WPA_SOURCE="$wpa" sh "$work/src/ember/check-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1; then
        echo "accepted invalid WPA source: $wpa" >&2; exit 1
    fi
    grep -q 'EMBER_WPA_SOURCE' "$work/run.log"
    ! grep -q '^native-check ' "$TEST_LOG"
done
for invalid in '' 00 -1 x; do
    if NETBSD2_JOBS=$invalid sh "$work/src/ember/build-kernel.sh" "$work/invalid-jobs" > "$work/run.log" 2>&1; then
        echo "accepted invalid NETBSD2_JOBS: $invalid" >&2; exit 1
    fi
    grep -q 'positive integer' "$work/run.log"
done
if TEST_CPU_CAPACITY=unknown sh "$work/src/ember/build-kernel.sh" "$work/unknown-cpu" > "$work/run.log" 2>&1; then
    echo 'accepted unavailable CPU capacity without override' >&2; exit 1
fi
grep -q 'CPU count is unavailable; select NETBSD2_JOBS explicitly' "$work/run.log"
rm "$work/src/tools/Makefile"
if sh "$work/src/ember/build-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1; then
    echo 'accepted incomplete cross source' >&2; exit 1
fi
grep -q 'full source' "$work/run.log"
test ! -e "$TEST_OUT/netbsd-EMBER64"
test ! -e "$TEST_OUT/bcm2712btcom.kmod"
# The check target refuses a relative output and an output in use.
if sh "$work/src/ember/check-kernel.sh" relative > "$work/run.log" 2>&1; then
    echo 'accepted a relative check output' >&2; exit 1
fi
mkdir -p "$work/busy/.build-lock"
if sh "$work/src/ember/check-kernel.sh" "$work/busy" > "$work/run.log" 2>&1; then
    echo 'accepted a check output in use' >&2; exit 1
fi
test -d "$work/busy/.build-lock"
# Parallel contracts run all contracts and report each failure.
export TEST_OUT="$work/parallel"
: > "$TEST_LOG"
EMBER_CONTRACT_JOBS=4 sh "$work/src/ember/check-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1
count_contracts 25
: > "$TEST_LOG"
if FAIL_AT=a733-power-contract.sh EMBER_CONTRACT_JOBS=4 sh "$work/src/ember/check-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1; then
    echo 'accepted a failed parallel contract' >&2; exit 1
fi
test "$(grep -c '^network-contract ' "$TEST_LOG")" -eq 11
grep -q 'contract failed with status 1: sh .*/a733-power-contract.sh' "$work/run.log"
grep -q '^1 kernel contracts failed$' "$work/run.log"
test ! -e "$TEST_OUT/.build-lock"
if EMBER_CONTRACT_JOBS=0 sh "$work/src/ember/check-kernel.sh" "$TEST_OUT" > "$work/run.log" 2>&1; then
    echo 'accepted EMBER_CONTRACT_JOBS=0' >&2; exit 1
fi
# A base commit selects the contracts whose recorded inputs changed.
mkdir -p "$work/src/sys/arch/x86/x86"
printf 'source\n' > "$work/src/sys/arch/x86/x86/efi_machdep.c"
git -C "$work/src" init -q
git -C "$work/src" add -A
git -C "$work/src" -c user.name=fixture -c user.email=fixture@example.invalid \
    -c commit.gpgsign=false commit -q -m fixture
export TEST_OUT="$work/selected"
if sh "$work/src/ember/check-kernel.sh" "$TEST_OUT" no-such-commit > "$work/run.log" 2>&1; then
    echo 'accepted an unknown base commit' >&2; exit 1
fi
grep -q 'unknown base commit: no-such-commit' "$work/run.log"
contract_lines() { grep -Ec '^(contract|a733-contract|gpu-contract|ruby-contract|network-contract|pvr-query-contract|device-contract|dma-contract) ' "$TEST_LOG" || :; }
# No contract reads a change outside the recorded inputs.
printf 'note\n' > "$work/src/NOTES"
: > "$TEST_LOG"
sh "$work/src/ember/check-kernel.sh" "$TEST_OUT" HEAD > "$work/run.log" 2>&1
test "$(contract_lines)" -eq 0
grep -q '^selected [0-9]* of [0-9]* kernel contracts for 1 changed files$' "$work/run.log"
# The shared deadline contract follows both sides of the watchdog ioctl.
for input in usr.sbin/ember-update/health.c sys/sys/wdog.h sys/dev/sysmon/sysmon_wdog.c; do
    printf '%s\n' "$input" > "$work/changed"
    "$TEST_PYTHON" "$work/src/ember/tools/kernel-contracts-select.py" \
        "$work/src" "$work/changed" "$work/selected-contracts"
    grep -Fxq ember/tests/health-grace.py "$work/selected-contracts"
done
# Changes to the board wiring, attach order and GPIO API select its test.
for input in sys/arch/arm/dts/rk3506b-luckfox-lyra-zero-w.dts \
    sys/arch/evbarm/conf/GENERIC sys/arch/arm/rockchip/files.rockchip \
    sys/arch/arm/rockchip/rk3506_iomux.c sys/arch/arm/rockchip/rk_gpiovar.h; do
    printf '%s\n' "$input" > "$work/changed"
    "$TEST_PYTHON" "$work/src/ember/tools/kernel-contracts-select.py" \
        "$work/src" "$work/changed" "$work/selected-contracts" > "$work/run.log"
    grep -Fxq 'ember/tests/rk3506-radio.sh' "$work/selected-contracts"
done
# The IRQ fixture uses the platform headers selected by ACPICA.
printf '%s\n' sys/external/bsd/acpica/dist/include/platform/aclinux.h > "$work/changed"
"$TEST_PYTHON" "$work/src/ember/tools/kernel-contracts-select.py" \
    "$work/src" "$work/changed" "$work/selected-contracts" > "$work/run.log"
grep -Fxq 'ember/tests/acpi-pci-link-irq-contract.sh' "$work/selected-contracts"
# The PowerVR BO model also compiles the kernel page allocator.
printf '%s\n' sys/uvm/uvm_pglist.c > "$work/changed"
"$TEST_PYTHON" "$work/src/ember/tools/kernel-contracts-select.py" \
    "$work/src" "$work/changed" "$work/selected-contracts" > "$work/run.log"
for contract in dma-memory pglist-single pglist-wait pvr-bo; do
    grep -Fxq "ember/tools/$contract-contract.sh" "$work/selected-contracts"
done
# A move out of a recorded directory selects the contracts that read it.
git -C "$work/src" mv sys/arch/x86/x86/efi_machdep.c sys/moved.c
: > "$TEST_LOG"
sh "$work/src/ember/check-kernel.sh" "$TEST_OUT" HEAD > "$work/run.log" 2>&1
test "$(contract_lines)" -eq 1
grep -q '^contract .*/ember/tests/efi-runtime-copy-contract.py ' "$TEST_LOG"
git -C "$work/src" mv sys/moved.c sys/arch/x86/x86/efi_machdep.c
# A change in a recorded directory selects only the contracts that read it.
printf 'change\n' >> "$work/src/sys/arch/x86/x86/efi_machdep.c"
: > "$TEST_LOG"
sh "$work/src/ember/check-kernel.sh" "$TEST_OUT" HEAD > "$work/run.log" 2>&1
test "$(contract_lines)" -eq 1
grep -q '^contract .*/ember/tests/efi-runtime-copy-contract.py ' "$TEST_LOG"
# A new subdirectory below a recursive input selects its contract.
display=sys/external/bsd/drm2/dist/drm/amd/display
mkdir -p "$work/src/$display/new"
printf 'change\n' > "$work/src/$display/new/format.h"
: > "$TEST_LOG"
sh "$work/src/ember/check-kernel.sh" "$TEST_OUT" HEAD > "$work/run.log" 2>&1
test "$(contract_lines)" -eq 2
grep -q '^contract .*/ember/tests/amdgpu-display-format-contract.py ' "$TEST_LOG"
# A change to a stub contract selects that contract.
printf '# changed\n' >> "$work/src/ember/tools/a733-power-contract.sh"
: > "$TEST_LOG"
sh "$work/src/ember/check-kernel.sh" "$TEST_OUT" HEAD > "$work/run.log" 2>&1
test "$(contract_lines)" -eq 3
grep -q '^a733-contract a733-power-contract.sh' "$TEST_LOG"
# A change to the dispatcher selects all contracts.
printf '# changed\n' >> "$work/src/ember/tools/kernel-contracts.sh"
: > "$TEST_LOG"
sh "$work/src/ember/check-kernel.sh" "$TEST_OUT" HEAD > "$work/run.log" 2>&1
count_contracts 25
# --outputs prints the kernel files of a target and builds nothing.
test "$(sh "$work/src/ember/build-kernel.sh" --outputs)" = 'netbsd-EMBER64
netbsd-EMBER64.img'
test "$(EMBER_KERNEL_TARGET=amd64 sh "$work/src/ember/build-kernel.sh" --outputs GENERIC_ARL)" = netbsd-GENERIC_ARL
test "$(EMBER_KERNEL_TARGET=earmv7hf sh "$work/src/ember/build-kernel.sh" --outputs)" = 'netbsd-GENERIC
netbsd-GENERIC.img
netbsd-GENERIC.ub
rk3506b-luckfox-lyra-zero-w.dtb'
test "$(sh "$work/src/ember/build-kernel.sh" --outputs "$work/trials/EMBER64_TRIAL")" = 'netbsd-EMBER64_TRIAL
netbsd-EMBER64_TRIAL.img'
if EMBER_KERNEL_TARGET=riscv32 sh "$work/src/ember/build-kernel.sh" --outputs > "$work/run.log" 2>&1; then
    echo 'FAIL: --outputs accepted an unknown target' >&2; exit 1
fi
if sh "$work/src/ember/build-kernel.sh" --outputs 'bad name' > "$work/run.log" 2>&1; then
    echo 'FAIL: --outputs accepted an invalid configuration' >&2; exit 1
fi
echo 'PASS: cross/native routing, AArch64, ARMv7 and amd64 targets, --outputs, refreshed kernel identity, retained objects, matched module headers, external tools, base/A733/GPU/Ruby/CEMAC/Wi-Fi contract dispatch and selection, failure cleanup'
echo 'MODEL ONLY: SDK build and check boundaries used controlled fixtures; no production kernel, module, CPP, or DTC build ran.'
