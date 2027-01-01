#!/bin/sh
# Auto-discovering test runner for tests/test_*.c.
# The two legacy suites (test_openkv.c, test_openkv_api.c) are built and run
# by the Makefile `test` target itself with their required arguments.
set -u

CC=${CC:-cc}
OPENHASH_DIR=${OPENHASH_DIR:-../openhash}
OUT_DIR="build/orchestra-tests"
mkdir -p "$OUT_DIR" || exit 1

failed=0
found=0

for src in tests/test_*.c; do
	[ -e "$src" ] || continue
	base=$(basename "$src" .c)
	case "$base" in
		test_openkv|test_openkv_api) continue ;;
	esac
	found=1

	# Parse `test-flags:` line into plain words (field splitting, no eval).
	flags=$(sed -n 's/^[[:space:]]*\/\*[[:space:]]*test-flags:[[:space:]]*\([^*]*\)\*\/.*/\1/p; s/^[[:space:]]*\/\/[[:space:]]*test-flags:[[:space:]]*//p' "$src" | head -n 1)

	bin="$OUT_DIR/$base"
	if $CC -std=c11 -Wall -Wextra -Wpedantic -g -D_DEFAULT_SOURCE \
		-I. -Isrc -I"$OPENHASH_DIR" $flags \
		-o "$bin" "$src" tests/okv_test_helper.c \
		src/openkv.c src/format.c src/mock_io.c src/platform_posix.c \
		"$OPENHASH_DIR/hashmap.c"; then
		if "$bin"; then
			printf '%s: PASS\n' "$src"
		else
			printf '%s: FAIL (exit %d)\n' "$src" "$?"
			failed=1
		fi
	else
		printf '%s: BUILD FAIL\n' "$src"
		failed=1
	fi
done

if [ "$found" -eq 0 ]; then
	printf 'run_tests.sh: no test files found\n'
	failed=1
fi

exit "$failed"
