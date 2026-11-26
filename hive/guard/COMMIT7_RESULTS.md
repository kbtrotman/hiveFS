# Stage 0 Commit 7 results

Base: `dbff18b3`. Stop boundary: Commit 7 only; Commit 8 has not started.
The resulting commit hash is supplied in the completion message and Git history.

## Existing code review, reuse and organization

[CHECKPOINTS.md](CHECKPOINTS.md) records the before-implementation inventory and
reuse decisions for SQL capture/markers/dump/restore, historical join transfer,
checksum/path/sidecar validation, initialization/join orchestration and filesystem
snapshot/version scaffolding. Existing SQL and join functions remain unchanged and
disabled; they cannot serve as the authoritative RocksDB checkpoint implementation.
No filesystem snapshot feature or SQL ownership transfer is enabled.

The implementation extends the existing libraft FSM snapshot/restore and load seams.
It reuses installed C libraft 0.22.1 native snapshot persistence/transfer/compaction,
the existing RocksDB handle/metadata mutex, transaction-control decoders, codec,
receipts, membership/configuration and store binding validation. There is no second
consensus engine, metadata database or snapshot transfer protocol.

New functional modules:

- `hive_guard_snapshot_store.c/.h`: portable record format, key classification,
  consistent capture, strict validation, prefix checks and atomic store replacement.
- `hive_guard_raft_snapshot.c/.h`: FSM callbacks, actual Raft checkpoint positions,
  configuration validation, native persistence lifecycle and checkpoint requests.
- `hive_guard_txn_internal.h`: shared transaction-control validation implemented
  beside the existing HGTR/HGAP/counter decoders in `hive_guard_txn.c`.

The consensus adapter retains startup/identity/recovery orchestration and validates
retained commands using the same typed handler and real term/index receipts. Existing
initialization, physical storage, SQL/join and filesystem snapshot code was not moved
for aesthetic consistency. Membership checks now share one implementation between
full-history recovery and checkpoint validation.

## Format, ownership and consistency

HGRS v1 uses an explicit 88-byte header: magic/version/reserved, BE cluster u64,
actual checkpoint term/index u64s, actual last metadata command term/index u64s,
record count/payload length u32s and the 32-byte group digest. Ordered records have
BE key/value u32 lengths followed by their bytes. A trailing SHA-256 covers the
complete header/payload. The exact offsets and limits are documented in CHECKPOINTS.

Limits are 32 MiB total, 131072 records, 1024-byte keys and 1 MiB replicated values.
Zero/overflowing checkpoint positions, inconsistent positions, unsupported versions,
unknown prefixes, duplicate/noncanonical ordering, malformed/truncated records,
invalid control chains/counters, integrity and cluster/group mismatches reject.
No raw C structures are serialized. Native libraft also persists and validates its
own outer term/index and committed membership/configuration index.

Replicated: validated gs/HGSV settings and all v1 transaction manifest/applied,
request/result, receipt and generic allocation-counter records. Node-local ed bytes
and ea allocation counters are excluded only with valid record shapes. All existing
legacy prefixes are classified in CHECKPOINTS; their unadopted or ambiguous ownership
causes capture/installation refusal. Unknown records are never silently copied or
discarded. Store bindings, local failure counts, credentials, paths, WBL/MCL and
transport state are not part of the portable record set.

Capture pins a RocksDB sequence under the metadata lock, then exports after releasing
the lock. The snapshot and its metadata position therefore refer to the same atomic
committed sequence. The actual Raft checkpoint can include later barriers without
inventing or advancing a metadata mutation index. All modes use the same implementation.
Production runtime remains disabled.

## Durability, compaction and recovery

The real libraft UV backend writes/fsyncs temporary data/configuration artifacts,
publishes both, fsyncs the Raft directory, then reclaims eligible old segments and
syncs again. Only successful native persistence allows in-memory compaction and
snapshot completion. Its latest two snapshots and required trailing/suffix segments
are managed by libraft. No independent manual deletion or compaction system is added.

Automatic threshold: 128 committed entries; trailing retention: 16 entries. Leaders
and followers checkpoint through the same lifecycle. New uid-only `raft_checkpoint`
commits a real leader barrier, requests capture and returns `checkpoint_requested`.
This is not a durable-completion claim: poll `raft_status.snapshot_index` until it
reaches the returned barrier index. `snapshot_term` is also diagnostic status.

Installation validates the complete snapshot before authoritative writes. All local
committed requests/receipts must be a prefix of the incoming history. One synchronous,
WAL-enabled RocksDB WriteBatch deletes/replaces only replicated records. Local bytes,
counters and binding files are preserved. On an uncertain RocksDB error, quarantine
and fail-stop (74) before successful FSM return; the persisted Raft snapshot is kept
for verified replay/recovery. No failed installation exposes a mixture of record sets.

Startup checks bindings, the complete local control chain, checkpoint/outer membership,
and retained log commands/receipts before readiness. A later valid local RocksDB state
is checked against the checkpoint prefix and retained history, not rolled back. A node
killed before installation restores from the checkpoint; one killed after persistence
verifies the already installed state. Retained commands replay with original results.
Missing/corrupt required artifacts or irreconcilable histories refuse startup without
rebootstrap, store recreation or migration. Previous application-failure positions
inside compacted history require exact matching checkpoint receipts.

All idempotency results and receipts are retained indefinitely, including conflicting
request reuse and counter state. Log compaction is not receipt expiration. Replayed
requests cannot allocate or apply twice; original results survive restore and failover.

Installed libraft 0.22.1 has lifecycle hazards for overlapping capture/install and
unowned duplicate install buffers. The receive adapter explicitly releases/defer-drops
such overlapping messages; the real leader retries normally. The ASan-discovered
buffer leak was corrected through this ownership guard, with no library replacement,
suppression, simulated quorum or custom election/replication implementation.

## Executed verification

| Command/check | Actual result |
| --- | --- |
| `make -C hive/guard -j4` | Full guard builds succeeded; no warnings/errors in final build |
| `bash hive/guard/tests/run_snapshot_tests.sh` | Real RocksDB C suite and all 9 real-process integration tests passed (39.260 seconds for Python cases) |
| `SANITIZE=1 bash hive/guard/tests/run_snapshot_tests.sh` | Same C suite and all 9 integration cases passed under ASan/UBSan (37.679 seconds for Python cases), without leak/runtime reports |
| `bash hive/guard/tests/run_cluster_tests.sh` | All 11 existing multi-node regressions passed |
| `bash hive/guard/tests/run_raft_integration_tests.sh` | All 7 existing single-node development regressions passed |
| `bash hive/guard/tests/run_metadata_routing_tests.sh` | All 10 routing regressions, C write fences and raw SQL/KV/opcode/table accounting passed |
| `make -C hive/guard test-config test-raft-codec test-metadata-txn` | Configuration C/20 CLI cases, all 35 opcode vectors/dispatch/legacy-byte checks, and real RocksDB transaction tests passed |
| `bash hive/guard/tests/run_erasure_code_tests.sh` | Existing EC/placement/allocation/transport cases passed with EC enabled and disabled |
| `git diff --check`; original-file SHA-256 comparison | Passed; all 28 pre-existing uncommitted files preserved |

The nine integration cases test:

1. Four storage processes, three voters plus one learner: leader/follower checkpoints,
   learner installation after compaction, physical isolation, leader replacement,
   idempotent/conflicting retries and all-node restart.
2. A lagging voting follower installs a checkpoint while two surviving voters maintain
   actual majority commitment; continued writes and replication succeed afterward.
3. Real TCP refusal of old HGRP v1/v2 peers, with filesystem snapshot API still disabled.
4. Partial real snapshot-transfer cut/retry; kills immediately before/after atomic
   installation; RocksDB errors before/after actual persistence; verified restart;
   unchanged node-specific fragment payloads and consecutive local allocation counters.
5. Checkpoint/restart with no metadata commands (metadata position zero, later barrier
   checkpoint), followed by successful new metadata writes.
6. Corrupted checkpoint refusal, restoration of the original artifact and verification
   that logical authoritative metadata remained unchanged.
7. Eight actual crash phases: before capture, after capture, before native persistence,
   after durable disk persistence/before in-memory compaction, after compaction,
   partial native temporary-file write, and before/after native segment unlink.
8. Removal of required checkpoint artifacts after native segment reclamation refuses
   restart without rebootstrap or automatic store repair.
9. Snapshot/restart, exact original results, conflicting request reuse, later retained
   commands, SIGKILL restart and continued application.

The C suite checks deterministic byte equality, every truncated prefix, corrupted
bytes, resealed malformed controls/order/lengths/version/overflow, unknown and legacy
prefixes, cluster/group mismatch, full atomic installation, uncertain outcomes/reopen,
counter/idempotency replay, stale snapshot refusal, local physical isolation and
concurrent pinned exports with matching metadata position and paired settings.

Tests run real libraft and RocksDB. Link-time fault objects kill real processes and
interpose native libuv temporary writes/segment removal; no daemon fault switches or
simulated snapshot/consensus implementation exists. Local socket and sanitizer runs
used permissions unavailable in the restricted sandbox. The initial EC listener
attempt was blocked by sandbox sockets and passed when rerun with sockets permitted.
Installed shared libraries are real prebuilt libraries; repository code is instrumented.
Process-crash/injected-I/O tests are not arbitrary hardware power-cut guarantees.
Logs and before-edit hashes are in `/tmp/hivefs-stage0-commit7-_qje47ao`.

## Compatibility and remaining limitations

- HGRP is now **v3**. Stop/upgrade all cluster members together and restart using the
  same stores, bindings and group manifest. Never initialize/prepare again. Old
  executable downgrade after compaction is unsupported. No RocksDB record/command
  schema, inode/volume identity or physical fragment protocol was changed.
- All request/result/receipt history remains, so metadata can outgrow the 32 MiB cap.
  At that point checkpoint creation refuses without further compaction. Proven pruning
  or a larger streaming format requires separate review.
- The legacy libraft FSM ultimately requires complete buffers; export is bounded and
  releases the metadata lock, but runs synchronously on the Raft event loop. Native
  transport allocates its complete payload before application-level HGRS validation.
  Cluster-test remains for provisioned networks, not hostile authenticated-free peers.
- Persistent native allocation I/O may retry/stall; no timeout is converted into
  durable completion or rollback. Snapshot errors stop the process rather than
  performing unproven in-process repair. No new supervisor policy is installed.
- Native artifacts are in `raft_dir`; `snapshot_dir` remains independently reserved
  for its existing responsibility. No unsafe redundant checkpoint mirror is added.
- Lost/corrupt stores need separately reviewed operator recovery. This is not new-node
  adoption, dynamic join/membership or an automatic production migration tool.
- Filesystem snapshots/retention, namespace/content publication, SQL adoption,
  production startup, inode allocation conversion and physical/version reclamation
  remain disabled. CAS, placement, EC, Hi-Command and Linux VFS are unchanged.

## Files modified

- `hive/guard/CHECKPOINTS.md`
- `hive/guard/CLUSTER_TEST.md`
- `hive/guard/COMMIT7_RESULTS.md`
- `hive/guard/METADATA_ROUTING.md`
- `hive/guard/METADATA_TRANSACTIONS.md`
- `hive/guard/Makefile`
- `hive/guard/REAL_RAFT.md`
- `hive/guard/hive_guard_consensus.c`
- `hive/guard/hive_guard_consensus.h`
- `hive/guard/hive_guard_development.c`
- `hive/guard/hive_guard_raft_snapshot.c`
- `hive/guard/hive_guard_raft_snapshot.h`
- `hive/guard/hive_guard_raft_transport.c`
- `hive/guard/hive_guard_snapshot_store.c`
- `hive/guard/hive_guard_snapshot_store.h`
- `hive/guard/hive_guard_txn.c`
- `hive/guard/hive_guard_txn_internal.h`
- `hive/guard/tests/README.md`
- `hive/guard/tests/raft_integration_faults.c`
- `hive/guard/tests/run_raft_integration_tests.sh`
- `hive/guard/tests/run_snapshot_store_tests.sh`
- `hive/guard/tests/run_snapshot_tests.sh`
- `hive/guard/tests/test_cluster_integration.py`
- `hive/guard/tests/test_metadata_routing.py`
- `hive/guard/tests/test_mutation_audit.py`
- `hive/guard/tests/test_raft_snapshots.py`
- `hive/guard/tests/test_snapshot_store.c`

All 28 pre-existing uncommitted files are excluded from this commit and checked
byte-for-byte against the initial baseline. Stop for review after Commit 7.
