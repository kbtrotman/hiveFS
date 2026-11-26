#!/usr/bin/env bash
set -euo pipefail
guard_dir=$(cd "$(dirname "$0")/.." && pwd)
bash "$guard_dir/tests/run_snapshot_store_tests.sh"
export HG_RAFT_TEST_MODULE="$guard_dir/tests/test_raft_snapshots.py"
exec bash "$guard_dir/tests/run_raft_integration_tests.sh" "$@"
