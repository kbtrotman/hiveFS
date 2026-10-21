#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/hivefs-lkm-tests.XXXXXX")
trap 'rm -rf "$test_dir"' EXIT
# Keep the production function unchanged; replace only kernel dependencies
# with the small driver in readdir_test.c. No module is loaded by this test.
sed -n '/^int hifs_readdir(/,$p' hifs_dir.c > "$test_dir/readdir_under_test.inc"
"${CC:-gcc}" -std=gnu11 -g -O1 -Wall -Wextra -Werror \
    -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie \
    -I. -I"$test_dir" tests/readdir_test.c -o "$test_dir/readdir-test"
"$test_dir/readdir-test"
