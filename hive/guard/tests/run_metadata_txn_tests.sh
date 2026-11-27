#!/usr/bin/env bash
set -euo pipefail
guard_dir=$(cd "$(dirname "$0")/.." && pwd)
test_build=$(mktemp -d /tmp/hivefs-metadata-txn.XXXXXX)
trap 'rm -rf "$test_build"' EXIT
read -r -a mysql_flags <<< "$(mysql_config --cflags)"
flags=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -ffunction-sections -fdata-sections
       -I"$guard_dir" "${mysql_flags[@]}")
if [[ ${SANITIZE:-0} == 1 ]]; then
    flags+=(-O0 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie)
fi
"${CC:-gcc}" "${flags[@]}" "$guard_dir/hive_guard_kv.c" "$guard_dir/hive_guard_txn.c" "$guard_dir/hive_guard_allocation.c" \
    "$guard_dir/tests/test_metadata_txn.c" -Wl,--gc-sections -Wl,--wrap=rocksdb_write \
    -lrocksdb -lcrypto -lpthread -o "$test_build/test_metadata_txn"
timeout 120 "$test_build/test_metadata_txn" "$test_build"
for mode in development cluster-test production; do
    mkdir "$test_build/$mode"
    HIVEFS_MODE="$mode" timeout 120 "$test_build/test_metadata_txn" "$test_build/$mode" --mode-fixture > "$test_build/$mode.records"
done
cmp "$test_build/development.records" "$test_build/cluster-test.records"
cmp "$test_build/development.records" "$test_build/production.records"
echo 'PASS identical metadata, counters, idempotency results and applied controls in development, cluster-test and production mode fixtures'
