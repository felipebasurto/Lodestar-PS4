#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Run from the repository root with test/web's npm dependencies installed.
# Optional argument: a local Lodestar panel package. Otherwise use test/pkgmake.h.
set -euo pipefail
cd "$(dirname "$0")/.."
base=${BASE:-df7147374406ebb3b11260e1dd7ff45d8b45a799}
work=$(mktemp -d "${TMPDIR:-/tmp}/lodestar-bench.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
pkg="$work/fixture.pkg"
if [ "$#" -gt 0 ]; then
    pkg=$(realpath "$1")
fi
git archive "$base" src web | tar -xf - -C "$work"
for version in before after; do
    flags=(-O2 -Wall -Wextra)
    src="$PWD"
    label="working tree"
    if [ "$version" = before ]; then
        flags+=(-DDISK_CHECK)
        label="$base"
        src="$work"
    fi
    echo "== $version ($label)"
    "${CC:-cc}" "${flags[@]}" -I"$src/src" -Itest -o "$work/check" \
        test/bench_check.c "$src"/src/{check,crypto,pkg,durable,lang,catalog,la_alloc}.c
    if [ "$version" = before ] && [ "$#" = 0 ]; then
        (cd "$work" && ./check)
    fi
    PANEL_DIR="$src/web" node test/web/transfer.test.js --bench "$pkg" | tee "$work/$version.jsonl"
    prefix=$(node -e 'console.log(JSON.parse(require("fs").readFileSync(process.argv[1],"utf8").split("\n")[0]).prefix)' "$work/$version.jsonl")
    (cd "$work" && ./check "$pkg" "$prefix") | tee "$work/$version.log"
    grep '^decision=' "$work/$version.log" > "$work/$version.digest"
done
cmp "$work/before.digest" "$work/after.digest"
