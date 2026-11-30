# Raft metadata checkpoints (Stage 0 Commit 7, extended in S1-2B)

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

## Existing snapshot audit and reuse decisions (before implementation)

| Responsibility | Existing source/functions | Decision |
| --- | --- | --- |
| SQL metadata marker/capture | hive_guard_sql.c: hg_sql_snapshot_take, hg_sql_snapshot_create_artifact, hg_snapshot_format_dir/file, hg_snapshot_ensure_dir; mysqldump helper | Preserve disabled. SQL ownership differs from managed RocksDB; shell dump is not an FSM checkpoint. |
| Historical join transfer | hive_guard_sn_tcp.c: tcp_send_file_to_new_node, tcp_recv_file_on_new_node, stream_file_over_tcp, snapshot_xfer_header | Preserve disabled control service. File/path protocol is not libraft InstallSnapshot; do not activate or duplicate it. |
| Historical validation | hive_guard_sn_tcp.c: snapshot_rel_path_invalid, snapshot_meta_load/parse, snapshot_sha256_file_hex, snapshot_ids_from_path | Leave unchanged: JSON sidecar/path validation is specific to legacy SQL artifacts. New bounded binary format needs complete record validation, not path-derived identity. |
| SQL restoration | hive_guard_sql.c: hg_sql_snapshot_restore_artifact; sn_tcp receiver calls it | Preserve runtime fences. Never import SQL into the authoritative FSM. |
| Join/init orchestration | hive_guard_sock.c cluster_init/join handlers, hive_guard_raft.c hg_prepare_snapshot_for_new_node | Remain unsupported. No dynamic membership/adoption/rebootstrap. |
| Filesystem snapshots/versions | SNAPSHOT_MARK opcode, SQL meta_snapshots, MCL/version references | Not a filesystem snapshot implementation; remain disabled. Future retention/reachability work is separate. |
| Real Raft checkpoint seams | hive_guard_consensus.c FSM snapshot/restore stubs, disabled threshold, load verification | Extend these actual libraft seams; reuse codec, transactions, receipts, group transport and membership validation. |
| Durable snapshot storage/transfer | installed libraft 0.22.1 legacy.c, uv_snapshot.c and replication | Reuse real library persistence, configuration envelope, transfer and log compaction. No second transport or consensus system. |

Existing SQL helper functions are not moved or cosmetically refactored. Portable
encoding/export/install belongs in a dedicated snapshot-store module; callback and
checkpoint/recovery orchestration belongs in a Raft snapshot module. Shared transaction
record decoding remains with transactions. Existing node identity/store binding and
initialization code remains where it is, extended only for snapshot-aware recovery.

## All existing KV prefixes and export disposition

| Prefix | Meaning | Disposition |
| --- | --- | --- |
| NUL HGTX, version 1 | Manifest, actual metadata applied position, requests/results, transactional counters, receipts | Replicated; validate exact subtype/shape/relationships; retain all history |
| gs, BE schema 1 | Guard-admin settings | Replicated; exact key/cluster/name and HGSV value validation |
| NUL HGFS, schema 1 | Logical volume, inode, dentry, reverse ordinary alias, namespace anchor | Replicated in HGRS v2/v3; shared record decoding and complete graph/allocation validation; no writers |
| ed | Physical fragment bytes, native u64 handle | Node-local; exclude only exact 10-byte keys |
| ea | Physical allocation high-water, LE u32 node ID/value | Node-local; exclude only exact 6-byte keys and 4-byte values |
| sb, vr, de, in | Legacy native immutable metadata objects | Unadopted authoritative intent; fail checkpoint rather than silently include/discard |
| vp, ip | Legacy root/inode pointers | Unadopted; fail checkpoint |
| dp | Ambiguous native dentry vs object pointer | Fail checkpoint |
| su, rd, di, iw | Legacy native super/root/dentry/inode records | Unadopted; fail checkpoint |
| mb, ms, vb, h2 (dedupe), es, vif | Legacy MCL/block/map/placement/fingerprint records | Unadopted reference ownership; fail checkpoint |
| next_id_counter | Legacy generic native allocation | Unadopted; fail checkpoint |
| Any other prefix, unsupported version/subtype, malformed local key | Unknown/ambiguous | Fail checkpoint/export/install without changing metadata |

Bindings and local failure records are files outside RocksDB, never exported.
WBL/MCL paths, credentials, transport state and physical data do not enter snapshots.
No legacy key/schema ownership is adopted by this whitelist.

## Implemented architecture and binary format

`hive_guard_snapshot_store.c/.h` owns record classification, portable encoding,
consistent export, complete validation, prefix comparisons and atomic installation.
`hive_guard_raft_snapshot.c/.h` owns actual Raft positions, FSM callbacks, outer
membership validation, persistence callback ownership and checkpoint requests.
`hive_guard_txn_internal.h` exposes only shared transaction-control validation;
its implementation stays beside the existing HGTR/HGAP/counter decoders. The consensus
adapter retains node startup, leadership, command application and retained-log
validation. Existing SQL/join/filesystem snapshot code is left in its subsystem.
No new database, join service, physical transfer protocol or consensus is introduced.

The HGRS format is independent of C structures. All integers are big-endian:

| Offset | Field |
| --- | --- |
| 0 | magic HGRS (4 bytes) |
| 4 | schema u16=3, reserved u16=0 (read v1/no-HGFS and v2 compatible) |
| 8 | cluster ID u64 |
| 16 | actual Raft checkpoint term u64 |
| 24 | actual Raft checkpoint index u64 |
| 32 | last metadata command term u64 |
| 40 | last metadata command index u64 |
| 48 | record count u32 |
| 52 | record payload length u32 |
| 56 | group manifest SHA-256 (32 bytes); zero in single-member development |
| 88 | ordered records: key length u32, value length u32, key bytes, value bytes |
| end-32 | SHA-256 of the complete header and record payload |

Records use strict RocksDB bytewise key order with no duplicates. Limit: 32 MiB
including header/checksum, 131072 records, keys 1024 bytes, replicated values 1 MiB.
Local ed records may hold up to the existing 4 MiB transport limit and are never
serialized. Control records validate their explicit v1 schemas, receipt predecessor
chain, original-result/request cross references, applied receipt digest and counter
bounds. Settings validate exact gs/HGSV schema, cluster, key and value constraints.
Unknown versions/prefixes, extra bytes, truncation, invalid counts/lengths, malformed
controls and integrity/cluster/group mismatches reject. SHA-256 is integrity checking,
not authentication; provisioned cluster-test networks and the existing peer binding
remain required. No inode/CAS identity is derived from this digest. The complete HGFS graph is
validated after transaction controls, before export acceptance or installation. Any
HGFS requires a unique configured-cluster anchor, logical volumes/roots, matching
ordinary edges/aliases/counts and allocation coverage. A no-HGFS Stage 0 state is
explicitly uninitialized, not a missing root to fabricate.

The Raft checkpoint index can follow the last metadata command because configuration
and barriers occupy real log positions. Both positions are explicit: metadata applied
controls are not advanced to a barrier index. Membership/configuration and its real
index are also stored in libraft's own outer snapshot metadata; the adapter checks
this against the immutable configured group and HGRS term/index.

## Capture, durability, installation and recovery

Capture is permitted only at libraft's fully applied committed position, no greater
than its durable local log prefix. Under the metadata lock, acquire a RocksDB sequence
snapshot; release the lock before walking/exporting. The pinned sequence includes
metadata and controls atomically and excludes later writes. Export is incremental
into a bounded buffer. The libraft legacy FSM interface ultimately requires a complete
buffer; this implementation is not an unbounded or asynchronous export service.

Use libraft's native snapshot storage, not copied live RocksDB files. Installed
0.22.1 creates/syncs temporary snapshot/configuration files, publishes both, fsyncs the
Raft directory, then removes eligible old segments and fsyncs again. Only its successful
persistence callback permits in-memory compaction and snapshot acknowledgments. Native
storage errors fail-stop (74) before successful callback; allocation I/O may be retried
by libraft, and a persistent stall does not become a successful checkpoint. Cancellation
on shutdown preserves ordinary library cleanup. Unknown export data refuses capture
and leaves the previous checkpoint/log intact.

The configured automatic threshold is 128 committed log entries and trailing retention
is 16 entries, in both modes. Leaders and followers use the same real libraft lifecycle.
The uid-only `raft_checkpoint` request first commits a real leader barrier and requests
a checkpoint. Its response says **checkpoint_requested**, not durable completion. Poll
`raft_status.snapshot_index` until it reaches the returned index; the status index
changes only after native persistence succeeds. A new leader may require retrying the
request. Read/write semantics and unsupported-operation fences remain unchanged.

Before native snapshot persistence, decode and validate the full artifact and outer
term/index/membership. Before modifying RocksDB, verify that all existing committed
requests/receipts are a prefix of the incoming history. The entire old replicated
key set is deleted and the new set inserted in **one synchronous WAL-enabled WriteBatch**.
All local keys stay untouched; unknown local keys abort replacement. No file binding,
physical fragment, node-local counter, WBL/MCL, credential or failure diagnostic is copied.
An uncertain RocksDB error marks the engine uncertain and immediately exits 74; never
acknowledge application. The already persisted Raft snapshot remains recoverable.

Startup first verifies existing bindings, the complete RocksDB control chain and
consistent local filesystem graph/allocation state before starting Raft,
then validates the checkpoint, membership and retained log. If RocksDB is ahead of
the checkpoint, validate its prefix against the checkpoint and each newer applied
command against retained receipts; never roll it back. If it is behind (e.g. killed
between native persistence and installation), atomically restore from the validated
checkpoint. If it is equal, verify exact replicated records before skipping a redundant
write. Retained entries replay using original actual positions and idempotency records.
A previous metadata-application failure inside compacted history must have the exact
term/index receipt in the checkpoint. No missing history is recreated and no existing
node is bootstrapped or initialized again. Missing/corrupt required artifacts refuse
startup; operator restoration from verified backups is separate work.

Two version-pinned receive guards handle native 0.22.1 lifecycle issues. Append commit
hints remain limited to the local durable log prefix (Commit 5). Snapshot messages
that overlap capture or installation are released and deferred by dropping the message;
the actual leader retries. This avoids the native pending-capture bug and duplicate-
installation buffer leak. No votes, quorum decisions, terms or leadership are invented.
Tests exercise the guards under actual repeated snapshot transfer and sanitizers.

## Compatibility, retention and operator procedure

Cluster peers now require **HGRP v6** for authoritative volume/root creation.
New HGRS v3 uses the unchanged v1/v2 header/record layout and limits; old v1 is accepted
only without HGFS, and valid v2 remains readable. Old S1-2B decoders reject v3 and
unknown creation opcodes 56/57, protecting both compacted and full retained history.
Stage 0 v4 and S1-2B v5 peers cannot participate with v6. See
[FILESYSTEM_GRAPH_VALIDATION.md](FILESYSTEM_GRAPH_VALIDATION.md) for invariants and
downgrade restrictions. Stop/upgrade all members together and restart with
the same stores, identities and manifest, without --initialize or --prepare-cluster.
Existing full-history stores use unchanged keys, values, command/control schemas and
bindings. There is no legacy database adoption or automatic schema migration. Once
checkpointing compacts history, an executable lacking checkpoint support must refuse
recovery; downgrade is unsupported. Keep recoverable backups of both Raft artifacts
and RocksDB, plus original bindings and group manifest, for each node.

libraft retains its latest two complete checkpoints and the needed trailing/suffix
segments; no application-level file deletion is added. **All** requests, deterministic
results and receipts are retained inside snapshots and RocksDB, including conflicting
request-ID results and counter state. No time-based pruning, GC or version reclamation
is permitted. Consequently history grows and may reach the bounded snapshot cap;
checkpoint creation then refuses without compacting further. Safe history pruning and
larger/streamed formats need separate review. Production remains disabled.

Filesystem snapshots, SQL ownership migration/projections, dynamic membership/join,
namespace/content publication, inode identity conversion and physical reclamation are
not enabled. Future filesystem snapshots must persist namespace/version/CAS reachability
in authoritative records before inclusion in checkpoints; checkpoint retention does
not define user-visible filesystem retention. A fresh replacement member cannot use
this work to adopt a lost identity/history; only verified existing members catch up.

Native recovery artifacts live in `raft_dir`, where libraft atomically manages the
configuration, segments and checkpoint files together. The independently owned
`snapshot_dir` remains reserved for its existing artifact responsibility; no redundant
uncoordinated mirror of the Raft snapshot is created there. Native transport receives
a complete payload before the application validates HGRS bounds; this work does not
turn libraft's existing transport into a hardened streaming service for hostile peers.

## Verification commands

```sh
make -C hive/guard test-fs-graph test-fs-recovery
SANITIZE=1 make -C hive/guard test-fs-graph test-fs-recovery
make -C hive/guard test-snapshots
SANITIZE=1 bash hive/guard/tests/run_snapshot_tests.sh
make -C hive/guard test-config test-raft-codec test-metadata-txn
make -C hive/guard test-raft-integration test-cluster test-metadata-routing
bash hive/guard/tests/run_erasure_code_tests.sh
```

The tests use real RocksDB and libraft. Fault binaries wrap repository observability,
RocksDB writes and native libuv temporary-write/segment-unlink calls. They kill actual
processes inside persistence/compaction, cut real TCP transfers, and inject uncertain
write outcomes; they do not replace consensus or supply simulated snapshot contents.

## Typed allocation counters (Commit 8)

[ALLOCATION.md](ALLOCATION.md) defines the reserved HGAC counter-name namespace in
existing HGCT v1 records. Checkpoint classification checks its exact scope/schema/
cluster/policy. Installation also refuses absent, changed-policy or lower high-water
counters; skipped restore of an ahead-of-checkpoint store also verifies that local
counters have not fallen below checkpoint values. This extends validation without changing HGRS or counter record formats,
raising limits, pruning receipts, or including node-local physical counters.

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
