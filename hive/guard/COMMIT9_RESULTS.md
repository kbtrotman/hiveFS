# Stage 0 Commit 9: infrastructure acceptance

Base: `c06869b2` (accepted Commit 8). Review boundary: Commit 9 only. Stage 1
is proposed, not implemented. Production runtime remains disabled.

## Implementation and audit

Reviewed configuration/modes, HGRC command validation/dispositions, actual Raft
submission/application, RocksDB transaction controls, checkpoint lifecycle and typed
allocation integration. The shared implementation remains installed C libraft 0.22.1
and RocksDB; no simulated commit, mode-specific transaction engine, new database or
alternate quorum path was introduced. The mutation accounting is updated in
[MUTATION_INVENTORY.md](MUTATION_INVENTORY.md).

Found and reproduced one runtime integration defect: another independently configured
guard could unlink an existing same-UID live Unix control socket. The original
regression failed before the fix. `control_owner`, `stale_control_socket` and `serve`
now use a canonical-path, owner-only empty sidecar flock, refuse live/invalid endpoints,
and remove only the socket inode owned by that listener. Concurrent and aliased-parent
claims have one owner. A plain older listener without the sidecar is probed and
preserved; a nonempty sidecar is never truncated. The empty lock file stays in place
across restart and is node-local operational state, not a metadata/protocol format.
Listener poll failures now propagate an error rather than returning success.

Closed two test-harness coverage gaps: sanitized CLI children inherit strict sanitizer
options, and allocation endpoint-refusal tests link an unwrapped guard from the same
selected normal/sanitized objects. The consolidated runner additionally collects
per-process sanitizer files so expected-error CLI tests cannot swallow diagnostics.
Real intentional ASan/UBSan probes verified that captured diagnostics force rejection
even when the surrounding runner status is zero. Five reporting tests cover counts,
skips, targeted runs and diagnostic rejection; they are not consensus mocks.

`make -C hive/guard test-stage0` delegates to the existing runners and adds ten narrow
cross-stage safeguards. It rebuilds the normal guard, retains per-suite/build logs,
JSON and a summary, records dependencies/permissions/durations, and rejects required
skips, timeouts or sanitizer diagnostics. `SANITIZE=1` selects sanitizer fixtures.
See [STAGE0_VERIFICATION.md](STAGE0_VERIFICATION.md).

## Files and function boundaries

| Files | Change |
| --- | --- |
| hive_guard_development.c | Local control ownership/probe/cleanup helpers, serve error propagation; stage-neutral production refusal diagnostic |
| Makefile | Consolidated test-stage0 entry point |
| tests/run_stage0_tests.py | Single acceptance/reporting entry point; delegates rather than duplicating subsystem tests |
| tests/test_stage0_runner.py | Reporting safeguard tests |
| tests/test_stage0_safeguards.py | Production topology/refusal, socket ownership, response ordering, local physical isolation and disabled-operation tests using existing real-process fixtures |
| tests/test_config_cli.py; tests/run_config_tests.sh | Sanitizer option propagation into isolated child environments |
| tests/run_raft_integration_tests.sh; tests/run_allocation_tests.sh | Correct unwrapped normal/sanitized allocation-refusal binary selection |
| STAGE0_ARCHITECTURE.md | Consolidated ownership, lifecycle, mode, interface and source responsibility map |
| STAGE0_VERIFICATION.md | Invocation, coverage/accounting, dependencies, format ledger and upgrade requirements |
| PRODUCTION_READINESS.md | Formal current/limitation/risk/work/dependency/stage/activation-blocker backlog |
| STAGE1_PLAN.md | Proposed incremental composite-identity namespace and eventual client integration plan; no approval implied |
| MUTATION_INVENTORY.md | Current sink/owner/gate/test matrix, including independent external SQL writers |
| CONFIGURATION.md; RAFT_COMMAND_FORMAT.md; tests/README.md | Current acceptance links, configuration/runtime distinction and removal of stale stage-boundary wording |
| COMMIT9_RESULTS.md | This report |

No inode, directory, CAS, placement, EC, Hi-Command, VFS, transaction-control or
command structures changed. No namespace/allocation public RPC was added.

## Final execution evidence

Executed through the documented Makefile entry point on 2026-11-27:

| Suite | Python cases per run | Normal seconds | ASan/UBSan seconds | Result in both |
| --- | --- | --- | --- | --- |
| runner-reporting | 5 | 0.064 | 0.064 | Passed |
| configuration | 20 | 1.216 | 8.580 | Passed |
| command-codec | C harness | 1.668 | 2.068 | Passed |
| metadata-transactions | C harness | 2.269 | 2.669 | Passed |
| single-node-raft | 7 | 7.428 | 12.888 | Passed |
| multi-node-cluster | 11 | 60.087 | 72.349 | Passed |
| metadata-routing-fences | 10 | 47.611 | 48.906 | Passed |
| checkpoints | 9 | 40.648 | 44.397 | Passed |
| allocation | 11 | 46.701 | 54.414 | Passed |
| ec-placement-physical | C harness | 1.867 | 3.370 | Passed |
| stage0-safeguards | 10 | 1.918 | 8.766 | Passed |

Both runs executed **11 suites, all passed; 83 Python cases, all passed; zero failed or skipped suites/cases**. Total elapsed including each fresh build: normal **214.018 s**, sanitized **260.707 s** (474.725 s combined). C assertions are additional coverage, not invented Python case totals. C/mixed suites include JSON validation, all 36 opcode vectors/fuzz/packed-layout checks, real RocksDB transactions, direct-write/SQL fences and sink accounting, snapshot-store validation, typed counter/mode fixtures, and EC/placement/physical transport with EC enabled and disabled.

Normal fresh builds succeeded without warnings. Sanitized fixtures passed with zero runtime sanitizer diagnostics, including retained child logs. The EC sanitizer build emitted the existing shared-logger/FORTIFY null-format compiler warning; it was not changed. Installed shared libraries are prebuilt and uninstrumented. The existing EC wrapper selects the real portable RS backend; native ISA-L qualification is outside this coverage. Expected missing-backend/empty-placement diagnostics exercise rejection cases, not skipped tests.

Real independent processes exercised single-member restart, three voters and four storage processes (three voters plus learner), election/failover/partitions/quorum, concurrent and conflicting requests, replay/idempotency, fail-stop and uncertain writes, committed-unapplied recovery, checkpoint persistence/compaction/transfer/interruption, allocation high-water recovery and node-local fragment isolation. Ten new safeguards additionally cover production four-storage/distinct-voter validation, populated-path refusal, concurrent/aliased/older control listeners, nonempty sidecars, committed/durable-before-response ordering and disabled Stage 1 operations.

Dependencies actually recorded: libraft **0.22.1**, libuv **1.48.0**, RocksDB **8.9.1**. Runs had permitted Unix/loopback sockets, process signals and sanitizer inspection; no permission skips. Databases/logs were isolated temporary stores. Build dependencies and reproducible commands are in STAGE0_VERIFICATION.md.

A supplemental real upgrade check built archived Commit 8 guard sources with the
same 28 external working files present at acceptance, initialized an isolated store,
committed metadata at index 3 and durably checkpointed at index 4. The Commit 9 guard
restarted those exact stores **without initialization**, recovered the checkpoint,
value and original idempotent result, and committed/read a new transaction. It passed;
this one-off cross-version check is additional to the consolidated case totals.

Evidence retained outside the repository:

- `/tmp/hivefs-stage0-commit9-opserq00/normal-acceptance/`: results.json, SUMMARY.txt, fresh build and all 11 suite logs.
- `/tmp/hivefs-stage0-commit9-opserq00/asan-acceptance/`: equivalent sanitized evidence and per-suite sanitizer-log directories.
- `/tmp/hivefs-stage0-commit9-opserq00/socket-before.log`: original failing live-socket regression.
- `/tmp/hivefs-stage0-commit9-opserq00/baseline.json`: original 28-file SHA-256 baseline.
- `/tmp/hivefs-stage0-commit9-opserq00/upgrade-results.json`, `upgrade.log` and `upgrade-build.log`: actual Commit 8 -> Commit 9 checkpoint/store restart check.

`git diff --check` and staged whitespace checks passed. Earlier preliminary runs are retained separately and are not added to the final totals above. Production activation, external SQL migration/ACL enforcement, native ISA-L qualification and unimplemented filesystem operations are explicitly outside coverage; their refusal/ownership boundaries are tested or audited instead.

## Configuration, supported functionality and compatibility

Production stays the default. Structural validation verifies minimum four storage
members, independent voting membership, IDs, roles, quorum, endpoints and paths.
Three voters plus one learner has quorum two, not three of four storage processes.
Binding/manifest/history validation is exercised through actual enabled development
and cluster-test runtime. `--check-config` does not open stores or certify a production
deployment. Both normal production startup and --initialize refuse before touching
even populated configured paths; the diagnostic is no longer tied to Commit 5.

Normal authoritative mutations remain only guard-admin setting commands 53/54,
using real commit -> deterministic FSM -> synchronous WAL-backed atomic RocksDB
application -> successful callback/response. Command 55 is internal reservation
preparation; no normal allocation endpoint. Follower authoritative reads refuse or
redirect; local diagnostics are explicitly stale. Physical ed/ea writes remain local.
No successful physical send is represented as durable CAS publication.

Namespace/volume/root creation, inode/dentry changes, rename/unlink/deletion, content
and CAS publication, SQL ownership/projections, leases/sessions/tokens, dynamic
membership/adoption, filesystem snapshots, version/physical reclamation and production
runtime remain disabled. Guard SQL fences do not intercept independent GUI/ORM, DBA
or provisioning processes; those boundaries remain explicitly unadopted.

No peer or persisted-format version changed: HGRP v4; HGRC/HGRS/transaction controls,
HGAC names and HGAR results keep their current schemas. Native ed/ea, store bindings,
manifest, inode and legacy SQL records remain unchanged. Existing supported Stage 0
stores recover with the same bindings/manifest and without initialize/prepare/migration.
Older incompatible peer versions reject; coordinated group upgrade requirements
remain. The empty owner sidecar adds no authoritative record or migration.

## Remaining limitations and review boundary

The complete blocker/dependency assessment is
[PRODUCTION_READINESS.md](PRODUCTION_READINESS.md): bounded synchronous checkpoints
(32 MiB/131072 records), indefinite history, complete-buffer transfer, namespace and
content ownership, receiver durability, physical failure-domain qualification,
authenticated transport/authorization, membership/replacement recovery, supervision,
backup and legacy/SQL/client migration. Four storage nodes do not imply two-node
physical-loss tolerance. Portable RS regression does not qualify native ISA-L.

[STAGE0_ARCHITECTURE.md](STAGE0_ARCHITECTURE.md) contains the consolidated source map.
[STAGE1_PLAN.md](STAGE1_PLAN.md) proposes contract/schema work, atomic volume/root and
object creation, lookup, rename/links/removal, service integration, explicit migration
and eventual client translation, with review gates. The agreed future identity stays
unsigned 64-bit origin volume + unsigned 64-bit inode, local VFS u64 and independent
256-bit CAS; no independent persistent 128-bit inode UUID.

All 28 pre-existing uncommitted files match the recorded SHA-256 baseline. Only
the 18 listed Commit 9 guard files are staged; original changes remain outside the
commit. Working-tree preservation is checked again after commit and build cleanup. No production or legacy store was migrated, overwritten or initialized.
Stop after Commit 9; Stage 1 requires separate authorization.
