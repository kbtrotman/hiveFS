#!/usr/bin/env bash
set -euo pipefail
guard_dir=$(cd "$(dirname "$0")/.." && pwd)
export HG_RAFT_TEST_MODULE="$guard_dir/tests/test_cluster_integration.py"
exec bash "$guard_dir/tests/run_raft_integration_tests.sh" "$@"
