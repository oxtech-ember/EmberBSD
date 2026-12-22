#!/bin/sh
# Origin: EmberBSD (AI-assisted). Run inside the SDK native OS environment.
# The caller holds the output lock and publishes only after its checks pass.
set -eu
src=$1 out=$2 stage=$3 target=$4 config=$5 kernel_obj=$6 make=$7 jobs=$8
shift 8
modules=$1 lyra_dtb=$2 boot_set=$3 llvm_source=$4 selected=$5 check_modules=$6
debug_config=${7:-} debug_obj=${8:-}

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
newline='
'
if [ "$target" = aarch64 ] || [ "$target" = earmv7hf ]; then
    tool_values=$(run_make -C "$src" -V '${CPP}' -V '${TOOL_DTC}')
    case $tool_values in *"$newline"*) ;; *) fail "missing CPP or TOOL_DTC";; esac
    cpp=${tool_values%%"$newline"*}
    dtc=${tool_values#*"$newline"}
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
# Check the kernel and module source registrations against shared-sources.json.
# Use the same prepared sources as the build. Their paths have no spaces.
registered=$(cd "$kernel_obj" && run_make -V REPRO_EXTERNAL_SOURCE_VARS $selected)
for module in $modules; do
    cd "$src/sys/modules/$module"
    run_make obj
    run_make -j"$jobs" EMBER_KERNEL_CONFIG="$config" \
        EMBER_KERNEL_OBJDIR="$kernel_obj" dependall
    module_values=$(run_make -V REPRO_EXTERNAL_SOURCE_VARS -V .OBJDIR \
        EMBER_KERNEL_CONFIG="$config" EMBER_KERNEL_OBJDIR="$kernel_obj" $selected)
    # Ask for the directory last so the shell retains an empty first line.
    case $module_values in *"$newline"*) ;; *) fail "missing $module object directory";; esac
    registered="$registered ${module_values%%"$newline"*}"
    module_obj=${module_values#*"$newline"}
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
# The debug kernel loads only modules built with its options. Their objects
# stay apart from the modules of the main kernel.
if [ -n "$debug_config" ]; then
    mkdir -p "$stage/netbsd.debug/modules"
    cp "$debug_obj/netbsd" "$stage/netbsd.debug/kernel"
fi
for module in ${debug_config:+$modules}; do
    cd "$src/sys/modules/$module"
    debug_objdir="MAKEOBJDIR=\${.CURDIR:C,^$src,$out/obj/module-debug,}"
    run_make "$debug_objdir" obj
    run_make "$debug_objdir" -j"$jobs" EMBER_KERNEL_CONFIG="$debug_config" \
        EMBER_KERNEL_OBJDIR="$debug_obj" dependall
    module_values=$(run_make "$debug_objdir" -V REPRO_EXTERNAL_SOURCE_VARS -V .OBJDIR \
        EMBER_KERNEL_CONFIG="$debug_config" EMBER_KERNEL_OBJDIR="$debug_obj" $selected)
    case $module_values in *"$newline"*) ;; *) fail "missing $module debug object directory";; esac
    registered="$registered ${module_values%%"$newline"*}"
    module_obj=$(CDPATH= cd -- "${module_values#*"$newline"}" && pwd -P) ||
        fail "cannot identify $module debug object directory"
    case "$module_obj/" in
    "$out/obj/module-debug/"*) ;;
    *) fail "$module debug objects must come from this build";;
    esac
    [ -f "$module_obj/$module.kmod" ] && [ ! -L "$module_obj/$module.kmod" ] ||
        fail "$module debug module must be a regular build output"
    cp "$module_obj/$module.kmod" "$stage/netbsd.debug/modules/"
done
# A compile check only: the objects stay apart and nothing is published.
for module in $check_modules; do
    cd "$src/sys/modules/$module"
    check_obj="MAKEOBJDIR=\${.CURDIR:C,^$src,$out/obj/module-check,}"
    run_make "$check_obj" obj
    run_make "$check_obj" -j"$jobs" EMBER_KERNEL_CONFIG="$config" \
        EMBER_KERNEL_OBJDIR="$kernel_obj" dependall
done
printf '%s\n' "$registered" > "$stage/.registered"
