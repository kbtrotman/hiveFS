# Stage 0 Commit 8 results

Base: `bc2a3fdf`. Stop boundary: Commit 8 only; Commit 9 has not started.
The resulting commit hash is reported in the completion message and Git history.

## Allocation inventory, reuse and organization

[ALLOCATION.md](ALLOCATION.md) contains the before-change inventory: owners, widths,
scopes, persistence/concurrency/recovery, callers and reuse decisions for generic
transaction counters, next_id_counter, supplied logical volume IDs, legacy inode
metadata, client-local inode/VFS/cache allocation, physical fragment handles/counters
and hash/object helpers. No enabled managed volume-creation allocator was found.
The local inode allocator has no explicit global allocator lock in that function;
it is not evidence of backend uniqueness. Existing mechanisms were not replaced.

`hive_guard_allocation.c/.h` owns logical scope policy, typed name construction,
reservation staging and result encoding. It reuses `hg_meta_txn_reserve_counter`,
the existing metadata lock, synchronous batch commit, actual Raft application,
receipts/results and checkpoint engine. No separate database, consensus, counter
commit or locking scheme was added.

Shared control-record validation remains in `hive_guard_txn.c`. Existing HGCT values
and transaction-control keys are reused. Snapshot validation invokes that same
validator. Administrative JSON dispatch was extracted, without changing supported
operations, into `hive_guard_control.c` with an internal bounded interface. Transport,
node startup, socket ownership and lifecycle remain in `hive_guard_development.c`.
This practical link boundary permits a separately linked test interface; production
code has no allocation RPC or runtime test switch. No unrelated subsystem relocation
or broad refactoring was performed.

## Representation, ownership and reserved values

A typed counter name is exactly 24 explicit bytes:

```text
HGAC (4) | schema u16 BE=1 | kind u8 | reserved u8=0 |
cluster_id u64 BE | origin_volume_id u64 BE
```

Kind 1 is cluster-scoped volume allocation and requires origin_volume_id=0. Kind 2
is inode allocation scoped by originating volume and requires nonzero origin. Names
are placed in existing NUL HGTX v1 COUNTER keys with BE u16 name length (33-byte key).
Existing HGCT v1 values remain 32 bytes: magic/version/reserved plus BE u64 minimum,
maximum and last-reserved high-water. Generic non-HGAC counter names stay compatible.
Malformed reserved HGAC names, unsupported schemas, wrong policy, cluster, kind or
origin reject; they are never silently treated as generic names.

- Volume IDs reserve 0 for the client cache; new logical reservations begin at 1.
- Inode IDs reserve 0..11, including existing root 11; new reservations begin at 12.
  Existing named special inodes 1..9 and the unused gap at 10 are preserved.
- Missing counter means conceptual high-water minimum-1. First successful reservation
  creates the record; no reset or initialized-zero counter is written.
- Positive u64 counts reserve one contiguous inclusive range, bounded by remaining
  capacity through UINT64_MAX. No per-ID records or objects are generated. Counts
  and results remain unsigned even above INT64_MAX.
- No wraparound, partial grants, free-list reuse or deletion-driven counter decrement.
  Exhaustion is durable deterministic outcome 4; policy conflict is outcome 5.

Counter scope does not establish a volume's existence or ownership. Future namespace
commands must validate those and compose allocation/object/dentry updates atomically.
The intended inode identity remains the pair of originating volume and inode u64s;
local VFS IDs and 256-bit CAS identities stay independent. No inode UUID layer was
introduced. Different volumes can allocate identical numeric inode IDs.

Cluster-scoped volume IDs are unique within one governed allocation domain, not
across independent clusters that may each start at 1. Global-tree federation/import
requires an explicit volume-ownership and collision/migration contract. No legacy,
random or externally supplied volume ID is assumed globally collision-free.

## Atomic transactions, internal command and replay

`hg_allocation_reserve(tx, scope, count, range)` stages in the caller's transaction.
Its range is provisional until the complete sync-WAL WriteBatch commits. Future create
must include inode, dentry, related metadata, result, idempotency and actual applied
position in that same transaction. Later precondition failures drop all staged writes,
including counters. Negative errors require abort/fail-stop. No complete inode creation
or temporary inode format was introduced.

New HGRC v1 **opcode 55 RESERVE_IDS_INTERNAL** explicitly encodes BE request length,
request bytes, cluster u64, kind u8, origin volume u64 and count u64. All previous
opcode/envelope layouts are unchanged. This internal command supports durable range
reservations; it is not a public namespace creation operation.

Successful result is **HGAR v1**, 24 bytes: magic, BE version/reserved, first u64 and
count u64. Allocation request identity uses `ac + cluster_id:u64 BE`, shared across
allocation types and volumes. Canonical complete command bytes are fingerprinted.
Changed allocation parameters with the same request ID produce outcome 6. Retry and
replay return the original range without incrementing. Settings retain their separate
gs idempotency domain.

Real committed Raft commands reach the unchanged production FSM and transaction
engine. The counter, result, request, receipt and actual term/index are persisted
atomically. Successful client results require durable RocksDB application and real
Raft callback completion. Uncertain writes keep the existing quarantine/fail-stop
and verified recovery behavior. Timeouts/leadership loss are unknown outcomes; retry
the same identity and parameters, not a new request based on assumed rollback.

Normal daemon JSON rejects allocation_fixture, allocate_inode, allocate_volume and
reserve_ids. The test-only bridge is linked from tests/ and wraps only dispatch to
submit the internal command. It does not replace production staging, FSM, consensus
or persistence. Opaque representative inode/dentry-labelled pairs are tested directly
against real RocksDB transactions, not through an invented namespace operation.

## Checkpoints, recovery and legacy compatibility

Authoritative typed counters use existing replicated control records and are included
in unchanged HGRS v1 snapshots. Shared validation checks name/schema/scope/policy;
checkpoint classification checks cluster identity. Startup performs a read-only typed
counter scope check before starting Raft. Snapshot installation requires all existing
counter policies to match and high-water marks to be at least the local values.

When a later local RocksDB state is retained instead of restoring an older checkpoint,
recovery also checks that its high-water marks have not fallen below the checkpoint.
Receipt-prefix matching alone does not certify counters. Tests inject lower values
and verify refusal for both replacement and skipped-restore paths.

Requests/results/receipts are retained without expiration, so compaction and snapshot
installation cannot justify reusing reserved IDs. Lagging voter/learner tests recover
original ranges, then allocate strictly above the saved high-water through failover.
Node-local ed bytes and ea counters remain excluded/unchanged and continue their own
physical allocations. No allocation-specific snapshot system was added.

Legacy next_id_counter decimal text and inode/SQL/cache metadata remain unadopted.
A populated legacy store cannot be initialized as managed metadata. Adoption needs
an explicit inventory of occupied/reserved IDs and outstanding ranges, a proven
high-water, preserved originating identities/aliases, controlled compatibility and
separate approval. No automatic migration, reset, truncation or format reinterpretation
was performed.

## Executed tests and build results

| Command/check | Actual result |
| --- | --- |
| Clean `make -C hive/guard -j4` | Full build succeeded without warnings/errors |
| `bash hive/guard/tests/run_allocation_tests.sh` | Real RocksDB unit suite plus all 11 real-process allocation integration tests passed |
| `SANITIZE=1 bash hive/guard/tests/run_allocation_tests.sh` | Same unit/mode fixtures and 11 integration cases passed with ASan/UBSan; no sanitizer/leak reports |
| `bash hive/guard/tests/run_snapshot_tests.sh` | Snapshot-store C checks and all 9 checkpoint/recovery regressions passed after the final counter recovery change |
| `bash hive/guard/tests/run_cluster_tests.sh` | All 11 existing multi-node regressions passed |
| `bash hive/guard/tests/run_raft_integration_tests.sh` | All 7 existing development regressions passed |
| `bash hive/guard/tests/run_metadata_routing_tests.sh` | All 10 routing cases, C mutation fences and raw SQL/KV/opcode/table accounting passed |
| `make -C hive/guard test-config test-raft-codec test-metadata-txn` | Configuration C/20 CLI cases, all 36 codec vectors/dispatch/legacy checks, and real RocksDB transaction tests passed |
| `SANITIZE=1 bash hive/guard/tests/run_raft_codec_tests.sh` | All 36 vectors/native-packed comparisons, malformed allocation fields, fuzz/truncation, dispatch and legacy byte checks passed |
| `bash hive/guard/tests/run_erasure_code_tests.sh` | Existing EC/placement/allocation/transport cases passed with EC enabled and disabled |
| `git diff --check`; original-file SHA-256 comparison | Passed; all 28 pre-existing uncommitted files unchanged |

Allocation C tests verify actual BE u64 record bytes, independent scopes, reserved
values, huge unsigned values, exhaustion, successful representative multi-key pairs,
failed preconditions/abort without partial counter advancement, strict typed policy/
cluster checks, lower-counter snapshot refusal, reopen and legacy preservation.
The same exact record dumps compare equal under development, cluster-test and
production-mode environment fixtures; production runtime itself stays disabled.

The 11 real-process integration cases cover:

1. Twenty-four concurrent range reservations in one volume and 32 requests across
   four volumes; no overlap within a scope and identical authoritative replica digests.
2. Leader termination/replacement, original request results and continued allocation,
   recovery of the old member, then all-node restart.
3. Learner snapshot installation after compaction, including SIGKILL before install,
   durable counter/result recovery, continued allocation and later leader replacement.
4. Isolated former leader cannot acknowledge a successful allocation without quorum;
   majority commits its actual result, heals and rejects conflicting request reuse.
5. Voting follower snapshot installation after compaction, high-water preservation
   and continued majority commitment in the four-storage/three-voter topology.
6. Leader and follower RocksDB errors before/after real persistence: exit 74, no leader
   success on failed application, committed command recovery and no double increment.
7. Conflicting request IDs cannot allocate in another scope or advance the original.
8. Volume/inode exhaustion through UINT64_MAX; invalid kind/origin/count rejected
   without metadata mutation; exhaustion and original results survive restart.
9. Actual normal daemon rejects every test/logical allocation endpoint name.
10. Volume/inode scope independence, range replay, parameter conflicts, unsigned
    values above INT64_MAX, SIGKILL restart and continued allocation.
11. Development process kills before/after RocksDB and uncertain write outcomes:
    committed ranges recover once and subsequent reservations start above them.

All allocation integration uses real installed libraft 0.22.1 and RocksDB. Test bridge
exposure is separate, while codec/FSM/allocator/transactions are production code.
The normal-endpoint rejection case deliberately launches the actual normal executable.
ASan/UBSan instrument repository test-guard code; installed shared libraries are
prebuilt. Local networking/sanitizer tests ran with socket/ptrace facilities permitted.
Crash injection is armed only after readiness, so startup replay is not accidentally
targeted by a later-operation fault. All final runs above passed. Logs/baseline evidence are under
`/tmp/hivefs-stage0-commit8-9dhzxvlg`. These are process-crash/injected-I/O checks,
not arbitrary hardware power-cut/media-failure guarantees.

## Upgrade, remaining work and production-readiness concerns

HGRP is now **v4**. Earlier peers cannot apply opcode 55 or enforce typed scope policy.
Real peer compatibility tests reject versions 1/2/3. Upgrade all members together,
using existing stores/bindings/manifest and restarting without initialize/prepare.
Old opcode/control/counter/snapshot layouts remain unchanged; old executables are
unsupported after new commands are committed. No automatic existing-store migration.

Outstanding production-readiness work explicitly retains all Commit 7 limitations:
32 MiB and 131072-record checkpoint limits, indefinite request/receipt history,
synchronous Raft-loop export, complete-buffer libraft snapshots, and bounded-memory
transfer/installation scalability. No limits were raised, validation relaxed or
history pruned. Namespace/volume existence/ownership and allocator authorization,
atomic root/volume creation, legacy adoption and cross-cluster volume uniqueness
remain separate contracts. Large numeric reservations permanently consume IDs;
future public create APIs will need their own appropriate request/range policy.

Existing inode/directory structures, local inode allocation, Hi-Command and Linux VFS
are unchanged. CAS/hash/object IDs, placement and EC are unchanged. Physical counters
remain local and isolated. Namespace create/delete/rename, content publication,
filesystem snapshots, SQL adoption, dynamic membership, production startup and
physical/version reclamation remain disabled.

## Files modified

- `hive/guard/ALLOCATION.md`
- `hive/guard/CHECKPOINTS.md`
- `hive/guard/CLUSTER_TEST.md`
- `hive/guard/COMMIT8_RESULTS.md`
- `hive/guard/METADATA_ROUTING.md`
- `hive/guard/METADATA_TRANSACTIONS.md`
- `hive/guard/MUTATION_INVENTORY.md`
- `hive/guard/Makefile`
- `hive/guard/RAFT_COMMAND_FORMAT.md`
- `hive/guard/hive_guard_allocation.c`
- `hive/guard/hive_guard_allocation.h`
- `hive/guard/hive_guard_consensus.c`
- `hive/guard/hive_guard_control.c`
- `hive/guard/hive_guard_control_internal.h`
- `hive/guard/hive_guard_development.c`
- `hive/guard/hive_guard_metadata.c`
- `hive/guard/hive_guard_mutations.def`
- `hive/guard/hive_guard_raft.h`
- `hive/guard/hive_guard_raft_codec.c`
- `hive/guard/hive_guard_raft_opcodes.def`
- `hive/guard/hive_guard_raft_transport.c`
- `hive/guard/hive_guard_snapshot_store.c`
- `hive/guard/hive_guard_txn.c`
- `hive/guard/hive_guard_txn.h`
- `hive/guard/hive_guard_txn_internal.h`
- `hive/guard/tests/README.md`
- `hive/guard/tests/allocation_integration_bridge.c`
- `hive/guard/tests/raft_command_samples.h`
- `hive/guard/tests/run_allocation_tests.sh`
- `hive/guard/tests/run_allocation_unit_tests.sh`
- `hive/guard/tests/run_metadata_txn_tests.sh`
- `hive/guard/tests/run_raft_codec_tests.sh`
- `hive/guard/tests/run_raft_integration_tests.sh`
- `hive/guard/tests/run_snapshot_store_tests.sh`
- `hive/guard/tests/test_allocation.c`
- `hive/guard/tests/test_allocation_integration.py`
- `hive/guard/tests/test_metadata_routing.py`
- `hive/guard/tests/test_mutation_fences.c`
- `hive/guard/tests/test_raft_codec.c`
- `hive/guard/tests/test_raft_dispatch.c`
- `hive/guard/tests/test_raft_snapshots.py`

All listed files belong to Commit 8. All 28 pre-existing uncommitted files are
excluded from staging and verified against the initial byte hashes. Stop for review
after this commit; do not begin Commit 9.
