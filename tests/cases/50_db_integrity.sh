new_case db_integrity

simple_recipe dbcheck 1.0 'mkdir -p "$DESTDIR/usr/bin" "$DESTDIR/usr/share/dbcheck"; echo bin > "$DESTDIR/usr/bin/dbcheck"; echo data > "$DESTDIR/usr/share/dbcheck/data"; ln -s usr/bin/dbcheck "$DESTDIR/dbcheck-link"'
expect_ok "install dbcheck" run_thigh crush dbcheck
DB="$(root_path /var/lib/thigh/installed/dbcheck)"

expect_grep "manifest keeps all dirs" '^d /usr/share/dbcheck$' "$DB/manifest"
expect_grep "manifest keeps file hashes" '^[0-9a-f]{64}  /usr/share/dbcheck/data$' "$DB/manifest"
expect_grep "manifest keeps symlink" '^@ /dbcheck-link -> usr/bin/dbcheck$' "$DB/manifest"
expect_grep "files index has bin" '^/usr/bin/dbcheck$' "$DB/files"
expect_grep "files index has data" '^/usr/share/dbcheck/data$' "$DB/files"
for f in version deps configs manifest files buildtime pinned; do
    assert_file "db field $f exists" "$DB/$f"
done
assert_no_file "no version tmp" "$DB/version.tmp"
assert_no_file "no deps tmp" "$DB/deps.tmp"
assert_no_file "no manifest tmp" "$DB/manifest.tmp"
assert_no_file "no files tmp" "$DB/files.tmp"
expect_grep "buildtime is numeric" '^[0-9]+$' "$DB/buildtime"

expect_ok "pat all packages" run_thigh pat
expect_grep "pat summary" "$LAST_ERR" 'checked [0-9]+ package\(s\), 0 problem\(s\)'

expect_ok "set pin" run_thigh collar dbcheck 1.5
assert_eq "pin field set" "$(cat "$DB/pinned")" "1.5"
expect_ok "flex shows pin" run_thigh flex
expect_grep "flex pinned column" 'dbcheck.*1\.0.*1\.5' "$LAST_OUT"
expect_ok "remove pin" run_thigh uncollar dbcheck
assert_eq "pin field cleared" "$(cat "$DB/pinned")" ""

simple_recipe pinupgrade 1.0 'mkdir -p "$DESTDIR/usr/bin"; echo v1 > "$DESTDIR/usr/bin/pinupgrade"'
expect_ok "install pinupgrade v1" run_thigh crush pinupgrade
expect_ok "pin pinupgrade" run_thigh collar pinupgrade 1.0
PU="$(root_path /var/lib/thigh/installed/pinupgrade)"
simple_recipe pinupgrade 2.0 'mkdir -p "$DESTDIR/usr/bin"; echo v2 > "$DESTDIR/usr/bin/pinupgrade"'
expect_ok "upgrade pinupgrade" run_thigh crush pinupgrade
assert_eq "upgrade version recorded" "$(cat "$PU/version")" "2.0"
assert_eq "pin preserved across upgrade" "$(cat "$PU/pinned")" "1.0"

printf 'CORRUPT' >"$(root_path /usr/bin/dbcheck)"
expect_fail "pat detects corruption" run_thigh pat dbcheck
expect_grep "checksum mismatch report" "$LAST_ERR" 'checksum mismatch: /usr/bin/dbcheck'
expect_fail "pat all detects corruption" run_thigh pat
expect_grep "pat all problem count" "$LAST_ERR" 'problem\(s\)'
