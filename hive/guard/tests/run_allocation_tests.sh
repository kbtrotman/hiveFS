#!/usr/bin/env bash
set -euo pipefail
guard_dir=$(cd "$(dirname "$0")/.." && pwd)
bash "$guard_dir/tests/run_allocation_unit_tests.sh"
export HG_ALLOCATION_TESTS=1
export NORMAL_HIVE_GUARD_BINARY="$guard_dir/hive_guard"
export HG_RAFT_TEST_MODULE="$guard_dir/tests/test_allocation_integration.py"
exec bash "$guard_dir/tests/run_raft_integration_tests.sh" "$@"
