#!/usr/bin/env bash
set -euo pipefail
guard_dir=$(cd "$(dirname "$0")/.." && pwd)
build=$(mktemp -d /tmp/hivefs-allocation.XXXXXX)
trap 'rm -rf "$build"' EXIT
read -r -a mysql_flags <<< "$(mysql_config --cflags)"
flags=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -ffunction-sections -fdata-sections "${mysql_flags[@]}")
if [[ ${SANITIZE:-0} == 1 ]]; then flags+=(-O0 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie); fi
gcc "${flags[@]}" "$guard_dir"/hive_guard_{kv,txn,allocation,snapshot_store,fs_codec,fs_graph,raft}.c "$guard_dir/tests/test_allocation.c" \
    -Wl,--gc-sections -lrocksdb -lcrypto -lpthread -o "$build/unit"
"$build/unit" "$build"
for mode in development cluster-test production; do
    mkdir "$build/$mode"
    HIVEFS_MODE="$mode" HG_ALLOCATION_MODE_FIXTURE=1 "$build/unit" "$build/$mode" > "$build/$mode.records"
done
cmp "$build/development.records" "$build/cluster-test.records"
cmp "$build/development.records" "$build/production.records"
echo 'PASS identical typed allocation record bytes in all three operating-mode fixtures; production runtime stays blocked'
