# Shared helpers for the thigh test suite. Sourced by tests/run.sh.
# No `set -e` on purpose: a failing assertion must not abort the whole suite.

PASS=0
FAIL=0
CURRENT="(none)"
WORK=${WORK:-$(mktemp -d /tmp/thigh-tests-XXXXXX)}
BIN=${BIN:-"$(cd "$(dirname "$0")/.." && pwd)/thigh"}
LAST_OUT="$WORK/.out"
LAST_ERR="$WORK/.err"
RC=0

mkdir -p "$WORK"

ok() { PASS=$((PASS + 1)); printf 'ok - %s\n' "$1"; }
bad() { FAIL=$((FAIL + 1)); printf 'FAIL - %s\n' "$1" >&2; }
skip() { printf 'skip - %s\n' "$1"; }

new_case() {
    CURRENT="$1"
    local slug
    slug=$(printf '%s' "$1" | tr -c 'A-Za-z0-9' '_')
    ROOT="$WORK/$slug/root"
    REPO="$WORK/$slug/repo"
    RECIPES="$WORK/$slug/recipes"
    TARBALLS="$WORK/tarballs"
    CASE_TMP="$WORK/$slug/tmp"
    mkdir -p "$ROOT" "$REPO" "$RECIPES" "$TARBALLS" "$CASE_TMP"
    reset_env
}

reset_env() {
    THIGH_ENV=(
        "THIGH_REPO=$REPO"
        "THIGH_RECIPE_SRC=$RECIPES"
        "THIGH_OFFLINE=1"
        "THIGH_TARBALL_DIR=$TARBALLS"
        "TMPDIR=$CASE_TMP"
    )
}

run_thigh() {
    env "${THIGH_ENV[@]}" "$BIN" --root "$ROOT" "$@"
}

run_raw() {
    env "${THIGH_ENV[@]}" "$BIN" "$@"
}

run_capture() {
    "$@" >"$LAST_OUT" 2>"$LAST_ERR"
    RC=$?
}

expect_exit() {
    local name=$1 want=$2
    shift 2
    run_capture "$@"
    if [ "$RC" -eq "$want" ]; then
        ok "$name (exit $want)"
    else
        bad "$name (wanted exit $want, got $RC)"
        printf -- '--- stdout ---\n' >&2; tail -30 "$LAST_OUT" >&2 || true
        printf -- '--- stderr ---\n' >&2; tail -30 "$LAST_ERR" >&2 || true
    fi
}

expect_ok() { expect_exit "$1" 0 "${@:2}"; }
expect_fail() { expect_exit "$1" 1 "${@:2}"; }

# Accept both `expect_grep NAME PATTERN [FILE]` and `expect_grep NAME FILE PATTERN`.
# The older FILE-first form is kept because some case files use it.
_resolve_grep_args() {
    local a=${1:-} b=${2:-}
    if [ -f "$a" ]; then
        GREP_FILE=$a
        GREP_PAT=$b
    else
        GREP_PAT=$a
        GREP_FILE=${2:-$LAST_ERR}
    fi
    [ -n "$GREP_FILE" ] || GREP_FILE="$LAST_ERR"
}

expect_grep() {
    local name=$1
    _resolve_grep_args "${@:2}"
    if grep -qE -- "$GREP_PAT" "$GREP_FILE"; then
        ok "$name"
    else
        bad "$name (missing /$GREP_PAT/)"
        tail -40 "$GREP_FILE" >&2 || true
    fi
}

expect_nogrep() {
    local name=$1
    _resolve_grep_args "${@:2}"
    if grep -qE -- "$GREP_PAT" "$GREP_FILE"; then
        bad "$name (unexpected /$GREP_PAT/)"
        tail -40 "$GREP_FILE" >&2 || true
    else
        ok "$name"
    fi
}

assert_eq() {
    local name=$1 got=$2 want=$3
    if [ "$got" = "$want" ]; then ok "$name"; else bad "$name (got '$got', want '$want')"; fi
}

assert_file() {
    local name=$1 path=$2
    if [ -f "$path" ]; then ok "$name"; else bad "$name (missing file $path)"; fi
}

assert_no_file() {
    local name=$1 path=$2
    if [ ! -e "$path" ]; then ok "$name"; else bad "$name (unexpected file $path)"; fi
}

assert_dir() {
    local name=$1 path=$2
    if [ -d "$path" ]; then ok "$name"; else bad "$name (missing dir $path)"; fi
}

assert_no_dir() {
    local name=$1 path=$2
    if [ ! -d "$path" ]; then ok "$name"; else bad "$name (unexpected dir $path)"; fi
}

root_path() { printf '%s%s' "$ROOT" "$1"; }

recipe_file() {
    local name=$1 letter
    letter=$(printf '%s' "${name:0:1}" | tr '[:lower:]' '[:upper:]')
    if [[ ! "$letter" =~ [A-Z0-9] ]]; then letter='_'; fi
    mkdir -p "$RECIPES/$letter"
    local p="$RECIPES/$letter/$name.recipe"
    cat >"$p"
    printf '%s' "$p"
}

simple_recipe() {
    local name=$1 ver=$2 build=$3 deps=${4:-} configs=${5:-}
    recipe_file "$name" >/dev/null <<EOF
name = $name
version = $ver
source =
sha256 =
deps = $deps
configs = $configs
build = $build
EOF
}

source_recipe() {
    local name=$1 ver=$2 sha=$3 build=$4 deps=${5:-} configs=${6:-} src=${7:-}
    if [ -z "$src" ]; then src="https://mirror.invalid/$name-$ver.tar.gz"; fi
    recipe_file "$name" >/dev/null <<EOF
name = $name
version = $ver
source = $src
sha256 = $sha
deps = $deps
configs = $configs
build = $build
EOF
}

make_source() {
    local name=$1 ver=$2
    local top="$name-$ver"
    mkdir -p "$WORK/srcroot"
    rm -rf "$WORK/srcroot/$top"
    mkdir -p "$WORK/srcroot/$top"
    printf '#!/bin/sh\nexit 0\n' >"$WORK/srcroot/$top/configure"
    printf '%s %s\n' "$name" "$ver" >"$WORK/srcroot/$top/$name.txt"
    tar -czf "$TARBALLS/$name-$ver.tar.gz" -C "$WORK/srcroot" "$top"
    SRC_SHA=$(sha256sum "$TARBALLS/$name-$ver.tar.gz" | cut -d' ' -f1)
    SRC_PATH="$TARBALLS/$name-$ver.tar.gz"
}

make_xz_source() {
    local name=$1 ver=$2
    local top="$name-$ver"
    mkdir -p "$WORK/srcroot"
    rm -rf "$WORK/srcroot/$top"
    mkdir -p "$WORK/srcroot/$top"
    printf '#!/bin/sh\nexit 0\n' >"$WORK/srcroot/$top/configure"
    printf '%s %s xz\n' "$name" "$ver" >"$WORK/srcroot/$top/$name.txt"
    tar -cJf "$TARBALLS/$name-$ver.tar.xz" -C "$WORK/srcroot" "$top"
    SRC_SHA=$(sha256sum "$TARBALLS/$name-$ver.tar.xz" | cut -d' ' -f1)
    SRC_PATH="$TARBALLS/$name-$ver.tar.xz"
}

make_raw_source() {
    local name=$1
    printf 'raw certificate bytes for %s\n' "$name" >"$TARBALLS/$name.pem"
    RAW_SHA=$(sha256sum "$TARBALLS/$name.pem" | cut -d' ' -f1)
    RAW_PATH="$TARBALLS/$name.pem"
}

write_state() {
    local op=$1 name=$2 ver=$3 stage=$4 pkg=${5:-}
    mkdir -p "$(root_path /var/lib/thigh)"
    cat >"$(root_path /var/lib/thigh/state)" <<EOF
op=$op
name=$name
version=$ver
stage=$stage
pkg=$pkg
EOF
}

state_path() { root_path /var/lib/thigh/state; }
