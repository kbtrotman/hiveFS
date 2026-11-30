#!/usr/bin/env bash
set -euo pipefail
guard_dir=$(cd "$(dirname "$0")/.." && pwd)
build=$(mktemp -d /tmp/hivefs-stage1-integrated.XXXXXX)
trap 'rm -rf "$build"' EXIT
read -r -a mysql_flags <<< "$(mysql_config --cflags)"
flags=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -I"$guard_dir" "${mysql_flags[@]}")
if [[ ${SANITIZE:-0} == 1 ]]; then flags+=(-O0 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie); fi
gcc "${flags[@]}" "$guard_dir"/hive_guard_{fs_codec,fs_graph,allocation,txn,kv,snapshot_store,metadata,fs_namespace,fs_create,fs_volume,raft}.c \
    "$guard_dir/tests/fs_acceptance_inspect.c" -Wl,--gc-sections -lrocksdb -lcrypto -lpthread -o "$build/inspect"
export HG_STAGE1_INSPECT="$build/inspect"
export HG_RAFT_TEST_MODULE="$guard_dir/tests/test_stage1_integrated.py"
bash "$guard_dir/tests/run_raft_integration_tests.sh" "$@"
