#!/usr/bin/env bash
set -euo pipefail
guard_dir=$(cd "$(dirname "$0")/.." && pwd)
build=$(mktemp -d /tmp/hivefs-fs-read.XXXXXX)
trap 'rm -rf "$build"' EXIT
bash "$guard_dir/tests/run_fs_read_unit_tests.sh"
read -r -a mysql_flags <<< "$(mysql_config --cflags)"
flags=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -Wno-unused-function -ffunction-sections -fdata-sections -I"$guard_dir" "${mysql_flags[@]}")
if [[ ${SANITIZE:-0} == 1 ]]; then flags+=(-O0 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie); fi
gcc "${flags[@]}" "$guard_dir"/hive_guard_{fs_codec,allocation}.c "$guard_dir/tests/fs_read_fixture.c" \
    -Wl,--gc-sections -lrocksdb -o "$build/fixture"
export HG_FS_READ_FIXTURE="$build/fixture"
export HG_RAFT_TEST_MODULE="$guard_dir/tests/test_fs_read.py"
bash "$guard_dir/tests/run_raft_integration_tests.sh" "$@"
