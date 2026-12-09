#!/usr/bin/env bash
set -euo pipefail

BIN=${BIN:-"$(cd "$(dirname "$0")" && pwd)/thigh"}
PASS=0
FAIL=0

ok() { PASS=$((PASS+1)); echo "ok - $1"; }
bad() { FAIL=$((FAIL+1)); echo "FAIL - $1" >&2; }

expect_exit() {
  local name=$1 want=$2; shift 2
  set +e
  "$@" >/tmp/thigh-test.out 2>/tmp/thigh-test.err
  local rc=$?
  set -e
  if [ "$rc" -eq "$want" ]; then ok "$name (exit $want)"; else bad "$name (wanted exit $want, got $rc)"; echo "--- out ---"; tail -20 /tmp/thigh-test.out || true; echo "--- err ---"; tail -20 /tmp/thigh-test.err || true; fi
}

expect_grep() {
  local name=$1 file=$2 pat=$3
  if grep -qE "$pat" "$file"; then ok "$name"; else bad "$name (missing /$pat/)"; echo "--- $file ---"; tail -40 "$file" || true; fi
}

expect_nogrep() {
  local name=$1 file=$2 pat=$3
  if grep -qE "$pat" "$file"; then bad "$name (unexpected /$pat/)"; echo "--- $file ---"; tail -40 "$file" || true; else ok "$name"; fi
}

# 1. basic
expect_exit "version" 0 "$BIN" --version
expect_grep "version text" /tmp/thigh-test.out "thigh"
expect_exit "help" 0 "$BIN" --help

# 2. offline miss: must NOT attempt network refresh
TMPROOT=$(mktemp -d /tmp/thigh-t-XXXXXX)
set +e
THIGH_REPO="$TMPROOT/repo" THIGH_OFFLINE=1 THIGH_RECIPE_SRC= "$BIN" --root "$TMPROOT" peek nosuch >/tmp/thigh-test.out 2>/tmp/thigh-test.err
rc=$?
set -e
if [ "$rc" -ne 0 ]; then ok "offline miss exits nonzero"; else bad "offline miss should fail"; fi
expect_grep "offline miss reports not found" /tmp/thigh-test.err "recipe not found"
expect_nogrep "offline miss skips refresh" /tmp/thigh-test.err "refreshing recipes"

# 3. local repo src (no network) works via recipe_find
TMPROOT=$(mktemp -d /tmp/thigh-t-XXXXXX)
FAKEREPO="$TMPROOT/fakerepo/F"
mkdir -p "$FAKEREPO"
cat > "$FAKEREPO/fakepkg.recipe" <<'R'
name = fakepkg
version = 1.0
source = 
sha256 = 
deps = 
configs = 
build = echo hi
R
set +e
THIGH_REPO="$TMPROOT/repo-empty" THIGH_RECIPE_SRC="$TMPROOT/fakerepo" THIGH_OFFLINE=1 "$BIN" --root "$TMPROOT" peek fakepkg >/tmp/thigh-test.out 2>/tmp/thigh-test.err
rc=$?
set -e
if [ "$rc" -eq 0 ]; then ok "local THIGH_RECIPE_SRC peek works"; else bad "local THIGH_RECIPE_SRC peek failed (rc=$rc)"; tail -20 /tmp/thigh-test.err; fi
expect_grep "local peek shows name" /tmp/thigh-test.out "name.*:.*fakepkg"
expect_nogrep "local peek no network refresh" /tmp/thigh-test.err "refreshing recipes"

# 4. lazy refresh on miss (network): peek should auto-refresh repo then succeed
TMPROOT=$(mktemp -d /tmp/thigh-t-XXXXXX)
set +e
THIGH_REPO="$TMPROOT/repo" THIGH_RECIPE_SRC= THIGH_OFFLINE= "$BIN" --root "$TMPROOT" peek thigh >/tmp/thigh-test.out 2>/tmp/thigh-test.err
rc=$?
set -e
if [ "$rc" -eq 0 ]; then ok "network lazy refresh peek succeeds"; else bad "network lazy refresh peek failed (rc=$rc)"; tail -30 /tmp/thigh-test.err; fi
expect_grep "refresh triggered" /tmp/thigh-test.err "refreshing recipes"
expect_grep "recipes synced" /tmp/thigh-test.err "refreshed .* recipe"
expect_grep "peek shows thigh recipe" /tmp/thigh-test.out "name.*:.*thigh"
test -f "$TMPROOT/repo/T/thigh.recipe" && ok "recipe cached in repo" || bad "recipe not cached in repo"

# 5. lazy refresh then still-not-found (network): should refresh once then fail cleanly
TMPROOT=$(mktemp -d /tmp/thigh-t-XXXXXX)
set +e
THIGH_REPO="$TMPROOT/repo" THIGH_RECIPE_SRC= THIGH_OFFLINE= "$BIN" --root "$TMPROOT" peek definitely-not-a-real-pkg-xyz >/tmp/thigh-test.out 2>/tmp/thigh-test.err
rc=$?
set -e
if [ "$rc" -ne 0 ]; then ok "missing-after-refresh exits nonzero"; else bad "missing-after-refresh should fail"; fi
expect_grep "refresh attempted" /tmp/thigh-test.err "refreshing recipes"
expect_grep "final not found" /tmp/thigh-test.err "recipe not found"

# 6. crush path also lazy-refreshes then fails cleanly for unknown pkg
TMPROOT=$(mktemp -d /tmp/thigh-t-XXXXXX)
set +e
THIGH_REPO="$TMPROOT/repo" THIGH_RECIPE_SRC= THIGH_OFFLINE= "$BIN" --root "$TMPROOT" crush definitely-not-a-real-pkg-xyz >/tmp/thigh-test.out 2>/tmp/thigh-test.err
rc=$?
set -e
if [ "$rc" -ne 0 ]; then ok "crush missing-after-refresh exits nonzero"; else bad "crush missing-after-refresh should fail"; fi
expect_grep "crush refresh attempted" /tmp/thigh-test.err "refreshing recipes"
expect_grep "crush final not found" /tmp/thigh-test.err "recipe not found"

echo ""
echo "RESULT: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
