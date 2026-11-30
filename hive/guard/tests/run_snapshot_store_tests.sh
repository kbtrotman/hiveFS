#!/usr/bin/env bash
set -euo pipefail
guard_dir=$(cd "$(dirname "$0")/.." && pwd)
build=$(mktemp -d /tmp/hivefs-snapshot-store.XXXXXX)
trap 'rm -rf "$build"' EXIT
read -r -a mysql_flags <<< "$(mysql_config --cflags)"
flags=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -ffunction-sections -fdata-sections "${mysql_flags[@]}")
if [[ ${SANITIZE:-0} == 1 ]]; then flags+=(-O0 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie); fi
gcc "${flags[@]}" "$guard_dir"/hive_guard_{kv,txn,metadata,fs_namespace,fs_create,fs_volume,raft,snapshot_store,fs_codec,fs_graph,allocation}.c \
    "$guard_dir/tests/test_snapshot_store.c" -Wl,--gc-sections -Wl,--wrap=rocksdb_write \
    -lrocksdb -lcrypto -lpthread -o "$build/test"
"$build/test" "$build"
