#!/bin/bash
# Only the two R17 host fixtures need the Windows allocator's low address
# hint. All other invocations go to the same LLVM 21 driver unchanged.
set -eu
for source in "$@"; do
    case "$source" in
        */addr_single_z9_c532.c|*/addr_single_z63_c201.c)
            printf '%s\n' "${source##*/}" >> "$WIN_TARGETS"
            exec /usr/lib/llvm-21/bin/clang --target=x86_64-pc-windows-msvc -fuse-ld=lld \
                -isystem "$VC_DIR/include" -isystem "$KIT_DIR/Include/$KIT_VERSION/ucrt" \
                -isystem "$KIT_DIR/Include/$KIT_VERSION/shared" -isystem "$KIT_DIR/Include/$KIT_VERSION/um" \
                -Xlinker "/libpath:$VC_DIR/lib/x64" -Xlinker "/libpath:$KIT_DIR/Lib/$KIT_VERSION/ucrt/x64" \
                -Xlinker "/libpath:$KIT_DIR/Lib/$KIT_VERSION/um/x64" "$@"
            ;;
    esac
done
exec /usr/lib/llvm-21/bin/clang "$@"
