#!/usr/bin/env bash
set -uo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=common.sh
source "$HERE/common.sh"

printf 'thigh test suite: %s\n' "$BIN"
printf 'workdir: %s\n' "$WORK"

shopt -s nullglob
for case_file in "$HERE"/cases/*.sh; do
    printf '\n== %s ==\n' "$(basename "$case_file")"
    # shellcheck disable=SC1090
    source "$case_file"
done

printf '\nRESULT: %d passed, %d failed\n' "$PASS" "$FAIL"
[ "$FAIL" -eq 0 ]
