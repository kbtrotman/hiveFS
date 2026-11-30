# Multi-node cluster-test mode (Stage 0 Commits 5–8)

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

Cluster-test and single-node development use the same installed C libraft 0.22.1
adapter, HGRC codec, deterministic FSM, RocksDB transaction engine, idempotency
records, and fail-stop recovery. Cluster-test enables explicit multi-member topology;
it does not enable production or the legacy metadata mutation endpoints. No quorum
or leader is simulated. Raft metadata checkpoints and compaction are documented in [CHECKPOINTS.md](CHECKPOINTS.md).
Filesystem snapshots and full namespace routing remain subsequent work.

## Prepare one group, then initialize fresh members

Every node needs the same cluster ID, storage-member list, Raft-member list/roles,
and **exact same immutable cluster manifest**. Each node has a unique node ID,
data/KV/Raft/WBL/MCL/checkpoint/log directory set, Unix socket and network endpoints.
Configuration precedence and validation remain in [CONFIGURATION.md](CONFIGURATION.md).

Example node 1 configuration (use a configuration file outside the store directories):

```json
{
  "mode": "cluster-test",
  "cluster_id": 117,
  "storage_node_id": 1,
  "data_dir": "/tmp/hivefs-cluster/node1",
  "cluster_manifest": "/tmp/hivefs-cluster/cluster.manifest",
  "raft_request_timeout_ms": 3000,
  "storage_nodes": [
    {"id": 1, "address": "127.0.0.1", "guard_port": 17070, "stripe_port": 17071, "capacity_bytes": 1099511627776},
    {"id": 2, "address": "127.0.0.1", "guard_port": 17080, "stripe_port": 17081, "capacity_bytes": 1099511627776},
    {"id": 3, "address": "127.0.0.1", "guard_port": 17090, "stripe_port": 17091, "capacity_bytes": 1099511627776}
  ],
  "raft_members": [
    {"id": 1, "address": "127.0.0.1:17072", "role": "voter"},
    {"id": 2, "address": "127.0.0.1:17082", "role": "voter"},
    {"id": 3, "address": "127.0.0.1:17092", "role": "voter"}
  ]
}
```

Create node 2 and node 3 configurations by changing `storage_node_id` and `data_dir`
to 2/node2 and 3/node3. Derived paths, including the Unix socket, follow each root.
If paths are explicit, each must be independent. Membership arrays can appear in
different orders: canonical encoding sorts by ID. Shared topology fields must match.

1. Provision the parent directory/configurations and validate each with `--check-config`.
2. Run **once**, before starting members:

   ```sh
   hive/guard/hive_guard --config=/tmp/hivefs-cluster/node1.json --prepare-cluster
   ```

3. Distribute that exact manifest file to every machine/member. A node's configured
   manifest path may differ, but the bytes must match. Never independently prepare
   one manifest per node. Preparation refuses an existing destination and never
   creates or opens a node's metadata database.
4. Initialize each fresh member explicitly, in separate processes:

   ```sh
   hive/guard/hive_guard --config=/tmp/hivefs-cluster/node1.json --initialize
   hive/guard/hive_guard --config=/tmp/hivefs-cluster/node2.json --initialize
   hive/guard/hive_guard --config=/tmp/hivefs-cluster/node3.json --initialize
   ```

   Run these in separate terminals/services. A process exposes diagnostics while
   waiting for peers; readiness is reported separately by `raft_status`. Raft needs
   a majority of voters before it can elect/commit and release authoritative results.
5. Stop with SIGTERM. Ordinary restart omits `--initialize`:

   ```sh
   hive/guard/hive_guard --config=/tmp/hivefs-cluster/node1.json
   ```

`--prepare-cluster` invokes real libraft bootstrap **once**, offline, for the entire
explicit initial configuration. It archives the actual pristine libraft metadata
and index-1 configuration segment in the shared manifest. No election runs during
preparation. `--initialize` installs identical genesis bytes into each empty Raft
directory with exclusive creation and fsync. Nodes then start their own real Raft
instances and hold elections normally. They do not bootstrap unrelated groups.
Only single-node development retains its existing direct pristine bootstrap path.

Existing/populated stores cannot be initialized again. A normal restart never
installs genesis, calls bootstrap, changes membership, deletes state or creates a
missing database. Missing/corrupt history, mismatched store bindings or interrupted
initialization fails closed. Do not use a pristine genesis to repair a lost log.
No adoption/migration or force-recovery operation is provided by this stage.

Dynamic membership changes are unavailable: membership/join/role/snapshot requests
return EOPNOTSUPP, and changing configured membership/roles fails manifest and
persisted-configuration validation. Reconfiguration needs a separately reviewed
Raft procedure; editing JSON is not reconfiguration.

## Persistent and network compatibility

The new `HGCM` manifest is explicitly encoded: magic, BE schema u16=1/reserved u16=0,
cluster u64, provenance bootstrap-node u64 (lowest initial voter), Raft/storage
counts u16, sorted members with length-delimited addresses and fixed-width IDs,
roles/ports/capacities, 32 random genesis bytes, and a bounded archive of native
libraft files (count u16, filename T64, data length u32, opaque file bytes).
Only `metadata1`, `metadata2`, and the single index-1 closed segment are allowed;
archive boundaries, duplicate/order rules, names and sizes are validated before
any destination opens. Total size is at most 64 KiB; native files at most 32 KiB.
The genesis randomness is a group-incarnation token, unrelated to inode or CAS IDs.

A SHA-256 digest covers the complete manifest, including native genesis bytes and
incarnation. The cluster-test store bindings (`HGDC`, BE schema u16=2) retain the
existing explicit cluster/node/local-store fields and pair token, and add all local
reserved state paths, optional bind address, and this shared digest. Identical
bindings in KV/Raft/root and reserved-directory ownership records prevent accidental
store mixing or shared checkpoint directories. Development's accepted v1 binding
files and its persisted metadata formats remain unchanged and recover directly.

After libraft's own TCP handshake, cluster-test peers exchange a 40-byte preface:
`HGRP`, BE version u16=4, reserved u16=0, 32-byte manifest digest.
Commits 5/6/7 used versions 1/2/3. Commit 8 rejects these peers: they cannot apply
all allocation commands or enforce typed counter policy. Upgrade all members together without reinitialization.
See [METADATA_ROUTING.md](METADATA_ROUTING.md). The wrapper checks
configured peer ID/address and the full preface before passing streams to libraft.
A different cluster ID, topology, or genesis incarnation cannot exchange Raft
votes/log messages. Timeouts, partial/malformed prefaces and connection closure are
handled as transport failures. The same libraft TCP transport owns actual Raft
framing/consensus. This preface is a compatibility binding, not TLS authentication;
cluster-test is intended for provisioned test networks. Mixed old/new multi-node
protocols and production startup are not enabled.

The optional `raft_bind_address` uses a concrete IPv4 address and the **same port**
as this member's advertised Raft endpoint. It supports libraft's existing container/
proxy bind facility. Default bind is the advertised endpoint. Integration tests bind
backends to 127.0.0.2 and advertise byte-preserving proxies on 127.0.0.1 at the same
ports, allowing real bidirectional network partitions without changing consensus.
The bind override is node-local and is persisted in that node's binding.

HGRC operation/envelope layouts and RocksDB authoritative record schemas are
unchanged from Commit 4. Physical `ed` fragment records and `ea` allocation counters
remain node-local and never enter the metadata Raft log. Inode/volume identity,
CAS hashing, placement identifiers, erasure coding, Hi-Command and VFS are unchanged.

## Election, apply ordering, and reads

All nodes use libraft's elections, pre-vote, majority commitment, replication,
reconnection and conflict resolution. Three voters require two votes/replicas for
quorum. A learner (`RAFT_STANDBY`) receives logs but never votes. No node is manually
promoted to leader. Each elected leader commits a real barrier before accepting
authoritative requests; followers recover their own durable prefix without needing
to become leader. An uncommitted suffix present at restart may be replaced by the
actual elected leader. A committed/applied prefix is checked against exact persisted
term/index/request/fingerprint receipts and cannot be discarded or fast-forwarded.

The libraft 0.22.1 legacy bridge can invoke a follower FSM while an append from the
same receive event is still pending locally. The adapter therefore delays only the
incoming AppendEntries **commit hint** to `min(received leader_commit, last_stored)`.
It leaves terms, votes, entries and acknowledgments untouched. The next actual leader
heartbeat conveys the remaining commit after append persistence completes. This is
a conservative I/O delivery guard, not an alternative commitment/quorum algorithm.
It is shared by both modes. The FSM independently refuses any command whose actual
index exceeds the local durable log prefix. This prevents durable RocksDB metadata
from outrunning recoverable Raft history during catch-up or process crashes.

Only committed commands reach the shared deterministic FSM. Metadata, idempotency,
result and actual term/index persist in one synchronous WAL-backed RocksDB batch.
Success is released only through libraft's apply callback after that application.
Expected business conflicts are durable outcomes; outcome 6 rejects conflicting
reuse of a request ID. A metadata persistence failure exits 74 inside the FSM before
libraft can advance last_applied or send a successful response.

Control socket framing remains a BE u32 length plus one bounded JSON object. Besides
Commit 4's status/settings requests, the following diagnostics are available:

| Operation | Semantics |
| --- | --- |
| `raft_status` | Observational cached state: leader ID/address, term, local stored/committed/applied positions, metadata position, configured voters/quorum and persistent application failure count |
| `setting_put` | Leader-only, real quorum commitment and durable local application before success; inspect both status and outcome |
| `setting_get` | Leader-only, committed Raft barrier before reading; successful responses say `linearizable` |
| `setting_get_local` | Potentially stale local persisted value, explicitly `local-diagnostic` |
| `metadata_digest` | `local-diagnostic` SHA-256 of ordered authoritative KV records/control records with explicit length encoding, excluding physical `ed`/`ea`; the digest and metadata position share one metadata lock |
| `fragment_allocate` | Existing local physical fragment allocator, explicitly `node-local-physical`; no metadata replication or inode allocation conversion |

There is no forwarding: followers/candidates/unready members return EAGAIN (-11)
with the known leader ID/address (or zero/empty if unknown). Local follower diagnostics
never claim linearizable consistency. Follower readiness denotes verified local
recovery, not a promise that its local diagnostic data is current. Leader readiness
also requires its current-term barrier. A recent readiness/status sample alone is
not proof of a current quorum; every authoritative read/write still uses real Raft.

Requests have `raft_request_timeout_ms` (default 3000, validated 100..60000). A timeout
is **unknown outcome**, not rollback: retry the same request ID and contents. Caller
and event loop hold separate references to each heap request, so timeout cannot free
an active Raft callback. The outstanding request remains until its actual callback
or shutdown; another in-flight request can receive EBUSY. Losing leadership returns
an error rather than a successful mutation. A partitioned former leader cannot
successfully acknowledge a write or authoritative read without a quorum.

## Failure visibility and recovery

Unrecoverable FSM errors retain the committed log and fail-stop with exit 74.
`hivefs-application-failure-v1` is a local diagnostic, explicitly encoded `HGAF`,
version u16=1/reserved u16=0, count u64, failed entry term u64 and index u64 (32 bytes).
Updates use a new temporary file, fsync, atomic rename and directory fsync. The count
is retained across successful recovery, saturates at UINT64_MAX, and is exposed in
`raft_status`; it is not a metadata allocation counter or a Raft applied-index write.
The failed committed position must exist in the log and be reapplied/verified before
the node can become ready. Startup prominently reports prior failure count/position.
Repeated persistent write errors therefore repeatedly exit nonzero without reporting
healthy recovery. An inability to persist this diagnostic is also printed; exit 74
and the retained log remain the safety mechanism.

A service supervisor must surface exit 74 and the persistent failure count, and must
respect readiness. This repository does not install a new supervisor policy. It
never hides errors through store deletion, automatic initialization, silent migration,
or a simulated fallback. A broken peer connection is handled by libuv callbacks;
SIGPIPE is ignored so a departed peer cannot terminate unrelated healthy members.

## Tests and topology

```sh
make -C hive/guard
make -C hive/guard test-cluster
SANITIZE=1 bash hive/guard/tests/run_cluster_tests.sh
make -C hive/guard test-raft-integration
SANITIZE=1 bash hive/guard/tests/run_raft_integration_tests.sh
```

The cluster tests run independent real guard processes/databases/logs, with ordinary
libraft voting and byte-preserving TCP proxies for network cuts. Test-only linked
wrappers inject RocksDB errors before/after actual persistence and SIGKILL at FSM
boundaries; no daemon fault switches or consensus mocks exist. Tests cover normal
replication and exact metadata digests, concurrent requests, follower/leader restart
and catch-up, leader replacement, quorum loss, healed partitions, conflicting/idempotent
requests across leaders, persistent failure loops, committed-but-unapplied recovery,
independent local fragments/counters, malformed manifest/history refusal, and peer
identity/topology mismatch. Both three-member and four-process configurations run
under ASan/UBSan. The installed shared libraries are real, prebuilt, uninstrumented
libraries; sanitizers instrument repository code.

The tested four-storage-node topology has **three voters plus one learner**. Quorum
is **two voters**, not three of four storage nodes. Removing the learner does not
change quorum; the two surviving voters can continue after a voter/leader loss.
This makes no new 4+2 EC or physical-node-loss tolerance claim. Each storage process
currently also has an explicit Raft role; a pure storage-only process outside Raft
membership is not introduced here.

Raft metadata checkpoint/install/compaction is enabled by Commit 7. Keep all metadata
receipts; let libraft manage its recoverable artifacts. Production, filesystem snapshots,
dynamic reconfiguration, full legacy write routing and existing-store migration remain disabled.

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
