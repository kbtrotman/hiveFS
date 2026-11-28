# S1-2B results: graph-aware checkpoints and recovery

Accepted S1-2A base: `f58e012b582a360293f275acfbefdc50b370cacf`. Worktree
`/home/ktrotman/Documents/source/hiveFS-stage1`, local stage1-development, no upstream.
Stop boundary: S1-2B only. The local commit hash is reported in the completion response
and `git log -1`; a commit cannot include its own hash. No S1-3A work is authorized.

## Actual implementation

All five HGFS families now use the unchanged S1-2A codec for individual checkpoint
classification. Unknown schema/kind, malformed bytes and anchor cluster mismatch
refuse. Settings, transaction controls, receipts, results and allocation counters retain
their accepted schemas. Legacy families stay refused; exact local ed/ea keys remain
validated but excluded. No new namespace command or authoritative writer is added.

`hive_guard_fs_graph.c/.h` provides `hg_fs_graph_validate` and `hg_fs_graph_info`
(initialized, volume/inode/dentry/alias counts). Complete graph validation checks:

- Existing positive origin domains, volume allocation authority, each volume's correct
  existing directory root `(V,11)` and self-parent convention.
- Exactly one configured-cluster anchor if any HGFS exists; no-HGFS stores are valid
  uninitialized namespaces. A root is not fabricated and does not depend on an anchor
  for its direct composite identity. Multiple un-attached logical volume roots are valid.
- Existing directory parents/compatible children, type hints and canonical parents;
  exact bidirectional ordinary dentry/alias equality including name/type/generation.
- Positive-link ordinary files with multiple aliases; exact ordinary incoming counts
  and immediate ordinary subdirectory counts. Roots have no ordinary aliases;
  nonroot directories have one parent edge. Cycles/hard-linked directories reject.
- Same-origin ordinary relationships only; independent-origin codec fields are unchanged.
  Foreign attachments/junctions and zero-link retained objects explicitly refuse.
- Typed cluster volume and volume-local inode high-water coverage, allowing gaps and
  larger consumed ranges. Root 11 is reserved separately and needs no inode counter.
  No authority is inferred from legacy data; no counter is reset/reconstructed/advanced.

The validator uses binary lookup in the existing ordered record index plus iterative
tri-color ancestry traversal: O(N log N) work and O(N) workspace, about 4 MiB maximum
on this platform (32 bytes per record, 131072 records). No recursion or repeated ancestor
walk is used. Live capture additionally scans A store records: O(A + N log N).
Record-level, whole-graph and future operation-specific validation remain separate.
No ordinary lookup or future mutation is designed to require a full graph scan.

`hg_snapshot_validate_store` reuses the consistent RocksDB sequence capture in the
existing snapshot store. It retains HGFS and typed allocation authorities for the
live graph, relying on the already-verified transaction-engine control chain. No-HGFS
stores retain neither, preserving valid Stage 0 reopen when receipt history exceeds
checkpoint export caps. Actual checkpoint export/decode still validates all controls
and graph together and refuses beyond the existing limits.

Startup validates the complete live graph after opening/verifying controls/counters,
before Raft starts. Readiness validates once after recovery. Snapshot restore validates
the resulting complete store, including ahead-of-checkpoint retention. Incoming decode,
export acceptance and direct installation validate the full graph before publication.
Installation keeps the existing committed-prefix and counter-monotonicity checks and
one synchronous WAL-enabled WriteBatch. Write errors preserve uncertain/fail-stop
behavior; no partial namespace is acknowledged. No per-entry replay scan or intermediate
partial reconstruction is mistaken for a final committed graph.

## Compatibility

Current peer preface is **HGRP v5**, explicitly refusing v1..v4; manifests, bindings,
HGRC commands/opcodes, HGFS/HGFR, HGCT, controls/settings and identities are unchanged.
New checkpoints are **HGRS v2**, with identical header/record layouts, SHA-256 and
32 MiB/131072-record/key/value limits. V2 marks graph-aware validation capability.
Old HGRS v1 remains readable only without HGFS; a resealed v1 HGFS artifact refuses.
Old snapshot decoders reject v2, including a no-filesystem checkpoint.

Stop/upgrade all members together; keep original identities, bound stores, manifest
and history; do not initialize/prepare again. Actual accepted Stage 0 source `939e965b`
was archived/built in /tmp and used to create real committed settings, a v1 native
checkpoint and retained log suffix. The new binary recovered original values/results
without reinitialization, accepted new transactions and persisted v2; the old binary
then refused recovery. Real old/new independent processes also proved peer isolation,
followed by successful all-current restart, catch-up and original-result replay.

Rollback is unsupported after v2 or HGFS. Only an all-old/no-HGFS/no-v2 state with
unchanged commands may remain readable; use reviewed complete pre-upgrade backups.
An old full-history executable is not guaranteed to detect offline fixture HGFS at
startup. No production writer can create HGFS in this phase; future bootstrap must
carry an old-binary-rejected command/capability gate. Source rollback alone is not a
safe persisted-state rollback; do not delete required checkpoints/logs to force it.

## Changed files and functions

| Files | Actual responsibility/change |
| --- | --- |
| hive_guard_fs_graph.c / hive_guard_fs_graph.h | New pure graph validator, bounded node workspace and result info |
| hive_guard_snapshot_store.c / hive_guard_snapshot_store.h | Shared capture, live validation API, classification, decode/export v2 and graph/bounds checks before install |
| hive_guard_consensus.c | startup/publish recovery checks; one recovery_graph_verified flag; no command/apply semantics changed |
| hive_guard_raft_snapshot.c | restore verifies the final local graph after installation or ahead-state retention |
| hive_guard_raft_transport.c | Same transport/consensus, HGRP v5 compatibility marker |
| tests/fs_graph_fixture.h | Explicit test-only portable record/counter fixture construction |
| tests/test_fs_graph.c | Graph, identity/allocation, negative, ordering and scale unit fixtures |
| tests/test_fs_checkpoint.c | Real RocksDB atomic install/refusal, uncertain failures, live corruption, NUL-key fence and large Stage 0 history |
| tests/fs_recovery_fixture.c | Standalone offline existing-test-DB editor, never linked into any guard |
| tests/test_fs_recovery.py | Five real libraft/process recovery, upgrade, old-peer isolation and graph-transfer tests |
| tests/run_fs_graph_tests.sh / tests/run_fs_recovery_tests.sh | Isolated normal/sanitizer test entry points; baseline-source build support |
| tests/run_fs_codec_tests.sh / tests/run_snapshot_store_tests.sh / tests/run_allocation_unit_tests.sh | Explicit link lists include shared codec/graph dependencies |
| tests/test_fs_codec_fences.c | Actual classifier acceptance and anchor mismatch; no store/writer |
| tests/test_metadata_routing.py / tests/test_raft_snapshots.py | Current peer expectations and explicit v4 refusal alongside earlier versions |
| Makefile / tests/README.md | New test-fs-graph/test-fs-recovery targets and coverage/limitations |
| FILESYSTEM_GRAPH_VALIDATION.md | Exact supported invariants, complexity, integration, compatibility and future gates |
| CHECKPOINTS.md / FILESYSTEM_CODEC_FORMAT.md | Current graph-aware checkpoint/record responsibilities and versions |
| FILESYSTEM_RECORD_MODEL.md / FILESYSTEM_NAMESPACE_CONTRACTS.md / STAGE1_PLAN.md | Implemented subset, restrictions and S1-3A stop/activation dependencies |
| REAL_RAFT.md / CLUSTER_TEST.md / ALLOCATION.md | Current compatibility notice preserving historical Stage 0 descriptions |
| S1_2B_RESULTS.md | This report |

No inode identity/wire/client, CAS, EC, placement, SQL, allocator policy, generic
transaction key permissions or existing receipt/retention/limit implementation changed.

## Executed tests

| Verification | Actual result |
| --- | --- |
| Normal and strict ASan/UBSan test-fs-codec | Passed native/packed builds, golden vectors, 775 truncations/5000 arbitrary frames/7000 mutations per executable, actual classification/cluster checks |
| Normal and strict ASan/UBSan run_fs_graph_tests.sh | Passed pure graph plus real RocksDB fixtures; 120005 records/40000-directory chain; >32 MiB valid Stage 0 control history reopens while checkpoint cap rejects export |
| Normal run_fs_recovery_tests.sh | 5/5 passed, 13.400 s, zero skips |
| Strict ASan/UBSan run_fs_recovery_tests.sh | 5/5 passed, 13.856 s, zero skips/runtime sanitizer diagnostics |
| Full normal test-stage0, final product source | 11/11 suites, 83/83 Python cases plus C/static checks, zero failures/skips; 224.108 s |
| Full ASan/UBSan test-stage0 | 11/11 suites, 83/83 Python cases plus C/static checks, zero failures/skips/runtime sanitizer diagnostics; 255.155 s |
| Mutation-path audit | Passed; existing SQL/KV sink owners and all 36 opcode classifications remain unchanged |
| Source scope, whitespace, documentation links and protected-reference checks | Final evidence recorded outside Git |

The five process tests distinguish genuine old-state upgrade from synthetic namespace
fixtures. Offline HGFS records are fixtures only, not namespace operations or replicated
creation commands. Tests use actual current FSM/RocksDB/libraft snapshot persistence,
restore, replay and transport. Four independent nodes (three voters plus a learner)
transfer/install a graph-bearing compacted checkpoint to a lagging learner; metadata
digests converge, local fragments/counters remain independent, and learner restart
recovers. Equal/ahead/behind checkpoint recovery, corrupt full-history and checkpointed
store refusal, old-binary v2 refusal and ordinary namespace endpoint refusal are covered.
No production raw-key interface, daemon fixture switch or consensus mock is added.

Unit negative fixtures cover origin/root/anchor/parent/child absence, bad type hints,
missing/orphaned/conflicting aliases, canonical parents, directory hard links/cycles,
foreign origins, counts, missing/low/malformed counter authority, legitimate gaps,
reserved root-only state, unknown schemas/kinds and malformed/duplicate rows. Real
RocksDB tests reject invalid incoming graphs before any write and compare unchanged
digests; inject errors before/after actual sync writes; reopen verified complete states;
preserve node-local ed/ea; and prove generic HGFS transaction puts remain EINVAL.
Existing Stage 0 suites retain their process-crash, network-cut, durability-boundary,
checkpoint bounds and interrupted-install coverage.

Initial harness corrections (retained in evidence): the golden anchor must be tested
with its encoded cluster, the default DB directory is hive_kv, and HGFS fixture creation
must not bypass/relax the intentional generic transaction NUL-key fence. Their first
runs failed; corrected final runs above passed. Review also caught and fixed the new
live-check accidentally imposing checkpoint size caps on large no-HGFS Stage 0 stores.
No accepted S1-2A encoding was changed or validation weakened.

Fresh normal/current focused builds were warning-free; the full sanitizer EC build
retains the existing shared-logger/FORTIFY null-format compiler warnings. No runtime
sanitizer diagnostics occurred.
Installed shared libraries are real/prebuilt and not sanitizer-instrumented. Tests do
not qualify native ISA-L, hardware power-loss durability, hostile-peer transport hardening
or scalability beyond existing checkpoint bounds. No missing prerequisite is skipped.

Evidence is in `/tmp/hivefs-s1-2b-kzw80wpa/`: final codec/graph/recovery logs,
`stage0-normal-final/`, `stage0-asan-final/`, actual Stage 0 baseline binary digest,
mutation audit and preservation snapshots. A checksummed durable copy is retained
outside Git under `hiveFS-development-archive/stage1/s1-2b-<commit>-<UTC>/`.
Generated binaries, databases and source archive are excluded from that copy/commit.
Original status has 22 entries (16 existing files hashed, six absent paths); all
remain unchanged. Main/history/tags/remotes are preserved, with only the authorized
local development branch advancing.

## Remaining decisions and stop boundary

Before S1-3A: review exact atomic volume/root/anchor bootstrap and ownership/trust
semantics; add typed HGFS staging (generic NUL-key writes remain blocked), deterministic
command/results and an old-binary-refused compatibility gate; verify creation durability,
concurrency/failover/replay. No allocation or volume existence is inferred from legacy
IDs. Before S1-4A: approve checked count mutation/client limits, parent/root protection,
attribute policy and empty-object create behavior. POSIX reported directory nlink,
zero-link retention/open pins, foreign references/junctions/views, nonempty content,
other types and final deletion/GC remain unresolved/deferred, explicitly unsupported.

Namespace writers/APIs, migration and production remain disabled. S1-2B only advances
the local stage1-development branch; original working files, main, historical branches,
tags and remote refs remain unchanged; no upstream/publication. Verification evidence
is archived outside Git. **Stop for review; do not begin S1-3A.**
