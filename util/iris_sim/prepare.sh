#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
build=${IRIS_SIM_BUILD_DIR:-"$here/.build"}
mkdir -p -- "$build"
build=$(cd -- "$build" && pwd)
revision=13d4ed32433ad7a37bb757b7e0f7dbb5373396c0
source=$build/simavr-$revision
cc=${CC:-cc}

if [[ ! -d $source/.git ]]; then
    download=$(mktemp -d "$build/.simavr.XXXXXX")
    trap 'rm -rf -- "$download"' EXIT
    git -C "$download" init -q
    git -C "$download" fetch -q --depth=1 https://github.com/buserror/simavr.git "$revision"
    git -C "$download" switch -q --detach FETCH_HEAD
    # Publish only a complete checkout, allowing concurrent preparations.
    python3 - "$download" "$source" <<'EOF'
import os
import sys

try:
    os.rename(*sys.argv[1:])
except OSError:
    if not os.path.isdir(os.path.join(sys.argv[2], ".git")):
        raise
EOF
    rm -rf -- "$download"
    trap - EXIT
fi
if [[ $(git -C "$source" rev-parse HEAD) != "$revision" || -n $(git -C "$source" status --porcelain --untracked-files=all) ]]; then
    printf 'Unexpected simavr revision or local changes in %s\n' "$source" >&2
    exit 1
fi

exe=$build/iris-sim-$revision
if [[ -x $exe && $exe -nt $here/regression.c && $exe -nt $here/link_faults.inc && $exe -nt $here/key_order.inc && $exe -nt $here/prepare.sh && $exe -nt $source/.git/HEAD ]]; then
    printf '%s\n' "$exe"
    exit 0
fi
obj=$(mktemp -d "$build/.compile.XXXXXX")
trap 'rm -rf -- "$obj"' EXIT
src=$source/simavr

# Only build the ATmega32U4 core. ELF loading uses AVR Binutils, not libelf.
printf '#define CONFIG_SIMAVR_VERSION "%s"\n' "$revision" > "$obj/sim_core_config.h"
cat > "$obj/sim_core_decl.h" <<'EOF'
#include "sim_core_config.h"
extern avr_kind_t mega32u4;
extern avr_kind_t *avr_kind[];
#ifdef AVR_KIND_DECL
avr_kind_t *avr_kind[] = { &mega32u4, NULL };
#endif
EOF
includes=(-I"$obj" -I"$src/sim" -I"$src/cores" -I"$src")
objects=()
for file in "$src"/sim/{sim_*,avr_*}.c "$src"/cores/{sim_mega32u4,sim_megaxu4}.c; do
    name=${file##*/}
    out=$obj/${name%.c}.o
    flags=(-std=gnu11 -O2)
    if [[ $file == "$src"/cores/* ]]; then flags+=(-DAVR_CORE=1); fi
    "$cc" "${flags[@]}" "${includes[@]}" -c "$file" -o "$out"
    objects+=("$out")
done
"$cc" -std=gnu11 -O2 -Wall -Wextra -Werror "${includes[@]}" \
    "$here/regression.c" "${objects[@]}" -lm -o "$obj/iris-sim"
mv -f -- "$obj/iris-sim" "$exe"
printf '%s\n' "$exe"
