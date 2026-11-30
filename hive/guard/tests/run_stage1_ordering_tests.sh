#!/usr/bin/env bash
set -euo pipefail
guard_dir=$(cd "$(dirname "$0")/.." && pwd)
build=$(mktemp -d /tmp/hivefs-stage1-ordering.XXXXXX)
trap 'rm -rf "$build"' EXIT
source "$guard_dir/tests/accepted_baseline.sh"
hg_accepted_baseline HG_S16A_BINARY fc47dd5cf3bb535d0ebab0f549354bde68c9b7be "$build/baseline"
old_guard=$(dirname "$HG_S16A_BINARY")
read -r -a mysql_flags <<< "$(mysql_config --cflags)"
read -r -a mysql_libs <<< "$(mysql_config --libs)"
san=()
if [[ ${SANITIZE:-0} == 1 ]]; then san=(-O0 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie); fi
gcc -std=gnu11 -g -Wall -Wextra -Werror "${san[@]}" "${mysql_flags[@]}" -c "$guard_dir/tests/raft_integration_faults.c" -o "$build/faults.o"
mapfile -t old_objects < <(find "$old_guard" -maxdepth 1 -name '*.o' -print | sort)
old_objects+=("$old_guard"/../common/hive_common_{sql,sock,config,sql_policy}.o)
g++ "${san[@]}" "${old_objects[@]}" "$build/faults.o" -Wl,--wrap=hg_consensus_event -Wl,--wrap=rocksdb_write \
    -Wl,--wrap=rocksdb_get_pinned -Wl,--wrap=rocksdb_pinnableslice_value -Wl,--export-dynamic-symbol=uv_fs_unlink \
    -Wl,--export-dynamic-symbol=uv_fs_write -Wl,--export-dynamic-symbol=uv_queue_work \
    -L/usr/local/lib -lbrpc -lraft -luv -lgflags -lssl -lcrypto -lm -lpthread -ldl -lerasurecode -lrocksdb -lprotobuf "${mysql_libs[@]}" -o "$build/accepted-fault-guard"
export HG_STAGE1_OLD_FAULT="$build/accepted-fault-guard"
export HG_RAFT_TEST_MODULE="$guard_dir/tests/test_stage1_ordering.py"
bash "$guard_dir/tests/run_raft_integration_tests.sh" "$@"
