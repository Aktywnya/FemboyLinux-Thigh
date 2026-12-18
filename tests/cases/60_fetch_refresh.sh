new_case fetch_refresh

mkdir -p "$WORK/refreshsrc/FemboyLinux-Recipes-main/R"
cat >"$WORK/refreshsrc/FemboyLinux-Recipes-main/R/refreshme.recipe" <<'EOF'
name = refreshme
version = 4.2
source =
sha256 =
deps =
configs =
build = echo refreshed
EOF
mkdir -p "$REPO/Z"
printf 'name = stale\nversion = 0.1\nbuild = echo stale\n' >"$REPO/Z/stale.recipe"
tar -czf "$TARBALLS/recipes-main.tar.gz" -C "$WORK/refreshsrc" FemboyLinux-Recipes-main

THIGH_ENV=(
    "THIGH_REPO=$REPO"
    "THIGH_TARBALL_DIR=$TARBALLS"
    "TMPDIR=$CASE_TMP"
    "THIGH_REPO_URL=https://mirror.invalid/recipes-main.tar.gz"
)
expect_ok "lazy refresh finds recipe" run_thigh peek refreshme
expect_grep "refresh triggered" "$LAST_ERR" 'refreshing recipes from https://mirror.invalid/recipes-main.tar.gz'
expect_grep "recipe count" "$LAST_ERR" 'refreshed 1 recipe\(s\)'
expect_grep "refreshed recipe shown" "$LAST_OUT" 'name.*:.*refreshme'
assert_file "lettered recipe cached" "$REPO/R/refreshme.recipe"
assert_no_file "stale recipe wiped" "$REPO/Z/stale.recipe"

expect_fail "missing after refresh" run_thigh peek no-such-recipe-xyz
expect_grep "refresh attempted for miss" "$LAST_ERR" 'refreshing recipes'
expect_grep "final not found" "$LAST_ERR" 'recipe not found: no-such-recipe-xyz'

THIGH_ENV+=(THIGH_OFFLINE=1)
expect_fail "offline misses without refresh" run_thigh peek other-missing
expect_grep "offline not found" "$LAST_ERR" 'recipe not found: other-missing'
expect_nogrep "offline skips refresh" "$LAST_ERR" 'refreshing recipes'
reset_env

THIGH_ENV+=(THIGH_OFFLINE= THIGH_REPO_SRC="$RECIPES")
expect_fail "local repo src skips refresh" run_thigh peek other-missing
expect_nogrep "local src skips refresh" "$LAST_ERR" 'refreshing recipes'
reset_env

make_source qsrc 1.0
source_recipe qsrc 1.0 "$SRC_SHA" 'mkdir -p "$DESTDIR/usr/bin"; echo q > "$DESTDIR/usr/bin/qsrc"' '' '' "https://mirror.invalid/qsrc-1.0.tar.gz?sig=abc"
expect_ok "query string stripped for mirror lookup" run_thigh crush qsrc
assert_file "query-string source installed" "$(root_path /usr/bin/qsrc)"

source_recipe fetchfail 1.0 "$SRC_SHA" 'mkdir -p "$DESTDIR/usr/bin"; echo f > "$DESTDIR/usr/bin/fetchfail"' '' '' "http://127.0.0.1:1/nope-not-here.tar.gz"
expect_fail "fetch failure reported" run_thigh crush fetchfail
expect_grep "fetch failed message" "$LAST_ERR" 'fetch failed:'

printf 'not a gzip archive\n' >"$TARBALLS/badrepo.tar.gz"
THIGH_ENV=(THIGH_REPO="$REPO" THIGH_TARBALL_DIR="$TARBALLS" TMPDIR="$CASE_TMP" THIGH_REPO_URL="https://mirror.invalid/badrepo.tar.gz")
expect_fail "bad repo archive rejected" run_thigh peek never-cached
expect_grep "bad repo archive message" "$LAST_ERR" 'repo archive is not gzip'
reset_env
