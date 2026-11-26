#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
build_dir=$(mktemp -d "${TMPDIR:-/tmp}/hivefs-ec-tests.XXXXXX")
trap 'rm -rf "$build_dir"' EXIT
cc=${CC:-gcc}
read -r -a mysql_flags <<< "$(mysql_config --cflags)"
flags=(-std=gnu11 -g -O1 -Wall -Wextra -ffunction-sections -fdata-sections -I. "${mysql_flags[@]}")
if [[ ${SANITIZE:-0} == 1 ]]; then
    flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie)
fi
for source in hive_guard_kv hive_guard_placement hive_guard_sql hive_guard_sn_tcp; do
    "$cc" "${flags[@]}" -c "$source.c" -o "$build_dir/$source.o"
done
"$cc" "${flags[@]}" -c ../common/hive_common_sql_policy.c -o "$build_dir/sql_policy.o"
for disabled in 0 1; do
    "$cc" "${flags[@]}" -DHIFS_DEBUG_DISABLE_EC="$disabled" -c hive_guard_erasure_code.c -o "$build_dir/ec.o"
    "$cc" "${flags[@]}" -DHIFS_DEBUG_DISABLE_EC="$disabled" tests/test_erasure_code.c \
        "$build_dir"/*.o -Wl,--gc-sections \
        -Wl,--wrap=liberasurecode_backend_available -Wl,--wrap=liberasurecode_instance_create \
        -Wl,--wrap=malloc -Wl,--wrap=calloc \
        -lerasurecode -lrocksdb -lcrypto -lpthread $(mysql_config --libs) -o "$build_dir/test-ec"
    echo "Testing HIFS_DEBUG_DISABLE_EC=$disabled"
    "$build_dir/test-ec" "$build_dir/db-$disabled"
done
