#!/usr/bin/env bash
# CLI contract checks for graft-transpile (exit codes 0/1/2/3).
set -u
binary="$1"
work_dir="$(mktemp -d)"
trap 'rm -rf "$work_dir"' EXIT

fail() { echo "FAIL: $1" >&2; exit 1; }

printf 'auto node = @markup{<button type="button">Increment</button>};\n' > "$work_dir/input.cpp"
printf 'auto node = graft::element("button").attribute("type", "button").child(graft::text_node("Increment")).build();\n' > "$work_dir/expected.cpp"
"$binary" "$work_dir/input.cpp" "$work_dir/output.cpp" || fail "success run did not exit 0"
cmp -s "$work_dir/output.cpp" "$work_dir/expected.cpp" || fail "output does not match expected"

"$binary" "$work_dir/missing.cpp" "$work_dir/x.cpp" 2>/dev/null
[ "$?" -eq 1 ] || fail "missing input did not exit 1"

"$binary" 2>/dev/null
[ "$?" -eq 2 ] || fail "no arguments did not exit 2"

"$binary" a b c 2>/dev/null
[ "$?" -eq 2 ] || fail "three arguments did not exit 2"

"$binary" "$work_dir/input.cpp" "$work_dir" 2>/dev/null
[ "$?" -eq 1 ] || fail "directory output did not exit 1"

"$binary" "$work_dir" "$work_dir/x.cpp" 2>/dev/null
[ "$?" -eq 1 ] || fail "directory input did not exit 1"

printf '@markup{<p>never closed\n' > "$work_dir/bad.cpp"
rm -f "$work_dir/bad-out.cpp"
"$binary" "$work_dir/bad.cpp" "$work_dir/bad-out.cpp" 2>"$work_dir/err.txt"
[ "$?" -eq 3 ] || fail "unterminated @markup did not exit 3"
grep -q 'graft-transpile:' "$work_dir/err.txt" || fail "transpile error did not go to stderr"
[ ! -e "$work_dir/bad-out.cpp" ] || fail "output file was created on transpile error"

echo "cli_test: all checks passed"
