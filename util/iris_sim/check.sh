#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
usage() { printf 'Usage: %s <candidate.elf> [--base <baseline.elf> | --faults <legacy.elf> | --cpu/--order/--recovery left|right]\n' "$0"; }
if [[ $# == 1 && $1 == --help ]]; then
    usage
    exit 0
fi
if [[ $# == 1 ]]; then
    elfs=("$1")
elif [[ $# == 3 && $2 == --base ]]; then
    elfs=("$1" "$3")
elif [[ $# == 3 && $2 == --faults ]]; then
    elfs=("$1" "$2" "$3")
elif [[ $# == 3 && ( $2 == --cpu || $2 == --order || $2 == --recovery ) && ( $3 == left || $3 == right ) ]]; then
    elfs=("$1" "$2" "$3")
else
    usage >&2
    exit 2
fi
paths=("$1")
if [[ $# == 3 && ( $2 == --base || $2 == --faults ) ]]; then paths+=("$3"); fi
for elf in "${paths[@]}"; do
    if [[ ! -f $elf || ! -r $elf ]]; then
        printf 'Cannot read ELF: %s\n' "$elf" >&2
        exit 2
    fi
done
for cmd in avr-nm avr-objcopy; do
    command -v "$cmd" >/dev/null || { printf '%s is required in PATH\n' "$cmd" >&2; exit 2; }
done
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
exe=$("$here/prepare.sh")
exec "$exe" "${exe%/*}" "${elfs[@]}"
