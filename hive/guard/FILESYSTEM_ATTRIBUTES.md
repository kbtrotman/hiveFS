# Atomic permitted attributes (S1-4B)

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


Private `fs_setattr` changes stored inode attributes only, through real Raft and the
existing synchronous RocksDB transaction engine. It supports all six reviewed types
and reserved roots, without changing identity, type, ancestry, links/counts, logical
size, content/target/device identity, allocation, relationships or volume/placement policy.
No generic typed inode overwrite or external authorization service is exposed.

## Input and deterministic policy

Required JSON fields: op, request_id (1..128 bytes), origin_volume_id, inode_id,
mask (nonzero, <=31), changed_seconds (i64), changed_nanoseconds (u32 <1000000000).
Optional expected_generation is positive u64; absent flag 0/value 0, present flag 1/
nonzero value. Selected fields must be present; unselected fields must be absent,
even if zero. Unknown fields/mask bits, missing selected halves, invalid mode/times,
caller ctime/size/target/device/identity replacements reject before proposal and in
replicated validation. Explicit zero is a valid selected value.

| Mask | Selected JSON fields | Portable widths |
| --- | --- | --- |
| 1 | mode | u32 permission/special bits 0..07777 |
| 2 | uid | u32 |
| 4 | gid | u32 |
| 8 | atime_seconds, atime_nanoseconds | i64/u32 |
| 16 | mtime_seconds, mtime_nanoseconds | i64/u32 |

Any combination can be one transaction. Ordinary regular/directory/FIFO/device modes
permit all 07777 bits as stored administrative attrs. Symlinks stay fixed 0777: selecting
0777 is valid/no-op, selecting another mode is durable conflict 65548. UID/GID changes
are explicit replacements, not origin or billing ownership changes. If either **actually
changes**, clear stored setuid/setgid (06000) after applying selected mode, including
when mode is also selected. Sticky remains. This conservative policy is explicit and
not a partial Linux credential/permission implementation. Creation keeps its approved
admin mode policy. No umask/setgid inheritance, ACL, security label or external
credential mapping is inferred; future clients require independently reviewed rules.

Check optional expected generation before no-op comparison. If effective selected
attributes (after privilege clearing) are unchanged, return changed=false/original
generation, preserve ctime and all inode bytes, and persist only deterministic controls.
Operation time alone is not a mutation. This no-op remains valid at UINT64_MAX.
An empty mask is invalid. For an actual change, reject generation MAX (65543), otherwise
increment exactly once and set ctime to replicated changed_seconds/nanoseconds. Preserve
atime/mtime unless selected; clocks are never consulted. Same request returns original
result and never repeats gen/time updates. Admin timestamps need not be monotonic.

Directory attribute changes increment that directory's existing generation and thus
conservatively invalidate its enumeration cursors. Updating a child attribute changes
only that child inode: parent membership/name/identity/type-hint is unchanged, so parent
generation, relationship generations and cursor validity stay unchanged. Roots may
receive these attrs, retaining reserved OID/type/self-parent and volume relationships.

## Command, result and atomic boundary

**60 FS_SETATTR**, HGRC envelope v1 unchanged. BE payload in exact order:
schema u16=1, reserved u16=0, request_length u16/R bytes, cluster u64, target origin u64,
target inode u64, mask u32, expected-present u8, expected-generation u64, mode/uid/gid
u32 each, atime then mtime then operation time (each i64 seconds + u32 nanos).
Unselected replacements encode all zero, not arbitrary ignored payload. Payload is
91+R; maximum canonical command 235 bytes, aligned 240. Existing bounds/version and
canonical fingerprint checks apply. Persistent idempotency domain is fa+cluster:u64 BE,
separate from creation fo. Same contents replay original result; reuse conflicts (6).

Successful **HGAT v1** is exactly 40 bytes: magic HGAT (4), BE schema u16=1/reserved
u16=0, OID16, generation u64, changed u8 (0/1), seven zero reserved bytes. Generation
is positive; changed=true requires >=2. JSON returns status/outcome, actual index,
original_index, replayed, complete oid, generation and changed. Failure placeholders
are zero and never a valid identity; always check outcome.

65538 = uninitialized, 65539 = origin volume absent, 65546 = target absent, 65547 = stale
expected generation, 65548 = forbidden symlink mode, 65543 = generation exhausted;
existing typed expected-value conflict 3 and request reuse 6 remain. These business
conflicts are durable results without data updates. Storage/corruption/codec failure
is not a business success. Timeouts/leadership loss remain unknown outcome; retry same
ID/contents. Follower/unready requests refuse, with no stale/SQL fallback.

Shared governance and typed target reads occur under the existing transaction lock.
`hg_meta_txn_fs_setattr` validates expected canonical parent-independent inode bytes,
constructs only permitted changes and re-encodes through the codec. It cannot replace
immutable fields. One sync-WAL batch contains changed inode (if any), request/result,
receipt and actual Raft position. No counters/dentries/aliases are staged. A later
business conflict discards a provisional inode update; uncertain persistence fails
stop and retains committed history. Success follows actual libraft durable FSM apply.
Recovery neither repairs attrs nor fabricates objects.

Expected successful data path: six point gets (governance 3, volume 1, target 1, exact
expected inode 1), plus two existing transaction-begin control/request gets. One data
write plus three controls; no-op/conflict zero data writes plus controls. Maximum
staged inode key+value is 4236 bytes. HGAT40 fits existing 4096-byte result cap. No
iterator/whole-directory/graph scan; application work/memory O(record size), <=4213
serialized bytes, plus existing engine/library costs. Graph-wide validation remains at
startup/checkpoint/completed recovery. No resource cap or persistence guarantee changed.

Compatibility, transport, type payloads and actual verification are in
[FILESYSTEM_SPECIAL_OBJECTS.md](FILESYSTEM_SPECIAL_OBJECTS.md) and
[S1_4B_RESULTS.md](S1_4B_RESULTS.md). Attribute requests use only the unchanged 4096-byte
legacy frame, not the narrowly allowed large-target extension. Production remains
disabled. S1-6A namespace mutation/root protection, inheritance/ACL/security/client
semantics, content/truncation and lifecycle/GC remain separate unapproved work.
