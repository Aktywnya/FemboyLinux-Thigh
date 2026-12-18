new_case deps

simple_recipe libc 1.0 'mkdir -p "$DESTDIR/usr/lib"; echo c > "$DESTDIR/usr/lib/libc"'
simple_recipe liba 1.0 'mkdir -p "$DESTDIR/usr/lib"; echo a > "$DESTDIR/usr/lib/liba"' "libc"
simple_recipe libb 1.0 'mkdir -p "$DESTDIR/usr/lib"; echo b > "$DESTDIR/usr/lib/libb"'
simple_recipe app 1.0 'mkdir -p "$DESTDIR/usr/bin"; echo app > "$DESTDIR/usr/bin/app"' "liba libb"
expect_ok "install app with deps" run_thigh crush app
expect_grep "missing dep message" "$LAST_ERR" "dependency 'liba' \(needed by app\) is missing, crushing it"
assert_dir "liba installed" "$(root_path /var/lib/thigh/installed/liba)"
assert_dir "libb installed" "$(root_path /var/lib/thigh/installed/libb)"
assert_dir "libc installed transitively" "$(root_path /var/lib/thigh/installed/libc)"
assert_eq "deps recorded" "$(cat "$(root_path /var/lib/thigh/installed/app/deps)")" "liba libb"

simple_recipe nodepsdep 1.0 'mkdir -p "$DESTDIR/usr/lib"; echo n > "$DESTDIR/usr/lib/nodepsdep"'
simple_recipe nodepsapp 1.0 'mkdir -p "$DESTDIR/usr/bin"; echo n > "$DESTDIR/usr/bin/nodepsapp"' "nodepsdep"
THIGH_ENV+=(THIGH_NO_DEPS=1)
expect_ok "THIGH_NO_DEPS install" run_thigh crush nodepsapp
expect_grep "THIGH_NO_DEPS warning" "$LAST_ERR" 'THIGH_NO_DEPS set, skipping dependency resolution'
assert_no_dir "dep skipped" "$(root_path /var/lib/thigh/installed/nodepsdep)"
reset_env

simple_recipe cycA 1.0 'mkdir -p "$DESTDIR/usr/lib"; echo a > "$DESTDIR/usr/lib/cycA"' "cycB"
simple_recipe cycB 1.0 'mkdir -p "$DESTDIR/usr/lib"; echo b > "$DESTDIR/usr/lib/cycB"' "cycA"
expect_ok "cyclic deps do not hang" run_thigh crush cycA
expect_grep "cycle warning" "$LAST_ERR" 'dependency cycle detected: cycA'
assert_dir "cycA installed" "$(root_path /var/lib/thigh/installed/cycA)"
assert_dir "cycB installed" "$(root_path /var/lib/thigh/installed/cycB)"

simple_recipe bash 1.0 'mkdir -p "$DESTDIR/usr/bin"; echo sh > "$DESTDIR/usr/bin/bash"'
simple_recipe baseapp 1.0 'mkdir -p "$DESTDIR/usr/bin"; echo base > "$DESTDIR/usr/bin/baseapp"' "bash"
expect_ok "sysroot builds base dep" run_thigh crush baseapp
assert_dir "base dep installed in sysroot" "$(root_path /var/lib/thigh/installed/bash)"
expect_grep "base dep built" "$LAST_ERR" "dependency 'bash' \(needed by baseapp\) is missing, crushing it"

simple_recipe solodep 1.0 'mkdir -p "$DESTDIR/usr/lib"; echo s > "$DESTDIR/usr/lib/solodep"'
simple_recipe soloapp 1.0 'mkdir -p "$DESTDIR/usr/bin"; echo s > "$DESTDIR/usr/bin/soloapp"' "solodep"
expect_ok "install solo app" run_thigh crush soloapp
expect_ok "strip solo app" run_thigh strip soloapp
assert_no_dir "orphan dep autoremoved" "$(root_path /var/lib/thigh/installed/solodep)"
expect_grep "autoremove message" "$LAST_ERR" 'autoremove: solodep \(no longer needed\)'

simple_recipe keepdep 1.0 'mkdir -p "$DESTDIR/usr/lib"; echo k > "$DESTDIR/usr/lib/keepdep"'
simple_recipe keepapp 1.0 'mkdir -p "$DESTDIR/usr/bin"; echo k > "$DESTDIR/usr/bin/keepapp"' "keepdep"
expect_ok "install keepapp" run_thigh crush keepapp
THIGH_ENV+=(THIGH_NO_AUTOREMOVE=1)
expect_ok "strip with THIGH_NO_AUTOREMOVE" run_thigh strip keepapp
assert_dir "dep kept by env" "$(root_path /var/lib/thigh/installed/keepdep)"
reset_env

simple_recipe share 1.0 'mkdir -p "$DESTDIR/usr/lib"; echo sh > "$DESTDIR/usr/lib/share"'
simple_recipe one 1.0 'mkdir -p "$DESTDIR/usr/bin"; echo 1 > "$DESTDIR/usr/bin/one"' "share"
simple_recipe two 1.0 'mkdir -p "$DESTDIR/usr/bin"; echo 2 > "$DESTDIR/usr/bin/two"' "share"
expect_ok "install first shared consumer" run_thigh crush one
expect_ok "install second shared consumer" run_thigh crush two
expect_ok "strip one shared consumer" run_thigh strip one
assert_dir "shared dep still installed" "$(root_path /var/lib/thigh/installed/share)"
expect_grep "shared dep kept" "$LAST_ERR" 'keeping share \(still needed by 1 package\(s\)\)'

simple_recipe orphan 1.0 'mkdir -p "$DESTDIR/usr/bin"; echo o > "$DESTDIR/usr/bin/orphan"'
expect_ok "install orphan" run_thigh crush orphan
OLDTAR="$(root_path /var/cache/thigh/pkg/orphan-1.0.tar)"
touch -d '8 days ago' "$OLDTAR"
expect_ok "maid run" run_thigh maid
expect_grep "orphan detected" "$LAST_ERR" 'orphan: orphan'
expect_grep "old package cleaned" "$LAST_ERR" '1 old package\(s\)'
assert_no_file "old tar removed" "$OLDTAR"
assert_no_dir "orphan db removed" "$(root_path /var/lib/thigh/installed/orphan)"

simple_recipe dressing 1.0 'mkdir -p "$DESTDIR/usr/bin"; echo v1 > "$DESTDIR/usr/bin/dressing"'
expect_ok "install dressing v1" run_thigh crush dressing
assert_eq "dressing v1 recorded" "$(cat "$(root_path /var/lib/thigh/installed/dressing/version)")" "1.0"
simple_recipe dressing 2.0 'mkdir -p "$DESTDIR/usr/bin"; echo v2 > "$DESTDIR/usr/bin/dressing"'
THIGH_ENV=(THIGH_REPO="$(root_path /var/lib/thigh/repo)" THIGH_RECIPE_SRC="$RECIPES" THIGH_REPO_SRC="$RECIPES" THIGH_OFFLINE=1 THIGH_TARBALL_DIR="$TARBALLS" TMPDIR="$CASE_TMP")
expect_ok "dress upgrades changed recipe" run_thigh dress
expect_grep "dress upgrade line" "$LAST_ERR" 'dressing: 1\.0 -> 2\.0'
assert_eq "dressing v2 recorded" "$(cat "$(root_path /var/lib/thigh/installed/dressing/version)")" "2.0"

expect_ok "pin dressing" run_thigh collar dressing 2.0
assert_eq "pin recorded" "$(cat "$(root_path /var/lib/thigh/installed/dressing/pinned)")" "2.0"
simple_recipe dressing 3.0 'mkdir -p "$DESTDIR/usr/bin"; echo v3 > "$DESTDIR/usr/bin/dressing"'
expect_ok "dress respects pin" run_thigh dress
expect_grep "pinned message" "$LAST_ERR" 'dressing pinned at 2\.0'
assert_eq "pinned version unchanged" "$(cat "$(root_path /var/lib/thigh/installed/dressing/version)")" "2.0"
