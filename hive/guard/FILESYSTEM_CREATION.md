# Atomic ordinary creation (S1-4A)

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


Only empty regular files and ordinary directories are enabled by private `fs_create`
on the existing uid-owned mode-0600 Unix socket in development/cluster-test. Production
and legacy network mutation services remain disabled. This is an administrative test
boundary; stored permissions do not constitute production authorization. Bootstrap and
logical volume/root creation keep [FILESYSTEM_BOOTSTRAP.md](FILESYSTEM_BOOTSTRAP.md).

## Request, command and result

Existing BE u32-length JSON framing, example:

```json
{"op":"fs_create","request_id":"example-1","parent_origin_volume_id":1,"parent_inode_id":11,"name_hex":"68656c6c6f","type":"file","created_seconds":100,"created_nanoseconds":0,"expected_parent_generation":1}
```

Allowed fields are exactly these plus mode, uid and gid. Request ID is 1..128 bytes.
Name is 1..255 raw bytes encoded as hex, without NUL/slash/dot/dot-dot, normalization
or UTF-8 assumptions. Type is file/directory. Mode is permission/special bits 0..07777
only (JSON numbers are decimal); defaults 0644/0755 respectively. UID/GID are u32,
default 0/0. No umask, inherited setgid, ACL or principal checks are inferred.
Creation seconds (i64) and nanoseconds (u32 <1000000000) are mandatory and fixed before
replication. Replicas consult no clock. Parent is a complete OID, including root 11.
Child origin equals parent origin, including in unattached volumes. Independent-origin
record fields remain unchanged. There is no caller-selected child ID, overwrite,
recursive creation, implicit parent or open-or-create behavior.

Expected parent generation is optional: absent explicitly encodes flag 0/value 0;
present encodes flag 1/nonzero u64. No valid generation is an absence sentinel.
Unknown fields/malformed inputs reject before proposal; codec and FSM revalidate.

One shared opcode **58 FS_CREATE_OBJECT** carries type. Unchanged HGRC v1 envelope:
magic HGRC, BE version u16, opcode u16, payload length u32, zero flags u32. Payload:

| Field, in order | Encoding |
| --- | --- |
| Schema / reserved | BE u16=1 / u16=0 |
| Request length / bytes | BE u16 R / R bytes, 1..128 |
| Configured cluster | BE u64, nonzero |
| Parent origin / inode | BE u64 / u64 |
| Type / expected-generation-present | u8: regular=1,directory=2 / u8:0,1 |
| Expected generation | BE u64, zero exactly when absent |
| Name length / bytes | BE u16 N / N raw bytes, 1..255 |
| Mode / uid / gid | BE u32 / u32 / u32 |
| Creation seconds / nanoseconds | BE i64 two's-complement / u32 |

Exact payload is 66+R+N bytes, maximum canonical envelope+payload 465. Existing
zero-only transport padding to libraft's 8-byte alignment is outside the canonical
fingerprint. No native structure layout, replica randomness or clock enters replay.

Persistent idempotency scope: `fo + cluster_id:u64 BE`, shared across both types.
Canonical complete command bytes are fingerprinted. Same ID/contents returns original
result without another allocation/parent update; differing contents (including type,
attrs, time or expected generation) yields outcome 6. Original conflicts remain stable.

Success **HGOR v1** is exactly 32 bytes: magic HGOR (4), BE schema u16=1/reserved u16=0,
child origin u64, child inode u64, resulting parent generation u64. Child >=12 and parent
generation >=2 are validated. JSON returns status, outcome, actual index, original_index,
replayed, complete oid and parent_generation. On business failure oid/generation are
zero placeholders, not an identity. Always check outcome. Retried parent_generation
is the original result, not the parent's current generation.

| Outcome | Meaning |
| --- | --- |
| 0 | Successful creation/original successful retry |
| 2 / 3 | Typed absence / expected-value conflict |
| 4 / 5 | Existing counter exhaustion / policy mismatch |
| 6 | Request ID reused with different contents |
| 65538 | Namespace uninitialized |
| 65539 | Origin volume absent |
| 65540 | Parent absent |
| 65541 | Parent not directory |
| 65542 | Expected parent generation stale |
| 65543 | Parent generation exhausted |
| 65544 | Parent immediate-subdirectory count exhausted |
| 65545 | Exact parent/name exists |

Business conflicts are durable status-0 outcomes discarding provisional data. Negative
codec, corruption or storage errors are failures. Timeout/leadership loss is unknown
outcome: retry identical contents/ID. Followers/unready/candidates refuse with not-leader;
there is no forwarding, stale success, SQL fallback or authoritative write bypass.

## Authoritative staging

`hive_guard_fs_create.c/.h` shares command/precondition validation, reservation, child
construction and result helpers for both types. Shared governance validation stays
in `hive_guard_fs_volume.c`. Startup/recovery verifies the starting graph; serialized
typed operations preserve it. Check governance, origin volume, parent, directory type,
optional generation, checked generation/count capacity and exact name absence before
reservation. Existing-name conflicts do not allocate or return an unrelated object.

Reserve exactly one inode through existing HGAC (cluster,parent origin). Respect
consumed ranges/gaps/high-water; start at 12, never wrap/reuse or allocate reserved root
11. Reservation is provisional in this same transaction. Volume/root allocation policy
is unchanged. Volume presence does not adopt legacy IDs or establish independent-
cluster uniqueness.

`hg_meta_txn_fs_create_child` validates child/expected parent, compares the persisted
parent's exact canonical value, stages absent INODE/DENTRY/ALIAS, then applies only
the prescribed parent update. No generic typed overwrite exists. Typed internal gets
cover approved codec families; generic HGFS/NUL get/put/delete remains prohibited.
Existing typed root creator stays limited to volume/anchor/reserved-root records.
All use the existing mutex, get/stage/absence/resource accounting and sync batch.

New regular: generation 1, ordinary incoming aliases 1, size 0, EMPTY content, no
canonical parent or filename. New directory: generation 1, ordinary aliases 1, size 0,
NONE content, subdirectories 0, supplied complete canonical parent. Atime/mtime/ctime
all equal the encoded creation time. Dentry and reverse alias share independent complete
parent/child OIDs, raw name, type and initial relationship generation **1**. Relationship
generation is independent of parent enumeration generation; later update rules need
review. No dot records, hard-linked directories or foreign relationships are enabled.

Parent generation increments with checked arithmetic. Immediate subdirectories increments
only for directory creation, checked. Parent mtime/ctime use encoded time; atime,
ordinary incoming aliases, identity, canonical parent, ownership/mode and unrelated
attributes remain. Administrator times need not be monotonic; encoded values are used
deterministically. Business failures and retries never repeat parent updates. No POSIX
directory nlink or quota rule is inferred.

One synchronous WAL-enabled WriteBatch persists five data writes: counter, child inode,
dentry, alias, parent inode, plus original request/result, receipt and actual Raft applied
position. No separate reservation commit, database, locking system, raw write owner or
SQL path is added. Late staging conflicts discard all provisional changes. Uncertain
RocksDB errors retain engine uncertainty/fail-stop and committed-command recovery.
Only actual libraft completion after durable FSM application releases success. Recovery
never fabricates missing relationships, resets counters or repairs graph by assumption.

## Reads, complexity and limits

Unchanged [FILESYSTEM_READS.md](FILESYSTEM_READS.md) APIs observe created objects by
full composite, child name and basic ordered page; volume/root/anchor reads retain
semantics. Actual creation changes parent cursor generation atomically: old cursors
are ESTALE. Failed creates/retries leave them valid. Each read retains leader/barrier
consistency and one RocksDB view. Eight-entry administrative pages, extended-enumeration
refusal, cursor bytes and 4096-byte JSON bounds remain unchanged.

Successful creation staging uses at most **11 keyed gets**: governance 3, origin 1,
parent 1, dentry 1, counter 1, expected parent 1 and three record-absence checks. Repeated
relevant gets are intentional; no iterator/whole-directory/graph scan. Existing begin
adds applied-control and request gets (two for a new position/request); exact replay
verifies receipts instead. Five staged key/value pairs total at most **1583 bytes**
(directory with 255-byte name). Original request/result, receipt and applied control
add three bounded puts in the same batch. Existing engine limits stay 1024 staged writes,
4 MiB staged bytes, 1 MiB values, 4096-byte results and 128-byte identity components.
These are application encoding/staging bounds, not library cache/heap guarantees.
Per-operation work/memory is O(name+request length), bounded by codec/engine limits,
plus RocksDB LSM point/write costs. Graph-wide validation stays at startup, capture,
decode/install and final recovery boundaries.

## Compatibility

HGFS/HGFR, allocation/control/settings, HGRC envelope/old opcodes, manifest, bindings
and identities are unchanged. New authoritative opcode 58 requires **HGRP v7**, rejecting
v1..v6: older peers cannot deterministically apply it. Current checkpoint export is
**HGRS v4**, unchanged layout/checksum/caps; current decoder reads v1 without HGFS
and valid v2/v3/v4 graphs. V4 preserves established S1-3A operation-capability protection
after compaction, which otherwise removes the unknown opcode. Older readers can decode
individual records; that does not establish safe older writer/read capability sets,
mixed membership or source-only rollback. This is a capability boundary, not a cosmetic
commit-version increment.

Actual accepted S1-5A refuses retained opcode-58 history even if already applied and
refuses compacted v4. Its peer cannot join current voters; upgrading its same stores
catches up normally. Actual S1-5A committed bootstrap state upgrades without initialize.
Existing actual Stage 0/S1-2B upgrade/refusal tests continue. Coordinated all-member
stop/upgrade/restart preserves identities, bound stores, manifest and history, omitting
initialize/prepare. Rollback needs reviewed complete pre-upgrade backups. No migration,
adoption, history removal or compatibility weakening occurs.

## Verification and backlog

```sh
make -C hive/guard test-fs-create
SANITIZE=1 bash hive/guard/tests/run_fs_create_tests.sh
```

Unit tests use real RocksDB with explicit test log positions, not live consensus.
Isolated structural overflow/orphan-alias fixtures force bounds and partial staging
conflicts and are removed before graph validation. The standalone observer validates
only stopped private stores; no fixture writer is linked into a guard. A separately
linked allocation bridge submits the existing real reservation command for legitimate
gaps/exhaustion only; plain guard tests prove normal endpoint fencing. Actual ordinary
creations, elections, faults, failover, replay, compaction and checkpoint transfers use
real libraft/RocksDB processes. [S1_4A_RESULTS.md](S1_4A_RESULTS.md) records executed tests.

S1-4B additional types/attributes and S1-6A rename/hard-link contracts remain unapproved.
Content/CAS publication, physical allocation, symlinks/special objects, attribute updates,
rename/replacement/link/unlink/rmdir, foreign/junction/export/view/path traversal,
quotas/lifecycle/retention/GC, SQL adoption, client integration and production remain
unsupported. Future client pagination needs a separately measured scalable contract
rather than raising the eight-entry admin limit. Per-read barrier cost, batching/read-
index alternatives and leader scalability require separate design preserving real
linearizability. Checkpoint caps, synchronous export and indefinite receipt retention
remain production blockers. No validation or capacity limit was relaxed.
