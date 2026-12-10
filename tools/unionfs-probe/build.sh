#!/bin/bash
# Builds build/unionfs-probe.elf and build/unionfs-probe.bin, the standalone one-shot
# unionfs probe for issue #44. The artifact is deliberately not part of the daemon
# build or release payload.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
cd "$ROOT"

export PS4_PAYLOAD_SDK="${PS4_PAYLOAD_SDK:-$ROOT/build/sdk-local}"
if [ -z "${LLVM_CONFIG:-}" ] && [ -x /opt/homebrew/opt/llvm@17/bin/llvm-config ]; then
    export LLVM_CONFIG=/opt/homebrew/opt/llvm@17/bin/llvm-config
fi
B="$PS4_PAYLOAD_SDK/bin"

GIT_BUILD=$(git rev-parse --short=12 HEAD 2>/dev/null || echo unknown)
if [ -n "$(git status --porcelain 2>/dev/null)" ]; then
    GIT_BUILD="$GIT_BUILD+dirty"
fi

mkdir -p build
CFLAGS=(
    -O2 -Wall -Wextra -Werror -std=c11
    -I"$ROOT/src"
    "-DPROBE_BUILD=\"$GIT_BUILD\""
)

"$B/orbis-clang" "${CFLAGS[@]}" \
    -o build/unionfs-probe.elf \
    tools/unionfs-probe/unionfs-probe.c src/mem.c \
    -lkernel_sys

"$B/orbis-clang" -c -Os -fPIC -ffreestanding -fno-builtin -fno-jump-tables -fno-stack-protector \
    -fno-asynchronous-unwind-tables -mstackrealign -Wall -Wextra -Werror \
    -o build/binboot.o tools/binboot/binboot.c
"$B/orbis-ld" --static -T tools/binboot/binboot.ld -o build/binboot.elf build/binboot.o
"$B/llvm-objcopy" -O binary --only-section=.text build/binboot.elf build/binboot.bin
cat build/binboot.bin build/unionfs-probe.elf > build/unionfs-probe.bin

ls -la build/unionfs-probe.elf build/unionfs-probe.bin
shasum -a 256 build/unionfs-probe.elf build/unionfs-probe.bin
