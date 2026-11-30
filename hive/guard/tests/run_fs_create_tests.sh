#!/usr/bin/env bash
set -euo pipefail
guard_dir=$(cd "$(dirname "$0")/.." && pwd)
build=$(mktemp -d /tmp/hivefs-fs-create.XXXXXX)
trap 'rm -rf "$build"' EXIT
bash "$guard_dir/tests/run_fs_create_unit_tests.sh"
read -r -a mysql_flags <<< "$(mysql_config --cflags)"
flags=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -I"$guard_dir" "${mysql_flags[@]}")
if [[ ${SANITIZE:-0} == 1 ]]; then flags+=(-O0 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie); fi
gcc "${flags[@]}" "$guard_dir"/hive_guard_{fs_codec,fs_graph,allocation,txn,kv,snapshot_store,metadata,fs_namespace,fs_create,fs_volume,raft}.c \
    "$guard_dir/tests/fs_create_inspect.c" -Wl,--gc-sections -lrocksdb -lcrypto -lpthread -o "$build/inspect"
export HG_FS_CREATE_INSPECT="$build/inspect"
if [[ -z ${HG_S15A_BINARY:-} ]]; then
    mkdir "$build/s15a"
    git -C "$guard_dir" archive c6bd8af12afc76a728d8a3bd51e5af3998d42ef5 | tar -x -C "$build/s15a"
    make -C "$build/s15a/hive/guard" -j4 > "$build/s15a-build.log" 2>&1 || { cat "$build/s15a-build.log"; exit 1; }
    export HG_S15A_BINARY="$build/s15a/hive/guard/hive_guard"
fi
export HG_ALLOCATION_TESTS=1
export HG_RAFT_TEST_MODULE="$guard_dir/tests/test_fs_create.py"
bash "$guard_dir/tests/run_raft_integration_tests.sh" "$@"
