new_case cli

expect_ok "version" run_raw --version
expect_grep "version output" "$LAST_OUT" '^thigh [0-9]+\.[0-9]+\.[0-9]+$'

expect_ok "help" run_raw --help
expect_grep "help lists crush" "$LAST_OUT" 'crush <pkg>'
expect_grep "help lists strip" "$LAST_OUT" 'strip <pkg>'
expect_grep "help lists shy" "$LAST_OUT" '--shy'

expect_fail "unknown option" run_raw --bogus flex
expect_grep "unknown option message" "$LAST_ERR" 'unknown option --bogus'

expect_fail "no command" run_raw
expect_grep "no command prints usage" "$LAST_OUT" '^Usage: thigh'

expect_fail "unknown command" run_thigh frobnicate
expect_grep "unknown command message" "$LAST_ERR" 'unknown command: frobnicate'

expect_fail "crush without name" run_thigh crush
expect_grep "crush arg message" "$LAST_ERR" 'crush needs a package name'

expect_fail "peek without name" run_thigh peek
expect_grep "peek arg message" "$LAST_ERR" 'peek needs a package name'

expect_fail "collar without name" run_thigh collar
expect_grep "collar arg message" "$LAST_ERR" 'collar needs a package name'

expect_fail "--root without value" run_raw --root
expect_grep "--root arg message" "$LAST_ERR" '--root needs a path'

expect_ok "short -r root flag" run_raw -r "$ROOT" flex
expect_grep "flex header" "$LAST_OUT" 'PACKAGE.*VERSION.*PINNED.*BUILT'
expect_grep "flex count" "$LAST_OUT" '^0 package\(s\) installed$'
