new_case recipe

recipe_file parsed >/dev/null <<'EOF'
# a comment
   name   =   parsed
version = 1.2
bogus = x
this line is not a field
build = echo one \
  echo two
EOF
expect_ok "peek parsed recipe" run_thigh peek parsed
expect_grep "trimmed name/version" "$LAST_OUT" 'name.*:.*parsed'
expect_grep "version parsed" "$LAST_OUT" 'version.*:.*1\.2'
expect_grep "unknown field warning" "$LAST_ERR" "unknown recipe field 'bogus'"
expect_grep "bad line warning" "$LAST_ERR" 'bad recipe line: this line is not a field'
expect_grep "continued build part one" "$LAST_OUT" 'echo one'
expect_grep "continued build part two" "$LAST_OUT" 'echo two'

recipe_file crlf >/dev/null <<'EOF'
name = crlf
version = 2.0
source =
sha256 =
deps =
configs =
build = echo crlf-ok
EOF
expect_ok "peek CRLF recipe" run_thigh peek crlf
expect_grep "CRLF name parsed" "$LAST_OUT" 'name.*:.*crlf'
expect_grep "CRLF version parsed" "$LAST_OUT" 'version.*:.*2\.0'

recipe_file fallback >/dev/null <<'EOF'
version = 3.0
build = echo fallback
EOF
expect_ok "name inferred from filename" run_thigh peek fallback
expect_grep "fallback name" "$LAST_OUT" 'name.*:.*fallback'

recipe_file alpha >/dev/null <<'EOF'
name = alpha
version = 1.0
build = echo alpha
EOF
mkdir -p "$RECIPES"
recipe_file beta >/dev/null <<'EOF'
name = beta
version = 1.0
build = echo beta
EOF
mv "$RECIPES/B/beta.recipe" "$RECIPES/beta.recipe"
expect_ok "lettered recipe found" run_thigh peek alpha
expect_ok "flat legacy recipe found" run_thigh peek beta

recipe_file _weird >/dev/null <<'EOF'
name = _weird
version = 1.0
build = echo weird
EOF
expect_ok "non-alnum first letter uses _ dir" run_thigh peek _weird

mkdir -p "$REPO/P"
recipe_file prio >/dev/null <<'EOF'
name = prio
version = 1.0
build = echo local
EOF
cat >"$REPO/P/prio.recipe" <<'EOF'
name = prio
version = 9.9
build = echo repo
EOF
expect_ok "repo recipe found" run_thigh peek prio
expect_grep "repo wins over local source" "$LAST_OUT" 'version.*:.*9\.9'
expect_nogrep "local version not shown" "$LAST_OUT" 'version.*:.*1\.0'

expect_fail "offline miss fails" run_thigh peek no-such-recipe
expect_grep "offline miss message" "$LAST_ERR" 'recipe not found: no-such-recipe'
expect_nogrep "offline miss skips refresh" "$LAST_ERR" 'refreshing recipes'

THIGH_ENV+=(THIGH_OFFLINE= THIGH_REPO_SRC="$RECIPES")
expect_fail "THIGH_REPO_SRC prevents refresh" run_thigh peek no-such-recipe
expect_nogrep "no refresh with THIGH_REPO_SRC" "$LAST_ERR" 'refreshing recipes'
reset_env

recipe_file unverified >/dev/null <<'EOF'
name = unverified
version = 1.0
build = echo x
EOF
expect_ok "no sha256 is allowed" run_thigh peek unverified
expect_grep "unverified marker" "$LAST_OUT" '\(unverified\)'
