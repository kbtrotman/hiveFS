# Single-node development Raft (Stage 0 Commits 4–5)

S1-7A current lifecycle/removal/replacement contract is in
[FILESYSTEM_LIFECYCLE.md](FILESYSTEM_LIFECYCLE.md): active HGFR v1 bytes are preserved,
retained INODE values use explicit v2, peers HGRP v10 and exported checkpoints HGRS v7.
Private unlink/rmdir and explicit replacement retain objects forever; no resurrection,
reclamation or production activation. Historical stage/version descriptions below
remain their original context.

Current S1-6A private link/non-overwriting rename is documented in
[FILESYSTEM_NAMESPACE_MUTATIONS.md](FILESYSTEM_NAMESPACE_MUTATIONS.md). HGRP v9/HGRS v6
are current; prior version/scope descriptions below refer to their original stage.
Existing command/record bytes stay unchanged. Replacement, unlink/lifecycle and production remain disabled.


Current S1-4B adds private symlink/FIFO/device metadata and permitted attribute updates:
[FILESYSTEM_SPECIAL_OBJECTS.md](FILESYSTEM_SPECIAL_OBJECTS.md) and
[FILESYSTEM_ATTRIBUTES.md](FILESYSTEM_ATTRIBUTES.md). HGRP v8/HGRS v5 are current;
earlier version/scope statements below describe their original stage. Ordinary
record/opcode-58 bytes stay unchanged. Production and later namespace mutations remain disabled.


Current S1-4A: [FILESYSTEM_CREATION.md](FILESYSTEM_CREATION.md) enables private empty-file
and ordinary-directory creation. HGRP v7 / HGRS v4 are current; supported old checkpoint
reads remain. Historical versions below describe their stage. Production, unsupported
mutations, client integration and migration remain disabled.


Current S1-3A compatibility is **HGRP v6 / HGRS v3**. Explicit administrative
bootstrap and independent volume/root creation use new HGRC opcodes 56/57; old
v1/v2 checkpoint reads are supported under the contracts below. Earlier stage
version numbers describe their original implementation. See
[FILESYSTEM_BOOTSTRAP.md](FILESYSTEM_BOOTSTRAP.md) for the current authoritative
creation, retained/compacted-history protection and coordinated upgrade procedure.

Current S1-2B compatibility is **HGRP v5 / HGRS v2**; old HGRS v1 is read-only
compatible without HGFS. Earlier version numbers below describe the original Stage 0
implementation. See [FILESYSTEM_GRAPH_VALIDATION.md](FILESYSTEM_GRAPH_VALIDATION.md)
for the coordinated upgrade, graph validation and downgrade boundary. No namespace
writer or production mode is enabled.

Development mode is a supported topology of the real persistence stack. It runs
C libraft **0.22.1** with its libuv TCP transport and durable logs, and the existing
RocksDB handle with the Commit 3 metadata transaction engine. There is no simulated
log/leader/commit implementation or nondurable fallback. Cluster-test runtime is
enabled by Commit 5 using the same implementation; see
[CLUSTER_TEST.md](CLUSTER_TEST.md). Production startup remains gated. Single-node
mode has no node-failure redundancy.

## Initialize, start, and restart

Use an explicit configuration as described in `CONFIGURATION.md`. For example,
put the following in a configuration file outside the two store directories:

```json
{
  "mode": "development",
  "cluster_id": 73,
  "storage_node_id": 1,
  "data_dir": "/tmp/hivefs-development/node1",
  "storage_nodes": [
    {"id": 1, "address": "127.0.0.1", "guard_port": 17070,
     "stripe_port": 17071, "capacity_bytes": 1099511627776}
  ],
  "raft_members": [
    {"id": 1, "address": "127.0.0.1:17072", "role": "voter"}
  ]
}
```

```sh
./hive_guard --config=/path/to/node.json --check-config
./hive_guard --config=/path/to/node.json --initialize
# SIGTERM for clean shutdown, then restart without --initialize:
./hive_guard --config=/path/to/node.json
```

Initialization requires absent/empty isolated Raft and KV directories. Populated
legacy databases are refused without opening/migrating them. Reinitializing a
previously initialized cluster is refused. Do not point these commands at a store
that needs preservation or adoption. There is no migration operation in this stage.

The guard holds a process lifetime flock. State directories must belong to its uid,
be inaccessible for writes by other users, and contain no symlink path components.
The KV directory, Raft directory and initialization-complete marker have identical
versioned `HGDV` bindings: BE schema u16, cluster u64, node u64, six BE u16-length
paths/addresses, two BE u16 ports and a 32-byte random store-pair token. This token
binds the two stores; it is unrelated to filesystem identity or CAS. The files are
created exclusively and fsynced with their directories. Configuration changes to
these bindings are refused; reconfiguration needs a separately reviewed procedure.
A crash before the completion marker is durable requires operator review. Startup
never finishes interrupted initialization or re-bootstraps automatically.

Normal recovery opens an existing database with create-if-missing disabled, verifies
its transaction control chain, and verifies every already-applied metadata command
against its exact Raft term/index/identity/fingerprint receipt. An applied position
absent from verified checkpoint/history, mismatched receipts, unverified truncated prefixes, incompatible
commands or identities stop startup. No synthetic applied index is created. The
single voter obtains leadership through libraft. A committed startup barrier forces
replay of prior log entries before readiness. Previously persisted metadata commands
are exact receipt replays, with no repeated mutations; committed-but-unapplied entries
apply their original bytes. In cluster-test mode an uncommitted suffix can instead
be replaced by the actual elected leader; recovery requires the durable applied
prefix, not preservation of uncommitted tail entries. Non-metadata barriers and
configuration entries can leave gaps between metadata positions. RocksDB's position tracks the last **metadata command**;
libraft's `last_applied` can be greater after a barrier. They need not be numerically
equal. Neither is fast-forwarded from the other.

Stage 0 Commit 7 enables verified Raft metadata checkpoints, installation and native
log compaction in both supported modes. See [CHECKPOINTS.md](CHECKPOINTS.md) for the
portable format, prefix validation, retention, atomic installation and recovery rules.
The automatic threshold is 128 entries with 16 trailing entries. Retain all RocksDB
receipts/idempotency records; never manually prune logs or checkpoints. Corrupt segment
auto-recovery remains disabled. User-visible filesystem snapshots remain unavailable.

## Enabled interfaces and records

The normal executable serves a uid-only Unix control socket (configured
`guard_socket`, default under `data_dir`). One JSON object per connection is framed
by a **4-byte big-endian length**, with requests bounded to 4096 bytes. Responses
use the same framing. Supported operations:

```json
{"op":"raft_status"}
{"op":"setting_put","request_id":"stable-request-1","key":"test.key","value":"value"}
{"op":"setting_get","key":"test.key"}
```

`setting_put` returns status 0 only after the real Raft apply callback. `outcome` is
also required to be zero for mutation success; code 6 is conflicting reuse of a
request identity. The response carries the actual log index, original request index,
replayed flag, and original result value. On connection loss, retry the same request
ID and contents; never infer rollback. Reads use a Raft barrier before accessing the
managed store. Status is observational, not a linearizable metadata read. Operations
are serialized by the adapter; the C API rejects a second concurrent in-flight job
with EBUSY. Commit 5 adds a bounded request deadline and preserves the live callback
through independent caller/loop references after timeout. Timeout means unknown
outcome; retry with the same identity.

Opcode **53 PUT_SETTING_TXN** extends the existing HGRC v1 envelope without changing
any old opcode's payload. Its payload is BE request-length u16 (1..128), binary request
bytes, cluster u64, flags u32 (zero), key T64, value T256. Text Tn means BE length u16,
that many non-NUL bytes, maximum n-1. UUID/inode/CAS layouts are unchanged. Older peers
reject the unknown opcode; mixed deployments are not enabled. Libraft UV requires
8-byte entry alignment: HGRC's own payload length identifies canonical bytes, followed
only by 0..7 zero transport padding bytes. Nonzero padding and noncanonical lengths
are refused. Transaction fingerprints cover HGRC bytes excluding transport padding.
No C structure padding is serialized.

Settings are new RocksDB records, separate from the legacy SQL settings table:

- Key: `gs` + BE schema u16=1 + cluster u64 + name-length u16 + name bytes.
- Value: `HGSV` + BE schema u16=1 + value-length u16 + value bytes.
- Idempotency scope: `gs` + BE cluster u64; request ID from the committed command.

This is a narrow administrative metadata operation to exercise the real engine;
it does not convert old namespace, session, token, lease, SQL or control mutations.
All old direct-apply/initialization gateways reject mutation. The legacy TCP server
returns EOPNOTSUPP before opening its stores; neither it nor the segmentation workers
are started. Kernel/Hi-Command traffic and namespace operations remain unavailable
until the authoritative routing stage. Its configured guard TCP port is therefore
not listened on yet. No MariaDB service is needed for this development startup.

The existing stripe port provides local fragment send/fetch using its unchanged
physical data protocol. Snapshot/join/token/settings/stats messages are rejected in
this data-only listener. Incoming fragments must target this node and a valid shard,
with a 4 MiB limit. Fragment bytes are local physical storage, not authoritative
metadata; they do not acknowledge namespace mutations. Their existing durability and
CAS/placement/EC formats are unchanged. Existing standalone single-node EC/placement
and fragment-allocation test capabilities remain supported.

## Commit/apply/failure boundary

```text
local request -> HGRC -> raft_apply -> durable Raft log -> quorum commit
             -> FSM apply(actual entry term,index) -> atomic RocksDB WriteBatch
             -> sync WAL success -> libraft last_applied -> callback -> response
```

The FSM uses Commit 3's transaction API. Metadata, request result, idempotency receipt
and actual applied position share a WriteBatch, `sync=1`, `disableWAL=0`. Business
conflicts are durable deterministic results. Any storage/construction/decode error
is fatal; it cannot become successful FSM application.

In libraft 0.22.1, FSM success precedes advancing `last_applied` and completing the
client callback. Its legacy async I/O path does not reliably propagate FSM errors
back to the event loop. Consequently this adapter **exits 74 inside the FSM on any
unrecoverable error**, before returning. It does not return zero, advance the index,
or respond successfully. Already committed log entries remain on disk. The service
supervisor/operator restarts the same stores; replay either applies an unpersisted
transaction or verifies its durable receipt when a reported write failure had
actually persisted. Initialization is not repeated. Returning an error to libraft
and continuing its I/O loop would violate this boundary and is deliberately avoided.
Unexpected proposal errors also fail-stop because the audited legacy implementation
can consume the input buffer before returning a submission error. The adapter never
blindly frees/retries a command whose ownership or commit outcome is uncertain.

Upstream callback behavior audited at:
https://github.com/cowsql/raft/blob/v0.22.1/src/legacy.c

## Executed verification and test seams

```sh
make -C hive/guard
make -C hive/guard test-config test-raft-codec test-metadata-txn test-raft-integration
SANITIZE=1 bash hive/guard/tests/run_raft_integration_tests.sh
SANITIZE=1 bash hive/guard/tests/run_metadata_txn_tests.sh
SANITIZE=1 bash hive/guard/tests/run_raft_codec_tests.sh
bash hive/guard/tests/run_erasure_code_tests.sh
```

Integration tests create isolated real databases and real libraft processes with
loopback ports and a private Unix socket. They cover initialize/election, synchronous
application, graceful stop/restart, SIGKILL restart, new commands after recovery,
idempotency/conflicts across restart, concurrent requests, store-identity protection,
missing history and interrupted initialization refusal, unsafe endpoint rejection,
and existing physical fragment persistence/transport.

A separately linked test binary wraps observability events and `rocksdb_write`;
normal production objects/library calls are otherwise identical. There are **no fault
switches or fake commit implementations in the daemon**. Tests kill at eight phases:
before proposal, before log write submission, after log persistence/before commitment,
after commitment/before FSM work, before RocksDB persistence, after RocksDB persistence,
after FSM success/before response, and after response send. Both pre-persistence and
post-persistence reported RocksDB errors must exit without success and recover the
same committed command on restart. The tests assert that `last_applied < failed_index`
while `stored,committed >= failed_index`. Installed libraft/RocksDB themselves are
real, prebuilt shared libraries; sanitizers instrument repository code, not those
shared libraries. Faults model process termination and uncertain write outcomes,
not destructive media loss or a power-cut guarantee on an arbitrary filesystem.

## Commit 6 typed routing

[METADATA_ROUTING.md](METADATA_ROUTING.md) centralizes supported guard-admin
settings and adds conditional multi-key transactions. The [mutation inventory](MUTATION_INVENTORY.md)
records disabled filesystem and SQL/security paths; no namespace or legacy SQL
ownership conversion is implied. Development v1 stores retain their format.

## S1-5A authoritative reads

`hg_consensus_read_fs` reuses the existing refcounted request/barrier path, checks
leadership/term and actual applied barrier positions, then reads one RocksDB view.
Corruption/storage read errors fail-stop; timeouts retain callback ownership. The
existing validated store binding/group manifest supplies cursor incarnation context
at startup without a persistent format change. See [FILESYSTEM_READS.md](FILESYSTEM_READS.md).

## S1-7A local-log completion ordering

Full sanitizer acceptance exposed a leader with committed401/stored400 before its local
append callback. The FSM correctly fail-stopped without applying/acknowledging401. The
shared 0.22.1 receive guard now discards only successful current-term AppendEntriesResult
hints beyond the leader's backend-confirmed last_stored. Actual native heartbeats retry;
no message queue, fabricated acknowledgment, quorum, term, vote or applied index is added.
Higher-term results and rejections always reach libraft. Existing follower commit-hint and
snapshot-overlap guards plus the independent FSM position check remain unchanged. Deferral
can delay results under slow local I/O; unknown outcomes and fail-stop rules remain.

The separately linked test wrapper delays only the completion of actual libuv worker I/O,
leaving work/data/requests and network/event-loop processing intact. An isolated comparison
binary with only this receive guard removed reproduces the original fail-stop; the normal
guard succeeds and records actual deferral. This qualifies the installed backend, not an
untested native-AIO implementation or arbitrary hardware durability. No production fault
switch or alternate consensus is added.
