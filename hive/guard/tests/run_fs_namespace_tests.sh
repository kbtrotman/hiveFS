#!/usr/bin/env bash
set -euo pipefail
guard_dir=$(cd "$(dirname "$0")/.." && pwd)
build=$(mktemp -d /tmp/hivefs-fs-namespace.XXXXXX)
trap 'rm -rf "$build"' EXIT
source "$guard_dir/tests/accepted_baseline.sh"
bash "$guard_dir/tests/run_fs_namespace_unit_tests.sh"
read -r -a mysql_flags <<< "$(mysql_config --cflags)"
flags=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -I"$guard_dir" "${mysql_flags[@]}")
if [[ ${SANITIZE:-0} == 1 ]]; then flags+=(-O0 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie); fi
gcc "${flags[@]}" "$guard_dir"/hive_guard_{fs_codec,fs_graph,allocation,txn,kv,snapshot_store,metadata,fs_namespace,fs_create,fs_volume,raft}.c \
    "$guard_dir/tests/fs_namespace_inspect.c" -Wl,--gc-sections -lrocksdb -lcrypto -lpthread -o "$build/inspect"
export HG_FS_NAMESPACE_INSPECT="$build/inspect"
hg_accepted_baseline HG_S14B_BINARY 90b266bb772edca142b276ee51b9de5ddfb34d2e "$build/baseline"
export HG_RAFT_TEST_MODULE="$guard_dir/tests/test_fs_namespace.py"
bash "$guard_dir/tests/run_raft_integration_tests.sh" "$@"
