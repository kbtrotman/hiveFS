#!/usr/bin/env bash
set -euo pipefail
guard_dir=$(cd "$(dirname "$0")/.." && pwd)
build=$(mktemp -d /tmp/hivefs-fs-read-unit.XXXXXX)
trap 'rm -rf "$build"' EXIT
read -r -a mysql_flags <<< "$(mysql_config --cflags)"
flags=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -Wno-unused-function -ffunction-sections -fdata-sections -I"$guard_dir" "${mysql_flags[@]}")
if [[ ${SANITIZE:-0} == 1 ]]; then flags+=(-O0 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie); fi
gcc "${flags[@]}" "$guard_dir"/hive_guard_{fs_codec,fs_graph,fs_read,fs_read_control,allocation,txn,kv,snapshot_store,raft}.c \
    "$guard_dir/tests/test_fs_read.c" -Wl,--gc-sections -Wl,--wrap=rocksdb_get_pinned -Wl,--wrap=rocksdb_iter_next \
    -Wl,--wrap=rocksdb_create_snapshot -Wl,--wrap=rocksdb_release_snapshot -lrocksdb -lcrypto -lpthread -o "$build/unit"
"$build/unit" "$build/db"
