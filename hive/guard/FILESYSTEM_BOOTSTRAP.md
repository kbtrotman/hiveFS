# Atomic logical volume and namespace bootstrap (S1-3A)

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


Only explicit namespace bootstrap and minimal independent volume/root creation are
implemented. The storage-node real Raft FSM and existing atomic RocksDB transaction
engine own these records. Hi-Command, VFS and legacy direct setters are unchanged.
Logical volumes have no physical node/disk/pool/capacity/placement assignment here.
Origin is immutable allocation identity, not an administrative ownership or billing
policy. Root UID/GID are inode attributes; they do not define volume administration.

## Administrative requests and deterministic attributes

Use the existing private uid-owned mode-0600 Unix control socket, bounded framing
(BE u32 JSON length, one object). Only development and cluster-test allow these
requests. This is trusted local backend testing, not production authorization or
unauthenticated network provisioning. Production startup remains disabled.

```json
{"op":"fs_bootstrap","request_id":"governance-1","created_seconds":1700000000,"created_nanoseconds":123456789}
```

```json
{"op":"fs_volume_create","request_id":"volume-2","mode":493,"uid":0,"gid":0,"created_seconds":1700000000,"created_nanoseconds":123456789}
```

Allowed fields are exactly op, request_id, mode, uid, gid, created_seconds and
created_nanoseconds. Reject unknown fields (including cluster_id/volume_id/placement),
missing/empty request IDs, IDs over 128 bytes and malformed integers. Creation time
is required from the administrator, with i64 seconds and u32 nanoseconds <1000000000.
Mode is permission/special bits only (0..07777), UID/GID u32. JSON numbers must use
integer lexical form, parsed from text rather than floating point. Mode/UID/GID
omitted by the caller become 0755/0/0 in command construction; time has no clock
fallback. All root atime/mtime/ctime equal the supplied creation time. Retry with the
same request ID and canonical attributes, including time; regenerating time conflicts.
Equivalent JSON representations that produce the same canonical command are retries.

Bootstrap requires an uninitialized, valid managed namespace. It reserves one typed
cluster volume ID, creates VOLUME and self-parent directory INODE `(allocated,11)`,
and creates the configured-cluster ANCHOR, atomically with result/controls. Governance
is identified only by that anchor, not an extra volume ID/flag. Existing reservation
high-water is respected: governance need not be volume 1, and can be UINT64_MAX.
No startup, recovery, mount, checkpoint or ordinary volume operation bootstraps it.

Additional creation requires the existing anchor and its valid governance volume/root.
It creates only a new logical VOLUME and root INODE; anchor is unchanged and no dentry,
alias, junction, export or attachment is added. Multiple roots can exist independently
of the presented namespace. Their complete composites remain globally identifiable;
no external authoritative lookup RPC is supplied by this stage.

Every new root is a directory, content NONE, size 0, self-parent, generation 1,
ordinary incoming links 0, immediate ordinary subdirectories 0. Volume/anchor
generations start at 1. No ordinary inode counter is created or consumed for root 11.
Internal counts are not a reported POSIX directory nlink convention.

## HGRC command and HGVR result bytes

HGRC envelope v1 and old opcodes remain unchanged. New non-reused operation numbers:

| Opcode | Operation |
| --- | --- |
| 56 FS_BOOTSTRAP | Explicit governance/anchor creation |
| 57 FS_CREATE_VOLUME | Independent additional volume/root |

Both carry the following payload, exactly 38 + request_length bytes. Integers are
big endian, except the seconds interpretation is explicit signed two's complement.

| Payload offset | Field |
| --- | --- |
| 0 | u16 schema=1 |
| 2 | u16 reserved=0 |
| 4 | u16 request_length (1..128) |
| 6 | request bytes (opaque; administrative JSON IDs encode text) |
| 6+R | u64 cluster_id, nonzero, from guard config |
| 14+R | u32 mode |
| 18+R | u32 uid |
| 22+R | u32 gid |
| 26+R | i64 creation seconds |
| 34+R | u32 creation nanoseconds |

There is no caller-chosen authoritative identity, generated timestamp, random value
or native-structure blob in replay. The FSM allocates from the replicated prior typed
HGAC counter. Payload schema/reserved/length/attribute failures reject before mutation.

Request identity scope is `fv + cluster_id:u64 BE`, shared between both operations.
The canonical full HGRC command is the existing fingerprint source. Reusing an ID
for another opcode or different canonical contents is outcome 6, even across leaders.
A successful original result and all failed business outcomes remain persistent.

Success result: exactly 32 bytes, `HGVR`, u16 schema=1, u16 reserved=0, u64 volume_id,
u64 root.origin_volume_id, u64 root.inode_id, all BE. Require volume>0, matching root
origin, inode 11. The administrative response includes status, outcome, actual index,
original_index, replayed, volume_id and complete root composite. On business failure
status is 0 but outcome is nonzero and identity fields are zero; callers must inspect
both. No response turns an uncertain outcome into a rollback guarantee.

| Outcome | Meaning |
| --- | --- |
| 0 | Durably created or original successful result replayed |
| 2 HG_META_EXPECT_ABSENT | Typed record already exists; all provisional writes/reservation discarded |
| 4 HG_META_COUNTER_EXHAUSTED | No remaining volume ID; no namespace/allocator change |
| 5 HG_META_COUNTER_POLICY | Existing allocation policy conflict, unchanged engine semantics |
| 6 HG_META_REQUEST_REUSED | Same persistent request identity, different canonical operation |
| 65537 HG_FS_ALREADY_INITIALIZED | A different bootstrap request after initialization |
| 65538 HG_FS_NOT_INITIALIZED | Additional creation requested before bootstrap |

Business conflicts persist result/request/receipt/actual position while discarding
all provisional metadata and allocation updates. Retrying the original pre-bootstrap
failure after bootstrap returns the original failure. Storage/decoding/corruption
errors remain negative; unexpected FSM/persistence errors retain fail-stop behavior.

## Typed transaction boundary and integrity

`hive_guard_fs_volume.c/.h` shares command validation, governance checks, root
construction, reservation/staging and result decoding for both operations. Its
`hg_fs_volume_stage` is called only for committed commands by hg_mutation_stage.
`hg_mutation_begin` uses the fv domain; existing replay skips staging entirely.
No new database, consensus, allocation counter, distributed lock or commit path exists.

The narrow `hive_guard_fs_txn_internal.h` interface is implemented inside the existing
transaction engine: `hg_meta_txn_fs_get` and `hg_meta_txn_fs_create`. Only VOLUME,
reserved-root INODE and ANCHOR are accepted. Record/key bytes come from the accepted
codec; generation/root/type/absence/resource checks use the existing mutex and batch.
Typed create never overwrites an existing record. Ordinary inodes, dentry/alias keys
and raw bytes are not accepted. Generic get/put/delete/expect still reject HGFS and
all NUL-prefixed application keys. No arbitrary-key administrative API is exposed.

Ready startup/restore verified the complete graph, and serialized typed mutations
preserve it inductively: no partial graph can enter through another enabled operation.
Bootstrap's absent-anchor precondition therefore denotes an uninitialized graph;
additional creation checks the relevant anchor/volume/root directly. Allocator state
and expected record absence are checked under the same transaction lock. No complete
graph scan occurs per successful create. Whole-graph checks remain at existing
startup/recovery/checkpoint boundaries; unexpected graph corruption is not repaired.

One sync WAL-enabled RocksDB batch persists reservation + volume/root/(anchor) +
HGVR/result/idempotency/receipt/actual Raft term/index. Response success comes only
through the real successful apply callback after durable application. Timeout or
leadership loss is unknown outcome; retry identical contents. Retained log commands
and receipts allow replay after application failure, including uncertain write errors.
No root fabrication, counter reset, history deletion or automatic rebootstrap occurs.

## Compatibility: retained and compacted history

Peers require **HGRP v6**. Exported checkpoints are **HGRS v3**, unchanged layout,
checksum and resource limits. New decoder accepts old v1 without HGFS and v2 with
reviewed valid graphs; no HGFS/HGFR/HGCT/control/binding/manifest encoding changes.
Old S1-2B loaders validate every retained command, including applied ones; opcodes
56/57 are unknown and cause refusal before readiness, even with full RocksDB state.
When these entries are compacted, they can only be replaced by the current v3
checkpoint, which S1-2B (v1/v2 only) rejects. Stage 0 likewise rejects the commands
and checkpoint. This closes S1-2B's local-startup rollback limitation for states
created through these authoritative operations; peer rejection alone is not relied on.

Stop/upgrade all members together; preserve store pairs, identity/binding files,
manifest, counters and history. Restart without initialize/prepare. Valid Stage 0
and S1-2B states recover through their unchanged commands and v1/v2 checkpoints.
This is not legacy adoption, SQL migration or automatic namespace bootstrap.
Actual accepted older executables are tested for full-history and checkpoint refusal.
Rollback after new commands/v3 is unsupported; use reviewed complete pre-upgrade
backups. Never remove history/checkpoints or reset counters to make an old binary start.

## Remaining gates

No names/types/quotas/capacity/storage policies, volume retirement/deletion or advanced
management. No ordinary object creation, junction/export/foreign mutation, content
publication, filesystem snapshots, GC, Hi-Command/VFS conversion or production service.
S1-5A needs bounded typed reads/cursors and explicit consistency/authorization; S1-4A
needs operation preconditions, checked parent/count/permission/allocation changes and
empty-object semantics. Neither is authorized here. Existing checkpoint history grows
indefinitely; 32 MiB/131072-record limits and synchronous export remain future work.

## S1-5A typed read boundary

[FILESYSTEM_READS.md](FILESYSTEM_READS.md) adds bounded leader/barrier-backed global
object, volume, anchor, child and basic directory reads with one view per operation.
Generation/context-bound cursors require the future checked generation updates
specified there. No ordinary namespace mutation, external filesystem API, physical
lookup or production authorization is enabled. Accepted persistent bytes are unchanged.
