#!/usr/bin/env bash
set -euo pipefail
guard_dir=$(cd "$(dirname "$0")/.." && pwd)
build=$(mktemp -d /tmp/hivefs-fs-volume-process.XXXXXX)
trap 'rm -rf "$build"' EXIT
bash "$guard_dir/tests/run_fs_volume_unit_tests.sh"
read -r -a mysql_flags <<< "$(mysql_config --cflags)"
flags=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -I"$guard_dir" "${mysql_flags[@]}")
if [[ ${SANITIZE:-0} == 1 ]]; then flags+=(-O0 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie); fi
gcc "${flags[@]}" "$guard_dir"/hive_guard_{fs_codec,fs_graph,allocation,txn,kv,snapshot_store,metadata,fs_namespace,fs_create,fs_volume,raft}.c \
    "$guard_dir/tests/fs_volume_inspect.c" -Wl,--gc-sections -lrocksdb -lcrypto -lpthread -o "$build/inspect"
export HG_FS_VOLUME_INSPECT="$build/inspect"
for baseline in stage0 s12b; do
    if [[ $baseline == stage0 ]]; then revision=939e965b44161e39c212c173a165f8f4d7d5353e; variable=HG_STAGE0_BINARY;
    else revision=c95fd6289564bb9b55d92625f3eadb51d78ffa06; variable=HG_S12B_BINARY; fi
    if [[ -z ${!variable:-} ]]; then
        mkdir "$build/$baseline"
        git -C "$guard_dir" archive "$revision" | tar -x -C "$build/$baseline"
        make -C "$build/$baseline/hive/guard" -j4 > "$build/$baseline-build.log" 2>&1 || { cat "$build/$baseline-build.log"; exit 1; }
        export "$variable=$build/$baseline/hive/guard/hive_guard"
    fi
done
export HG_ALLOCATION_TESTS=1
export HG_RAFT_TEST_MODULE="$guard_dir/tests/test_fs_volume.py"
bash "$guard_dir/tests/run_raft_integration_tests.sh" "$@"
