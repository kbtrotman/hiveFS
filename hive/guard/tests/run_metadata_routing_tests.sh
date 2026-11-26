#!/usr/bin/env bash
set -euo pipefail
guard_dir=$(cd "$(dirname "$0")/.." && pwd)
export HG_MUTATION_FENCES=1
export HG_RAFT_TEST_MODULE="$guard_dir/tests/test_metadata_routing.py"
exec bash "$guard_dir/tests/run_raft_integration_tests.sh" "$@"
