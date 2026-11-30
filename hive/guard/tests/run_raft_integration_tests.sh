#!/usr/bin/env bash
set -euo pipefail
guard_dir=$(cd "$(dirname "$0")/.." && pwd)
build=$(mktemp -d /tmp/hivefs-real-raft.XXXXXX)
trap 'rm -rf "$build"' EXIT
read -r -a mysql_flags <<< "$(mysql_config --cflags)"
san=()
if [[ ${SANITIZE:-0} == 1 ]]; then
    san=(-O0 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie)
    mkdir "$build/objects"
    for source in "$guard_dir"/*.c "$guard_dir"/../common/hive_common_{sql,sock,config,sql_policy}.c; do
        gcc -std=gnu11 -g -Wall -Wextra "${san[@]}" "${mysql_flags[@]}" \
            -c "$source" -o "$build/objects/$(basename "${source%.c}").o"
    done
    objects=("$build/objects/"*.o)
else
    mapfile -t objects < <(find "$guard_dir" -maxdepth 1 -name '*.o' -print | sort)
    objects+=("$guard_dir"/../common/hive_common_{sql,sock,config,sql_policy}.o)
fi
libs=(-L/usr/local/lib -lbrpc -lraft -luv -lgflags -lssl -lcrypto -lm -lpthread -ldl
      -lerasurecode -lrocksdb -lprotobuf)
read -r -a mysql_libs <<< "$(mysql_config --libs)"
gcc -std=gnu11 -g -Wall -Wextra -Werror "${san[@]}" "${mysql_flags[@]}" \
    -c "$guard_dir/tests/raft_integration_faults.c" -o "$build/faults.o"
bridge=()
normal_binary="$build/guard"
if [[ ${HG_ALLOCATION_TESTS:-0} == 1 ]]; then
    g++ "${san[@]}" "${objects[@]}" "${libs[@]}" "${mysql_libs[@]}" -o "$build/plain_guard"
    normal_binary="$build/plain_guard"
    gcc -std=gnu11 -g -Wall -Wextra -Werror "${san[@]}" "${mysql_flags[@]}" \
        -c "$guard_dir/tests/allocation_integration_bridge.c" -o "$build/allocation_bridge.o"
    bridge=("$build/allocation_bridge.o" -Wl,--wrap=hg_guard_control_request)
fi
g++ "${san[@]}" "${objects[@]}" "${bridge[@]}" "${libs[@]}" "${mysql_libs[@]}" -o "$build/guard"
g++ "${san[@]}" "${objects[@]}" "${bridge[@]}" "$build/faults.o" \
    -Wl,--wrap=hg_consensus_event -Wl,--wrap=rocksdb_write -Wl,--wrap=rocksdb_get_pinned -Wl,--wrap=rocksdb_pinnableslice_value -Wl,--export-dynamic-symbol=uv_fs_unlink -Wl,--export-dynamic-symbol=uv_fs_write -Wl,--export-dynamic-symbol=uv_queue_work \
    "${libs[@]}" "${mysql_libs[@]}" -o "$build/fault_guard"
if [[ ${HG_MUTATION_FENCES:-0} == 1 ]]; then
    without_main=()
    for object in "${objects[@]}"; do
        if [[ $(basename "$object") != hive_guard.o ]]; then without_main+=("$object"); fi
    done
    gcc -std=gnu11 -g -Wall -Wextra -Werror "${san[@]}" "${mysql_flags[@]}" \
        -c "$guard_dir/tests/test_mutation_fences.c" -o "$build/fences.o"
    g++ "${san[@]}" "${without_main[@]}" "$build/fences.o" \
        -Wl,--wrap=mysql_query -Wl,--wrap=mysql_real_query -Wl,--wrap=mysql_real_connect \
        -Wl,--wrap=mysql_commit -Wl,--wrap=mysql_rollback \
        "${libs[@]}" "${mysql_libs[@]}" -o "$build/fences"
    "$build/fences" "$build/fence-db"
    python3 "$guard_dir/tests/test_mutation_audit.py"
fi
NORMAL_HIVE_GUARD_BINARY="$normal_binary" HIVE_GUARD_BINARY="$build/guard" HIVE_GUARD_FAULT_BINARY="$build/fault_guard" \
    python3 "${HG_RAFT_TEST_MODULE:-$guard_dir/tests/test_raft_integration.py}" "$@"
