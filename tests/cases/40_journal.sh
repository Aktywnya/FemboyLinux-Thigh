new_case journal

simple_recipe restore 1.0 'mkdir -p "$DESTDIR/usr/bin"; echo good > "$DESTDIR/usr/bin/restore"'
expect_ok "install restore package" run_thigh crush restore
assert_no_file "no state after clean install" "$(state_path)"

PKG=$(find "$(root_path /var/cache/thigh/pkg)" -name 'restore-1.0.tar' -print -quit)
assert_file "cached package available" "$PKG"
printf 'BROKEN' >"$(root_path /usr/bin/restore)"
write_state install restore 1.0 unpack "$PKG"
expect_ok "flex triggers recovery" run_thigh flex
expect_grep "incomplete txn detected" "$LAST_ERR" 'incomplete transaction detected: op=install name=restore'
expect_grep "re-applied cached package" "$LAST_ERR" 'package files restored from cache'
expect_grep "install recovery message" "$LAST_ERR" 'recovered interrupted install of restore'
expect_grep "restored file content" '^good$' "$(root_path /usr/bin/restore)"
assert_no_file "install state cleared" "$(state_path)"

write_state install ghost 1.0 unpack "$WORK/does-not-exist.tar"
expect_ok "flex triggers missing-tar recovery" run_thigh flex
expect_grep "missing tar warning" "$LAST_ERR" 'cached package missing'
assert_no_file "missing-tar state cleared" "$(state_path)"

simple_recipe remove_me 1.0 'mkdir -p "$DESTDIR/usr/bin"; echo x > "$DESTDIR/usr/bin/remove_me"'
expect_ok "install remove_me" run_thigh crush remove_me
write_state remove remove_me 1.0 files
expect_ok "flex triggers removal recovery" run_thigh flex
expect_grep "removal recovery message" "$LAST_ERR" 'recovered interrupted removal of remove_me'
assert_no_file "removed file" "$(root_path /usr/bin/remove_me)"
assert_no_dir "removed db entry" "$(root_path /var/lib/thigh/installed/remove_me)"
assert_no_file "removal state cleared" "$(state_path)"

write_state remove remove_me 1.0 files
expect_ok "removal recovery is idempotent" run_thigh flex
expect_grep "idempotent removal recovery" "$LAST_ERR" 'recovered interrupted removal of remove_me'

write_state frobnicate whatever 1.0 weird
expect_ok "unknown txn op tolerated" run_thigh flex
expect_grep "unknown op warning" "$LAST_ERR" "unknown transaction op 'frobnicate'"
assert_no_file "unknown op state cleared" "$(state_path)"

expect_ok "flex with no state" run_thigh flex
expect_nogrep "no stale recovery message" "$LAST_ERR" 'incomplete transaction detected'
