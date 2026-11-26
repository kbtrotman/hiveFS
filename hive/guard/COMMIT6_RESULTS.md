# Stage 0 Commit 6 results

Base: `ced9c9d4`. Review boundary: Commit 6 only; Commit 7 has not started.
The resulting commit hash is reported in the completion message and Git history.

## Delivered scope

The [pre-conversion inventory](MUTATION_INVENTORY.md) classifies authoritative,
derived, ephemeral and node-local mutation paths, including namespace/content,
SQL policy, sessions, leases, tokens, topology, snapshots, allocation, physical
storage, journals and external GUI/provisioning ownership. It records callers,
records, persistence, atomic boundaries, external effects, command support and
explicit enable/disable decisions. All 35 codec opcodes have a compile-checked
classification and disposition. The raw sink audit covers C SQL/KV persistence
and all tables declared in the SQL schema; external ORM ownership is documented.

The supported conversion is **guard-owned administrative settings only**. Existing
opcode 53 is routed through a typed deterministic module; new opcode 54 adds
bounded atomic conditional multi-key puts/deletes. No filesystem namespace operation,
content publication operation, SQL policy ownership transfer or SQL projection has
been implemented. The user's safeguard permits these explicit deferrals; tests of
those operations verify rejection rather than claiming successful implementation.

## Authoritative path and functions

`settings_request()` validates a maximum of four distinct edits and canonicalizes
key ordering. `hg_consensus_submit()` encodes the command and proposes it through
real libraft. Only committed entries reach FSM `apply()` with their actual term and
index. `hg_mutation_valid()`, `hg_mutation_begin()` and `hg_mutation_stage()` isolate
operation validation, idempotency scope and deterministic staging. All conditions
are checked against the prior state under the transaction serialization lock before
any writes are staged. No SQL, network calls, timestamps or random allocation occur
in this module.

One synchronous WAL-backed RocksDB WriteBatch persists all edits/deletions, the
deterministic result, idempotency receipt and actual applied position. Success still
requires libraft's successful application callback. Conflicts are durable outcomes;
storage errors retain Commit 4/5 fail-stop behavior (exit 74), retain committed logs
and recover by replay. Unknown client outcomes require the same request ID/content.
Opcode 53 and 54 share the existing cluster-scoped idempotency domain, preventing
cross-command conflicting reuse. Existing HGSV values, gs keys, transaction controls
and opcode-53 persisted bytes remain unchanged.

## Structures, codec and compatibility

New `RaftSettingEdit` and `RaftSettingsTxn` contain fixed bounds and explicit edit
kinds/conditions. Opcode **54 SETTINGS_TXN** retains the HGRC v1 envelope and carries
BE request length/request bytes, BE cluster u64, count u8, and sorted edits with
u8 action/condition and length-delimited key/value/expected strings. Unused fields,
duplicate/unsorted keys, invalid counts/enums/lengths and unsupported records reject.
The exact layout and JSON API are in [METADATA_ROUTING.md](METADATA_ROUTING.md).
No raw compiler layout is serialized.

Cluster-test **HGRP preface is now version 2**. Commit 5 peers lack opcode 54 and
must not join a group that can commit it. A real TCP compatibility test verifies
old-preface refusal. Stop and upgrade all members together, then restart with their
existing state/manifest and without initialization. Disk histories containing only
older supported commands remain readable. After opcode 54 is committed, downgrading
to code without that opcode is unsupported. No automatic data migration occurs.

## Disabled operations, SQL and physical data

A one-way managed-runtime fence is installed before Raft/listeners/workers. All
guard/common C SQL connection/query/commit/rollback calls pass through shared policy
wrappers. Unsupported async SQL enqueue, settings/security/token mutation helpers,
legacy socket/lease listeners, snapshot subprocess helpers, segmentation, MCL/map
publication, quota setters and rebalance entry points reject before side effects.
The MCL dispatch scaffold now returns EOPNOTSUPP rather than simulated success.
Existing managed-store direct RocksDB writer fences remain in effect. Only opcodes
53 and 54 are enabled; all other command classifications are explicitly disabled.

SQL is **not silently demoted to a cache**. `hive_api.settings` and legacy namespace,
placement, identity/security and GUI/control-plane tables retain their documented
unadopted ownership. Guard-admin gs settings do not activate those policies. No SQL
projection, outbox or reconciliation worker is enabled; requests for those operations
reject. Separate explicit bootstrap/provisioning still builds and retains its SQL
behavior. This process fence is not a global SQL ACL over standalone ORM/DBA tools.
No live MariaDB server or projection-recovery implementation was tested or claimed.

Data-only fragment testing and node-local ed/ea records remain available and outside
metadata consensus. Tests retain physical bytes through rejected publication and
failed metadata application/recovery. A send is not a durable receiver acknowledgment;
no authoritative content reference can be published through these disabled paths.
There is no new deletion, GC or candidate-orphan reclamation.

## Executed build and test results

| Command/check | Actual result |
| --- | --- |
| Clean `make -C hive/guard -j4` | Succeeded; no warnings/errors in final normal build |
| `make -C hive/bootstrap -j4` | Succeeded with shared SQL policy dependency; provisioning was not run |
| `make -C hive/guard test-metadata-routing` / routing runner | 10 real-process integration tests passed, plus C mutation-fence harness and static sink/opcode/table audit |
| `SANITIZE=1 bash hive/guard/tests/run_metadata_routing_tests.sh` | Same 10 integration tests and fence harness passed with ASan/UBSan |
| `make -C hive/guard test-cluster` / cluster runner | All 11 existing multi-node regression tests passed with the new peer preface |
| `bash hive/guard/tests/run_raft_integration_tests.sh` | All 7 existing single-node tests passed |
| `SANITIZE=1 bash hive/guard/tests/run_raft_integration_tests.sh` | Same 7 tests passed with ASan/UBSan |
| `make -C hive/guard test-config test-raft-codec test-metadata-txn` | Passed configuration, all 35 codec vectors/dispatch checks and real RocksDB transaction suite |
| `SANITIZE=1 bash hive/guard/tests/run_config_tests.sh` | C configuration tests and 20 executable CLI tests passed |
| `SANITIZE=1 bash hive/guard/tests/run_raft_codec_tests.sh` | Passed new batch bounds, malformed frames, deterministic/native-packed vectors, dispatch gates and legacy byte preservation |
| `SANITIZE=1 bash hive/guard/tests/run_metadata_txn_tests.sh` | Passed existing real RocksDB atomicity/replay/failure/recovery/concurrency/malformed-record tests |
| `bash hive/guard/tests/run_erasure_code_tests.sh` | Existing EC/placement/allocation/transport regression tests passed with EC enabled and disabled |
| Final targeted routing rejection test after clean build | Passed, including C fences and static audit |
| `git diff --check` and original-file SHA-256 comparison | Passed; all 28 original uncommitted files preserved |

The routing tests exercise atomic put/delete/preconditions, deterministic conflict
results and retries, replay after restart/leader change, competing conditional
requests, leader/follower write errors before/after actual persistence, repeated
persistent failures, committed-but-unapplied recovery, quorum loss, old peer refusal,
and physical-data retention. Replicas' authoritative digests/paired settings are
compared. Namespace/create/rename/content/SQL-reconciliation cases are explicit
negative tests, not functional filesystem tests. The C harness links real guard
objects and RocksDB; native SQL sentinels verify calls cannot escape the fence.

Network and sanitizer integration runs used local socket/ptrace permissions unavailable
inside the restricted sandbox. Repository code is instrumented; installed libraft,
RocksDB and other shared libraries are prebuilt. These process-crash/injected-error
tests do not establish arbitrary hardware power-loss or media-failure guarantees.
Logs and the before-edit hash/sink inventory were saved in
`/tmp/hivefs-stage0-commit6-p5wzr9gj` for this session.

## Remaining work and risks

- Namespace contract/schema work is required before create, roots, hard links,
  rename/move/unlink/rmdir and deletion: di collapses aliases and dp has incompatible
  dentry/pointer uses; inode fingerprints/refs and native metadata are not atomic.
- Content manifests, versions, dedupe/placement, reference lifetimes and durable
  fragment receipts require an agreed publication protocol. The SQL 16-byte hash
  declaration versus 32-byte C inputs is documented, not changed here.
- SQL ownership adoption requires explicit schemas and durable reconciliation, not
  best-effort dual writes. Security/session/lease fencing needs a failover contract.
- Independent provisioning/ORM SQL writes are outside the managed guard process and
  are not adopted into its supported authoritative metadata path.
- Mixed old/new cluster peer versions and executable downgrade after opcode 54 are
  unsupported. Full coordinated upgrade is required.
- Production, dynamic membership, snapshots/checkpoints, log compaction, history
  reclamation, migration, version reclamation and full legacy write routing remain
  unavailable. Retain all Raft history and transaction receipts.
- Volume/inode identity, allocation, CAS hashing/placement, EC algorithms, Hi-Command
  and Linux VFS have not been changed. Single-node development still passes its
  normal and sanitizer regression suites.

## Files modified

- `hive/bootstrap/Makefile`
- `hive/common/hive_common_sql.c`
- `hive/common/hive_common_sql.h`
- `hive/common/hive_common_sql_policy.c`
- `hive/common/hive_common_sql_policy.h`
- `hive/guard/CLUSTER_TEST.md`
- `hive/guard/COMMIT6_RESULTS.md`
- `hive/guard/METADATA_ROUTING.md`
- `hive/guard/MUTATION_INVENTORY.md`
- `hive/guard/Makefile`
- `hive/guard/RAFT_COMMAND_FORMAT.md`
- `hive/guard/REAL_RAFT.md`
- `hive/guard/hive_guard_auth.c`
- `hive/guard/hive_guard_consensus.c`
- `hive/guard/hive_guard_development.c`
- `hive/guard/hive_guard_leasing.c`
- `hive/guard/hive_guard_mcl.c`
- `hive/guard/hive_guard_meta.c`
- `hive/guard/hive_guard_metadata.c`
- `hive/guard/hive_guard_metadata.h`
- `hive/guard/hive_guard_mutations.def`
- `hive/guard/hive_guard_quota.c`
- `hive/guard/hive_guard_raft.h`
- `hive/guard/hive_guard_raft_codec.c`
- `hive/guard/hive_guard_raft_opcodes.def`
- `hive/guard/hive_guard_raft_transport.c`
- `hive/guard/hive_guard_rebalance.c`
- `hive/guard/hive_guard_segmentation.c`
- `hive/guard/hive_guard_sn_tcp.c`
- `hive/guard/hive_guard_sock.c`
- `hive/guard/hive_guard_sql.c`
- `hive/guard/hive_guard_stats.c`
- `hive/guard/tests/README.md`
- `hive/guard/tests/raft_command_samples.h`
- `hive/guard/tests/run_config_tests.sh`
- `hive/guard/tests/run_erasure_code_tests.sh`
- `hive/guard/tests/run_metadata_routing_tests.sh`
- `hive/guard/tests/run_raft_codec_tests.sh`
- `hive/guard/tests/run_raft_integration_tests.sh`
- `hive/guard/tests/test_cluster_integration.py`
- `hive/guard/tests/test_metadata_routing.py`
- `hive/guard/tests/test_mutation_audit.py`
- `hive/guard/tests/test_mutation_fences.c`
- `hive/guard/tests/test_raft_codec.c`
- `hive/guard/tests/test_raft_dispatch.c`

All listed files belong to this commit. The 28 pre-existing uncommitted files are
excluded from staging and checked byte-for-byte against the initial baseline.
Stop after this commit for review; do not begin Commit 7.
