# Typed authoritative metadata routing — Stage 0 Commit 6

The pre-conversion [mutation inventory](MUTATION_INVENTORY.md) is the scope boundary.
Commit 6 does not enable the legacy filesystem TCP server or claim a functional
namespace. The supported records are the existing guard-admin `gs`/`HGSV` settings,
separate from `hive_api.settings`, security policy, inode or CAS metadata. Other
operations remain explicitly blocked until their contracts can be implemented safely.

## Supported requests

The existing uid-only Unix socket framing remains BE u32 byte length plus one JSON
object, with a 4096-byte request limit. Opcode 53 `setting_put` is unchanged. New
`settings_txn` can edit at most four distinct guard-admin keys atomically:

```json
{
  "op": "settings_txn",
  "request_id": "stable-config-request-1",
  "edits": [
    {"key": "profile.old", "action": "delete", "expect": "value", "expected": "old"},
    {"key": "profile.new", "action": "put", "value": "new", "expect": "absent"}
  ]
}
```

Each action is `put` (requires `value`) or `delete` (forbids `value`). Each explicit
condition is `any`, `absent`, `exists`, or `value`; the last requires `expected`,
and all others forbid it. Empty strings are valid setting values. Existing key/value
limits are 63/255 bytes and request IDs are 1..128 bytes. Unknown properties, duplicate
keys, malformed enums/types, unused fields, empty/oversized batches and invalid keys
are rejected before proposal. The frontend sorts by key before encoding, so retrying
with the same independent edits in another JSON order has the same fingerprint.

This is not a raw KV API. A name such as `iw` is still a setting beneath the fixed
`gs + cluster` key namespace. It cannot address an inode, physical fragment, transaction
control, manifest, placement or allocation record. There is no implicit SQL policy
activation: writing a guard-admin key does not change the GUI/SQL settings table.

The response retains `status`, durable `outcome`, actual log `index`, `original_index`,
`replayed`, and original result `value`. For opcode 54, a successful result value is
the ASCII count of applied edits (1..4). Both status and outcome must be zero for
mutation success. Expected conflicts persist as deterministic outcomes (1 required
record missing, 2 required absence failed, 3 expected value mismatch, 6 request ID
reused with a different command). A failed precondition changes none of the settings,
but atomically records its result/idempotency/applied controls. Retrying that request
returns the original conflict even if the state has since changed.

Timeout/leadership loss remains an unknown outcome, not rollback. Retry the same ID
and contents. Opcode 53 and 54 share the same existing idempotency scope, preventing
conflicting reuse across command families. Reads retain the current leader/barrier
contract; local diagnostics are explicitly potentially stale.

## Deterministic application and transaction boundary

```text
request -> strict typed validation -> canonical HGRC -> real Raft majority commit
        -> FSM(actual term/index) -> typed metadata staging
        -> one synchronous RocksDB WriteBatch -> Raft apply callback -> response
```

`hive_guard_metadata.c` centralizes validation, classification, identity derivation
and staging for both supported commands. It does not expose a direct-apply service
or commit API. The consensus adapter remains the only production caller committing
state-machine transactions. The command registry has an explicit classification
and enable/disable disposition for every opcode; adding an unclassified opcode
fails compilation/tests. Codec support never implies mutation support.

All batch conditions are evaluated against the same prior metadata state while the
transaction engine holds its serialization lock. Only after every condition succeeds
are puts/deletes staged. New values retain the existing HGSV v1 byte representation.
A malformed stored record or staging/storage error is an error, not a business success.
The complete set of edits, deterministic result, idempotency record, receipt and
actual applied position share the existing synchronous-WAL atomic commit. No random
value, current time, SQL query, network request or physical write participates in
metadata staging. Allocation and inode identity conversion are not introduced.

## Command and peer compatibility

Opcode **54 SETTINGS_TXN**, HGRC envelope version **1**, has this payload:

```text
request_length: u16 BE (1..128)
request: request_length bytes
cluster_id: u64 BE
edit_count: u8 (1..4)
for each edit, in strictly increasing bytewise key order:
    action: u8 (1 put, 2 delete)
    condition: u8 (0 any, 1 absent, 2 expected value, 3 exists)
    key: T64
    value: T256             only for put
    expected: T256          only for condition 2
```

Tn is BE u16 length plus non-NUL bytes, bounded to n-1. Noncanonical ordering,
duplicates and unused native fields are rejected; integer widths and bounds do not
depend on C layout. Existing HGRC commands, transaction records, `gs` keys and HGSV
values are unchanged. The prior zero transport padding rule remains in force.

Commit 6 introduced **HGRP preface version 2** with the same 40-byte framing
and manifest digest. Version 1 peers cannot apply opcode 54 and are rejected before
Raft message delivery; they are not allowed to vote/persist commands they cannot
interpret. Stop/upgrade all members together using their existing state and manifest;
restart without --initialize. Mixed Commit 5/6 cluster operation is unsupported.
Commit 7 now requires v3 for checkpoint support; see [CHECKPOINTS.md](CHECKPOINTS.md).
Old on-disk opcode-53 histories and binding/control records remain readable. Once
opcode 54 is committed, an older executable cannot safely recover that history and
must reject it. There is no automatic migration, genesis replacement or production
rollout. The version mismatch is exercised on a real peer connection in the tests.

## Unsupported paths and SQL fencing

`hifs_sql_disable_runtime()` installs a one-way process fence before a managed guard
starts Raft, listeners, or legacy workers. Every guard/common C query/connection/
commit/rollback call goes through the shared policy wrappers. SQL mutation helpers
and asynchronous enqueue paths reject before reporting success. SQL is never called
from the typed FSM. There is no best-effort SQL write after a successful metadata
mutation and no second source of truth pretending to be a projection.

Legacy lease listeners/apply functions, old control sockets, join/token/certificate
mutation helpers, SQL dump/restore snapshots, segmentation submission, MCL publication,
map commit/coalescing, quota setters and rebalance entry points reject in this managed
runtime before side effects. Ordinary data-only fragment handling stays available.
The MCL cluster-dispatch scaffold itself now returns EOPNOTSUPP instead of simulated
success, even outside the runtime fence. All legacy RocksDB authoritative writers
retain the existing managed-store EROFS barrier, including before recovery completes.

The shared SQL fence defaults off for the **separate explicit bootstrap/provisioning
process**; its build includes the shared policy dependency. Existing GUI/account/
notification/SQL ownership is not transferred or deleted. The policy is not a global
MariaDB ACL, nor a promise to intercept another process's ORM/DBA writes. Those legacy
SQL domains cannot mutate managed RocksDB or supply authority to its enabled operations.
The old GUI per-field helper plus ORM save is not enabled as a gs projection.

SQL projection failure/reconciliation is therefore **unsupported and explicitly
rejected**, not an implemented feature with simulated tests. Before adopting any
projection, a future change needs a correct primary record schema, transactionally
durable retry/outbox state and an actual reconciliation worker. SQL security policy,
namespace rows and placement rows are not silently treated as disposable caches.

## Physical storage and remaining filesystem work

Fragment bytes and counters remain node-local. The current stripe sender lacks a
receiver durability receipt, and existing placement/manifest/version/retention
relationships are incomplete. Consequently all content publication requests remain
unsupported. A local send/fetch does not authorize publishing a durable content
reference. Existing `ed` fragment IDs/bytes and `ea` allocation state are retained;
failed/unknown metadata outcomes do not trigger physical deletion. There is no GC
or orphan reclamation. These retained records are candidate-orphan evidence, not
proof that any fragment may safely be removed.

Inode/dentry creation, hard links, rename, move, unlink/rmdir, root initialization,
file manifests/versions/CAS references, distributed lease/security/session ownership,
rebalance publication, snapshot/retention and legacy SQL policy activation remain
blocked. Specific blockers and all entry points are listed in the inventory. No
inode format, 64+64 identity conversion, Hi-Command, Linux VFS, CAS hashing, placement
algorithm or erasure coding is changed to make a temporary namespace work.

## Verification

```sh
make -C hive/guard
make -C hive/guard test-metadata-routing
SANITIZE=1 bash hive/guard/tests/run_metadata_routing_tests.sh
make -C hive/guard test-raft-integration test-cluster
```

The routing suite uses real independent libraft/RocksDB processes for supported
operations. It checks multi-key put/delete/precondition atomicity, concurrency,
replay and ID conflicts, leader/follower failures, committed-unapplied recovery,
quorum loss, physical-data retention, and old-peer rejection. Negative namespace,
rename/publication and SQL-reconciliation cases verify EOPNOTSUPP and no metadata
change; they do not claim those operations are implemented. A C harness checks
managed direct-writer and side-effect fences with real RocksDB and SQL sentinels,
without contacting a MariaDB server. A static check accounts for every raw SQL/KV
sink, every command disposition and every table declared in the schema file.

## Commit 8 internal allocation preparation

[ALLOCATION.md](ALLOCATION.md) adds typed counter staging and internal command 55.
Normal control requests still reject logical allocation; no namespace endpoint is
enabled. The separately linked test bridge calls the identical real production FSM.
All 36 opcodes have explicit dispositions. Current cluster peer compatibility is
HGRP v4; earlier references to v2/v3 describe previous stage transitions.
