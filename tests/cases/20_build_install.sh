new_case build_install

simple_recipe simple 1.0 'mkdir -p "$DESTDIR/usr/bin"; echo hi > "$DESTDIR/usr/bin/simple"'
expect_ok "simple install" run_thigh crush simple
expect_grep "install message" "$LAST_ERR" 'installed simple 1\.0'
assert_file "installed file" "$(root_path /usr/bin/simple)"
assert_file "cached package tar" "$(root_path /var/cache/thigh/pkg/simple-1.0.tar)"
assert_no_file "state cleared after success" "$(state_path)"

DB="$(root_path /var/lib/thigh/installed/simple)"
assert_eq "db version" "$(cat "$DB/version")" "1.0"
assert_file "db manifest" "$DB/manifest"
assert_file "db files" "$DB/files"
assert_no_file "no manifest tmp left" "$DB/manifest.tmp"
expect_grep "manifest has dirs" '^d /usr$' "$DB/manifest"
expect_grep "manifest has file hash" '^[0-9a-f]{64}  /usr/bin/simple$' "$DB/manifest"
expect_grep "files index" '^/usr/bin/simple$' "$DB/files"

simple_recipe layered 1.0 'mkdir -p "$DESTDIR/usr/share/layered/deep"; echo x > "$DESTDIR/usr/share/layered/deep/file"'
expect_ok "install layered package" run_thigh crush layered
assert_file "layered file installed" "$(root_path /usr/share/layered/deep/file)"
expect_ok "strip layered package" run_thigh strip layered
assert_no_file "layered file removed" "$(root_path /usr/share/layered/deep/file)"
assert_no_dir "empty dirs removed" "$(root_path /usr/share/layered/deep)"

simple_recipe linked 1.0 'mkdir -p "$DESTDIR/usr/bin"; echo hi > "$DESTDIR/usr/bin/linked-bin"; ln -s usr/bin/linked-bin "$DESTDIR/linked"'
expect_ok "install package with symlink" run_thigh crush linked
expect_grep "manifest records symlink" '^@ /linked -> usr/bin/linked-bin$' "$(root_path /var/lib/thigh/installed/linked/manifest)"
expect_ok "pat symlink package" run_thigh pat linked
ln -sfn wrong-target "$(root_path /linked)"
expect_fail "pat detects broken symlink" run_thigh pat linked
expect_grep "broken link report" "$LAST_ERR" 'broken link /linked'

simple_recipe cfg 1.0 'mkdir -p "$DESTDIR/usr/bin"; echo cfg > "$DESTDIR/usr/bin/cfg"' '' '/etc/cfg.conf'
expect_ok "install package with config declaration" run_thigh crush cfg
mkdir -p "$(root_path /etc)"
printf 'configured\n' >"$(root_path /etc/cfg.conf)"
expect_ok "strip keeps declared config by default" run_thigh strip cfg
assert_file "config survived plain strip" "$(root_path /etc/cfg.conf)"
expect_ok "reinstall package for purge test" run_thigh crush cfg
printf 'configured\n' >"$(root_path /etc/cfg.conf)"
expect_ok "purge via --all" run_thigh --all strip cfg
assert_no_file "config purged" "$(root_path /etc/cfg.conf)"

simple_recipe broken 1.0 'echo boom >&2; exit 7'
expect_fail "build failure fails crush" run_thigh crush broken
expect_grep "build failure message" "$LAST_ERR" 'build failed for broken \(exit 7\)'
assert_no_dir "no db entry after failed build" "$(root_path /var/lib/thigh/installed/broken)"
assert_no_file "no state after failed build" "$(state_path)"
assert_no_file "build tmp cleaned" "$(find "$CASE_TMP" -maxdepth 1 -name 'thigh-build-*' -print -quit)"

make_source gzsrc 1.0
source_recipe gzsrc 1.0 "$SRC_SHA" 'mkdir -p "$DESTDIR/usr/share"; cp "$SRC/gzsrc.txt" "$DESTDIR/usr/share/gzsrc.txt"'
expect_ok "gzip source install" run_thigh crush gzsrc
expect_grep "checksum ok" "$LAST_ERR" 'checksum OK'
assert_file "gz source output" "$(root_path /usr/share/gzsrc.txt)"
expect_grep "gz source content" '^gzsrc 1\.0$' "$(root_path /usr/share/gzsrc.txt)"
expect_ok "cached source reuse" run_thigh crush gzsrc
expect_grep "cache reuse message" "$LAST_ERR" 'using cached source'

make_xz_source xzsrc 1.0
source_recipe xzsrc 1.0 "$SRC_SHA" 'mkdir -p "$DESTDIR/usr/share"; cp "$SRC/xzsrc.txt" "$DESTDIR/usr/share/xzsrc.txt"' '' '' "https://mirror.invalid/xzsrc-1.0.tar.xz"
expect_ok "xz source install" run_thigh crush xzsrc
expect_grep "xz content" '^xzsrc 1\.0 xz$' "$(root_path /usr/share/xzsrc.txt)"

make_source badsha 1.0
ZEROS=$(printf '0%.0s' {1..64})
source_recipe badsha 1.0 "$ZEROS" 'mkdir -p "$DESTDIR/usr/bin"; echo x > "$DESTDIR/usr/bin/badsha"'
expect_fail "wrong sha256 fails" run_thigh crush badsha
expect_grep "sha mismatch message" "$LAST_ERR" 'sha256 mismatch for badsha'
assert_no_dir "no db entry after sha mismatch" "$(root_path /var/lib/thigh/installed/badsha)"

make_source refetch 1.0
source_recipe refetch 1.0 "$SRC_SHA" 'mkdir -p "$DESTDIR/usr/bin"; echo refetch > "$DESTDIR/usr/bin/refetch"'
expect_ok "first refetch install" run_thigh crush refetch
printf 'CORRUPT' >"$(root_path /var/cache/thigh/src/refetch-1.0.tar.gz)"
expect_ok "corrupt cache re-fetch" run_thigh crush refetch
expect_grep "corrupt cache warning" "$LAST_ERR" 'cached source checksum mismatch for refetch, re-fetching'
expect_grep "refetched checksum ok" "$LAST_ERR" 'checksum OK'

mkdir -p "$WORK/emptymirror"
make_raw_source cacert
source_recipe cacert 1.0 "$RAW_SHA" 'mkdir -p "$DESTDIR/etc/ssl"; cp "$SRC/cacert.pem" "$DESTDIR/etc/ssl/cacert.pem"' '' '' "file://$RAW_PATH"
THIGH_ENV+=("THIGH_TARBALL_DIR=$WORK/emptymirror")
expect_ok "raw file:// source install" run_thigh crush cacert
expect_grep "raw source content" 'raw certificate bytes for cacert' "$(root_path /etc/ssl/cacert.pem)"
reset_env

simple_recipe nested 1.0 'mkdir -p "$DESTDIR$DESTDIR/usr/bin"; echo nested > "$DESTDIR$DESTDIR/usr/bin/nested"'
expect_ok "doubled DESTDIR install" run_thigh crush nested
assert_file "nested DESTDIR normalized" "$(root_path /usr/bin/nested)"
assert_no_dir "nested DESTDIR junk removed" "$(root_path /tmp)"

recipe_file meta >/dev/null <<'EOF'
name = meta
version = 1.0
source =
sha256 =
deps =
configs =
build =
EOF
expect_ok "meta package install" run_thigh crush meta
expect_grep "meta package warning" "$LAST_ERR" 'no build command \(meta package\)'
assert_dir "meta package db entry" "$(root_path /var/lib/thigh/installed/meta)"

DIRECT=$(recipe_file direct <<'EOF'
name = direct
version = 1.0
source =
sha256 =
deps =
configs =
build = mkdir -p "$DESTDIR/usr/bin" && echo direct > "$DESTDIR/usr/bin/direct"
EOF
)
expect_ok "direct recipe path install" run_thigh crush "$DIRECT"
assert_file "direct recipe output" "$(root_path /usr/bin/direct)"

simple_recipe envdump 1.0 'mkdir -p "$DESTDIR/etc"; printf "CFLAGS=%s\nJOBS=%s\nMAKEFLAGS=%s\n" "$CFLAGS" "$JOBS" "$MAKEFLAGS" > "$DESTDIR/etc/envdump"'
expect_ok "no-monster build" run_thigh --no-monster crush envdump
expect_grep "no-monster CFLAGS" '^CFLAGS=-O2 -pipe -std=gnu17$' "$(root_path /etc/envdump)"
expect_grep "JOBS exported" '^JOBS=[0-9]+$' "$(root_path /etc/envdump)"
expect_grep "MAKEFLAGS empty" '^MAKEFLAGS=$' "$(root_path /etc/envdump)"
