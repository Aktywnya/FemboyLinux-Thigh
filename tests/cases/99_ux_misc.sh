new_case ux_misc

simple_recipe shy 1.0 'echo QUIET_MARKER; sleep 1; mkdir -p "$DESTDIR/usr/bin"; echo hi > "$DESTDIR/usr/bin/shy"'
expect_ok "shy install" run_thigh --shy crush shy
expect_grep "shy build progress" "$LAST_ERR" 'building shy \['
expect_grep "shy install progress" "$LAST_ERR" 'installing shy \[=>'
expect_grep "shy completion" "$LAST_ERR" '100%  done'
expect_nogrep "shy hides build stdout" "$LAST_OUT" 'QUIET_MARKER'
expect_nogrep "shy hides build stderr" "$LAST_ERR" 'QUIET_MARKER'
assert_file "shy installed file" "$(root_path /usr/bin/shy)"

simple_recipe shyfail 1.0 'echo FAIL_MARKER >&2; exit 4'
expect_fail "shy build failure" run_thigh --shy crush shyfail
expect_grep "shy failure hint" "$LAST_ERR" 'check the build log'
expect_nogrep "shy hides failing output" "$LAST_ERR" 'FAIL_MARKER'

simple_recipe uwu 1.0 'mkdir -p "$DESTDIR/usr/bin"; echo uwu > "$DESTDIR/usr/bin/uwu"'
expect_ok "uwu install" run_thigh --uwu crush uwu
expect_grep "uwu tag" "$LAST_ERR" '\[UwU\]'
expect_grep "uwu suffix" "$LAST_ERR" 'crushed uwu into the system~'

LOCK="$(root_path /var/lib/thigh/lock)"
mkdir -p "$(dirname "$LOCK")"
: >"$LOCK"
flock -x "$LOCK" -c 'sleep 3' &
LOCK_PID=$!
for _ in $(seq 1 50); do
    if ! flock -n "$LOCK" true; then break; fi
    sleep 0.05
done
expect_exit "lock serialises thigh" 124 timeout 1 env "${THIGH_ENV[@]}" "$BIN" --root "$ROOT" flex
wait "$LOCK_PID" 2>/dev/null || true
expect_ok "flex works after lock released" run_thigh flex

if [ "$(id -u)" -eq 0 ]; then
    skip "permission-denied message (running as root)"
else
    NOPERM="$WORK/noperm"
    mkdir -p "$NOPERM"
    chmod 555 "$NOPERM"
    expect_fail "unwritable root fails" env "${THIGH_ENV[@]}" "$BIN" --root "$NOPERM/root" flex
    expect_grep "root permission hint" "$LAST_ERR" 'no root permissions \(try sudo\)'
    chmod 755 "$NOPERM"
fi
