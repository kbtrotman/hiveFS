#!/usr/bin/env bash
set -euo pipefail
repo_root=$(cd "$(dirname "$0")/../../.." && pwd)
test_build=$(mktemp -d /tmp/hivefs-config-tests.XXXXXX)
trap 'rm -rf "$test_build"' EXIT
flags=(-std=gnu11 -Wall -Wextra -Werror -g -O1)
if [[ ${SANITIZE:-0} == 1 ]]; then
    flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie)
fi
"${CC:-gcc}" "${flags[@]}" \
    "$repo_root/hive/common/hive_common_config.c" \
    "$repo_root/hive/guard/hive_guard_config.c" \
    "$repo_root/hive/guard/tests/test_config.c" -o "$test_build/test_config"
env -i PATH="$PATH" ASAN_OPTIONS="${ASAN_OPTIONS:-}" UBSAN_OPTIONS="${UBSAN_OPTIONS:-}" "$test_build/test_config"
if [[ ${SANITIZE:-0} == 1 ]]; then
    read -r -a mysql_flags <<< "$(mysql_config --cflags)"
    # Exercise the real entry point and backend with startup refusal fixtures;
    # configuration validation still opens no stores and starts no listeners.
    mkdir "$test_build/objects"
    for source in "$repo_root"/hive/guard/*.c "$repo_root"/hive/common/hive_common_{sql,sock,config,sql_policy}.c; do
        "${CC:-gcc}" "${flags[@]}" -O0 "${mysql_flags[@]}" \
            -c "$source" -o "$test_build/objects/$(basename "${source%.c}").o"
    done
    g++ -fsanitize=address,undefined -fno-pie -no-pie "$test_build/objects/"*.o \
        -L/usr/local/lib -lbrpc -lraft -luv -lgflags -lssl -lcrypto -lm -lpthread -ldl \
        -lerasurecode -lrocksdb -lprotobuf $(mysql_config --libs) -o "$test_build/hive_guard"
    export HIVE_GUARD_BINARY="$test_build/hive_guard"
elif [[ -z ${HIVE_GUARD_BINARY:-} ]]; then
    make -C "$repo_root/hive/guard" -j2
    export HIVE_GUARD_BINARY="$repo_root/hive/guard/hive_guard"
fi
python3 "$repo_root/hive/guard/tests/test_config_cli.py"
