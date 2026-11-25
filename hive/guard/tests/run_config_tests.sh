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
env -i PATH="$PATH" "$test_build/test_config"
if [[ ${SANITIZE:-0} == 1 ]]; then
    read -r -a mysql_flags <<< "$(mysql_config --cflags)"
    # The real entry point currently refuses daemon startup. Dead-section removal
    # permits testing that entry point without linking unused backend services.
    "${CC:-gcc}" "${flags[@]}" "${mysql_flags[@]}" -ffunction-sections -fdata-sections \
        "$repo_root/hive/guard/hive_guard.c" \
        "$repo_root/hive/guard/hive_guard_config.c" \
        "$repo_root/hive/common/hive_common_config.c" \
        -Wl,--gc-sections -o "$test_build/hive_guard"
    export HIVE_GUARD_BINARY="$test_build/hive_guard"
elif [[ -z ${HIVE_GUARD_BINARY:-} ]]; then
    make -C "$repo_root/hive/guard" -j2
    export HIVE_GUARD_BINARY="$repo_root/hive/guard/hive_guard"
fi
python3 "$repo_root/hive/guard/tests/test_config_cli.py"
