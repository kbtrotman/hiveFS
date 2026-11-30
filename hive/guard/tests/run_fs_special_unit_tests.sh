#!/usr/bin/env bash
set -euo pipefail
guard_dir=$(cd "$(dirname "$0")/.." && pwd)
build=$(mktemp -d /tmp/hivefs-fs-special-unit.XXXXXX)
trap 'rm -rf "$build"' EXIT
read -r -a mysql_flags <<< "$(mysql_config --cflags)"
flags=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -I"$guard_dir" "${mysql_flags[@]}")
if [[ ${SANITIZE:-0} == 1 ]]; then flags+=(-O0 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie); fi
gcc "${flags[@]}" "$guard_dir"/hive_guard_{fs_codec,fs_graph,fs_read,fs_create,fs_volume,allocation,txn,kv,snapshot_store,metadata,fs_namespace,raft,raft_codec}.c \
    "$guard_dir/tests/test_fs_special.c" -Wl,--gc-sections -lrocksdb -lcrypto -lpthread -o "$build/native"
"$build/native" "$build/db"
gcc "${flags[@]}" -fpack-struct=1 -fshort-enums -DHG_SPECIAL_CODEC_ONLY -Wno-unused-function \
    "$guard_dir"/hive_guard_{fs_codec,fs_create,raft_codec}.c "$guard_dir/tests/test_fs_special.c" \
    -Wl,--gc-sections -lcrypto -o "$build/packed"
"$build/packed" "$build/no-db"
