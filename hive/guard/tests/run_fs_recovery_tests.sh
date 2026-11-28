#!/usr/bin/env bash
set -euo pipefail
guard_dir=$(cd "$(dirname "$0")/.." && pwd)
build=$(mktemp -d /tmp/hivefs-fs-recovery.XXXXXX)
trap 'rm -rf "$build"' EXIT
read -r -a mysql_flags <<< "$(mysql_config --cflags)"
flags=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -Wno-unused-function -ffunction-sections -fdata-sections -I"$guard_dir" "${mysql_flags[@]}")
if [[ ${SANITIZE:-0} == 1 ]]; then flags+=(-O0 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie); fi
gcc "${flags[@]}" "$guard_dir"/hive_guard_{fs_codec,allocation}.c "$guard_dir/tests/fs_recovery_fixture.c" \
    -Wl,--gc-sections -lrocksdb -o "$build/fixture"
export HG_FS_RECOVERY_FIXTURE="$build/fixture"
if [[ -z ${HG_STAGE0_BINARY:-} ]]; then
    mkdir "$build/stage0"
    git -C "$guard_dir" archive 939e965b44161e39c212c173a165f8f4d7d5353e | tar -x -C "$build/stage0"
    make -C "$build/stage0/hive/guard" -j4 > "$build/stage0-build.log" 2>&1 || { cat "$build/stage0-build.log"; exit 1; }
    export HG_STAGE0_BINARY="$build/stage0/hive/guard/hive_guard"
fi
printf 'Actual accepted Stage 0 source baseline: 939e965b44161e39c212c173a165f8f4d7d5353e\n'
export HG_RAFT_TEST_MODULE="$guard_dir/tests/test_fs_recovery.py"
bash "$guard_dir/tests/run_raft_integration_tests.sh" "$@"
