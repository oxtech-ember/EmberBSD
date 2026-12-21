#!/bin/sh
# Origin: EmberBSD (AI-assisted). Run inside the SDK native OS environment.
# The caller holds the output lock and publishes only after its checks pass.
set -eu
src=$1 out=$2 stage=$3 target=$4 config=$5 kernel_obj=$6 make=$7 jobs=$8
shift 8
modules=$1 lyra_dtb=$2 boot_set=$3 llvm_source=$4 selected=$5

fail() { echo "$*" >&2; exit 1; }
run_make() {
    "$HOST_SH" "$make" -m "$src/share/mk" "EMBER_LLVM_SOURCE=$llvm_source" "$@"
}
run_tool() {
    case "${1:-}" in
    /*) [ -f "$1" ] && [ -x "$1" ] || fail "invalid kernel tool: $1" ;;
    *) fail 'kernel tools require absolute paths' ;;
    esac
    "$@"
}
# CPP can be one executable with spaces or an executable with fixed arguments.
# Split only the latter, without globbing or shell evaluation.
run_cpp() (
    if [ -x "$cpp" ]; then
        run_tool "$cpp" "$@"
    else
        set -f
        run_tool $cpp "$@"
    fi
)
if [ "$target" = aarch64 ] || [ "$target" = earmv7hf ]; then
    cpp=$(run_make -C "$src" -V '${CPP}')
    dtc=$(run_make -C "$src" -V '${TOOL_DTC}')
fi
if [ "$target" = aarch64 ]; then
    cd "$src/sys/external/gpl2/dts/dist"
    run_cpp -P -xassembler-with-cpp -I include -I arch/arm/boot/dts/broadcom \
        arch/arm/boot/dts/broadcom/bcm2837-rpi-zero-2-w.dts > "$out/zero-2.dts"
    run_tool "$dtc" -I dts -O dtb -p 1024 -b 0 -@ -o "$stage/bcm2837-rpi-zero-2-w.dtb" \
        "$out/zero-2.dts" 2> "$out/zero-2-dtb.log"
    for board in orangepi-zero4 orangepi-zero3w orangepi-zero3w-diagnostic orangepi-zero4-graphics orangepi-zero4-npu-observe; do
        run_cpp -P -xassembler-with-cpp -I include -I arch/arm64/boot/dts/allwinner \
            "arch/arm64/boot/dts/allwinner/sun60i-a733-$board.dts" > "$out/$board.dts"
        run_tool "$dtc" -I dts -O dtb -o "$stage/sun60i-a733-$board.dtb" \
            "$out/$board.dts" 2> "$out/$board-dtb.log"
    done
    run_cpp -P -xassembler-with-cpp -I include -I arch/arm64/boot/dts/allwinner \
        arch/arm64/boot/dts/allwinner/sun50i-a133-ys-m33.dts > "$out/a133-ys-m33.dts"
    run_tool "$dtc" -I dts -O dtb -o "$stage/sun50i-a133-ys-m33.dtb" \
        "$out/a133-ys-m33.dts" 2> "$out/a133-ys-m33-dtb.log"
elif [ "$target" = earmv7hf ]; then
    cp "$kernel_obj/netbsd.ub" "$stage/netbsd-$config.ub"
    run_cpp -P -xassembler-with-cpp -I "$src/sys/external/gpl2/dts/dist/include" \
        "$src/sys/arch/arm/dts/${lyra_dtb%.dtb}.dts" > "$out/${lyra_dtb%.dtb}.dts"
    run_tool "$dtc" -I dts -O dtb -p 1024 -b 0 -@ \
        -o "$stage/$lyra_dtb" "$out/${lyra_dtb%.dtb}.dts" 2> "$out/lyra-dtb.log"
fi
set -f
for module in $modules; do
    cd "$src/sys/modules/$module"
    run_make obj
    run_make -j"$jobs" EMBER_KERNEL_CONFIG="$config" \
        EMBER_KERNEL_OBJDIR="$kernel_obj" dependall
    module_obj=$(run_make -V .OBJDIR)
    if [ -n "$boot_set" ]; then
        module_obj=$(CDPATH= cd -- "$module_obj" && pwd -P) ||
            fail "cannot identify $module object directory"
        case "$module_obj/" in
        "$out/obj/"*) ;;
        *) fail "$module objects must come from this build";;
        esac
        [ -f "$module_obj/$module.kmod" ] && [ ! -L "$module_obj/$module.kmod" ] ||
            fail "$module must be a regular build output"
    fi
    cp "$module_obj/$module.kmod" "$stage/"
done
# The SDK build plan reads the prepared sources of a kernel from
# ember/shared-sources.json. Stop if this kernel and its modules register
# other sources (REPRO_EXTERNAL_SOURCE_VARS) than that file declares.
# Query with the sources that the build had. The paths have no spaces.
registered=$(cd "$kernel_obj" && run_make -V REPRO_EXTERNAL_SOURCE_VARS $selected)
for module in $modules; do
    registered="$registered $(cd "$src/sys/modules/$module" && run_make -V REPRO_EXTERNAL_SOURCE_VARS \
        EMBER_KERNEL_CONFIG="$config" EMBER_KERNEL_OBJDIR="$kernel_obj" $selected)"
done
printf '%s\n' "$registered" > "$stage/.registered"
