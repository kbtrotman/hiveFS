# Special-object metadata (S1-4B)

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


Private administrative creation now supports symlink (3), FIFO (4), character-device
(5) and block-device (6), in addition to accepted empty regular (1) and directory (2).
Hard links are relationships, not inode types; junctions remain unimplemented identity-
based namespace relationships. Socket metadata/endpoints are not supported. No pipe
communication, device opening/I/O/host mapping, path following or ordinary content is
implemented. Production remains disabled; the uid-owned Unix socket is trusted backend
access, not external principal authorization.

## Records and identity

HGFS keys and HGFR v1 envelope/base fields remain unchanged. All objects use immutable
(origin_volume_id:u64,inode_id:u64); no separate symlink identity/global registry.
Independent parent/child origins remain in relationship schemas, while this operation
creates only in the parent's origin. Unattached logical volume roots are valid parents.
Root (V,11) stays a directory; ordinary allocation starts at 12 and respects high-water.

HGFR header is 16 bytes. The unchanged common inode fields end at absolute offset 116:
OID at 16, type/content/has-parent/reserved at 32/33/34/35, mode/uid/gid at 36/40/44,
generation/size/ordinary-links/subdirectories at 48/56/64/72, atime/mtime/ctime at
80/92/104 (each i64 seconds + u32 nanoseconds). All integers are explicitly BE.

| Type | Content and size | Suffix after common fields | Full value bytes |
| --- | --- | --- | --- |
| Regular 1 | EMPTY=1, size 0 | None, unchanged | 116 |
| Directory 2 | NONE=0, size 0 | Canonical parent OID16, unchanged | 132 |
| Symlink 3 | INLINE_TARGET=2, size=target length | u16 length L + L raw bytes | 118+L, maximum 4213 |
| FIFO 4 | NONE=0, size 0 | None | 116 |
| Character 5 / block 6 | NONE=0, size 0 | u32 major + u32 minor | 124 |

Nondirectories have no canonical parent/subdirectory count. New objects have generation
1, incoming alias count 1, no authoritative filename. Symlink targets are 1..4095 raw
pathname bytes without NUL. Absolute, relative, slash/dot/dot-dot, dangling, self and
cyclic strings and non-UTF-8 bytes are valid. No existence check, normalization or
resolution occurs at create, lookup, checkpoint or recovery. Targets are not graph
edges, manifests or CAS objects; in-place target modification remains forbidden.
Symlink mode is fixed 0777; other types accept permission/special bits 0..07777, default
0644 for these special nondirectories. UID/GID are u32, default 0/0. No umask, inheritance
or runtime authorization is inferred. All child times use the replicated creation time.

Device components independently support 0..UINT32_MAX. No native dev_t or Linux structs
are serialized. Device numbers need not identify the same device on different hosts.
Future clients must separately check native representability without truncation,
mount/node restrictions and device access authorization. Stored numbers grant no host
access. FIFO has no device fields or persistent stream. Inactive payload fields must
have zero lengths/device components; unknown types/content, bad suffix/size/reserved
fields, NUL/empty/oversized targets and extraneous encoded bytes refuse.

## Shared creation and command 59

`fs_create_special` accepts the existing fs_create fields plus target_hex (symlink
only) or both device_major/device_minor (device types only). Type strings are symlink,
fifo, character, block. Required creation seconds/nanoseconds and optional expected
parent generation preserve existing rules/defaults; modes for symlinks must be 0777.
Missing/extraneous type payloads and unknown fields reject, not truncate. Caller cannot
select an inode ID or child origin. Regular/directory use unchanged fs_create/opcode 58.

**59 FS_CREATE_SPECIAL** uses the same explicit schema-1/reserved-zero common payload
as opcode 58, with type restricted to 3..6, then the type-specific suffix: symlink
u16 length+target; FIFO none; device u32 major/minor. The unchanged HGRC v1 envelope
and zero transport alignment rules apply. With request R and name N, common payload
is 66+R+N; symlink adds 2+L, device 8. Maximum canonical command is **4562 bytes**,
maximum libraft-aligned entry 4568. Opcode-58 bytes and its type restrictions/replay
are preserved: actual accepted 39-command vectors are compared byte-for-byte.

Both creation commands share fo+cluster:u64 idempotency scope and existing HGOR v1
32-byte success (child OID and original resulting parent generation). Request reuse
across opcodes/content conflicts. Same request returns its original result. They share
`create_stage`, governance/parent/name/generation checks, typed reservation, construction,
`hg_meta_txn_fs_create_child`, parent update and existing deterministic controls. No
second engine or typed overwrite exists. New types increment parent generation and
mtime/ctime, preserve atime/incoming links, and never increment immediate subdirectories.
Inode/dentry/reverse alias generation 1, counter and parent updates commit together.
No additional allocation is durable on conflict; no CAS/physical allocation occurs.
See [FILESYSTEM_CREATION.md](FILESYSTEM_CREATION.md) for common outcomes and atomicity.

## Typed reads and bounded transport

Object/child reads return ordinary metadata and new type hints, target_length for
symlinks and major/minor for devices. They do not return target bytes. Basic pages
still read one parent and one dentry prefix, with no per-entry inode/target retrieval;
eight-entry/2048-byte page limits and cursor semantics are unchanged.

`fs_readlink` takes exactly op, origin_volume_id and inode_id. New typed READ_LINK
uses the existing real leader/barrier and one consistent RocksDB view, with one inode
point get. Success returns read_version=1, linearizable, complete oid, target_length
and target_hex. Hex is exact raw data without a counted terminator. Errors distinguish
EINVAL (-22) identity/input, ENOENT (-2) absence, ENOLINK (-67) nonsymlink, EOPNOTSUPP
(-95) unsupported request, E2BIG (-7) response bound, EUCLEAN corrupt metadata, EIO
storage and existing not-leader/timeout. Corruption/I/O fail-stop before success;
recovery verifies stores normally. No read writes metadata or follows a target.

Legacy control frames remain unmarked BE u32 JSON lengths 1..4096; ordinary response
storage remains 4096 (<=4095 bytes transmitted). Full-length hex targets cannot fit.
A narrow explicit extension sets bit31 of the existing length: low31 is JSON length,
**1..12288**. Its fixed input buffer is 12288 and response buffer 12289, transmitting
at most 12288 bytes with an ordinary BE u32 response length. Only fs_create_special
and fs_readlink are admitted by this extended path. Other operations explicitly
return unsupported. Unmarked oversize frames and marked >12288 close without dispatch.
Short special/readlink requests also work in legacy framing; a long readlink response
there returns E2BIG. No silent truncation or general client protocol is introduced.

A maximum-target response with max u64 identity is 8365 JSON bytes; maximum supported
create fields fit the 12288 bound. Parsing retains the existing bounded JSON reader
and strict field/type checks. The shared parser retains depth <=16 and <=4096 nodes;
input here is additionally <=12288 even though its global ceiling is 64 KiB.
Existing mode-0600/UID ownership, socket deadlines and
sequential service lifecycle remain. No unbounded frame allocation or widened ordinary
operation limit is added. Tests exercise 4095-byte creation/retrieval, old-frame refusal,
response limit errors and over-limit extended frames.

## Checkpoints, compatibility and resources

Graph validation retains root/volume/anchor/counter/aliases/type/count/ancestry invariants.
It traverses only canonical directory parent identities. Inline targets are never
ancestry and devices are never physical placement. Existing O(N log N) graph algorithm
and 32-byte-per-record node workspace are unchanged, with bounded larger local decoded
objects. HG_FS_MAX_VALUE grows from old maximum dentry 317 to 4213; dentry/key limits
remain 317/295. Decoder/txn/snapshot/read buffers follow the shared bound. Global
32 MiB/131072-record checkpoint caps, 1 MiB transaction value, 4 MiB staged data and
retention rules are unchanged. New graph capture/install still uses existing atomic
sync-WAL replacement, prefix/counter checks and fail-stop recovery; no repair/adoption.

Peers require **HGRP v8**, excluding v1..v7 unable to apply 59/60. Current checkpoint
export is **HGRS v5**. Layout/checksum/caps are unchanged; current decoder reads v1/no-HGFS
and original-type v2/v3/v4 graphs. Pre-v5 artifacts with new inode types reject even
if resealed. New record types use unambiguous added HGFR v1 type/content values; old
regular/directory golden bytes, keys, allocation/control and bindings remain unchanged.
Version/capability gates follow existing coordinated-upgrade/compacted-history policy,
not a cosmetic commit number: old unknown commands must not disappear under compaction
and silently permit old writer/read capabilities. Attribute-only new history has the
same requirement even without new types.

Actual accepted S1-4A rejects new graph records, retained commands and v5 snapshots;
its live peer is isolated. Same-store all-current upgrades preserve old bootstrap
and command results. Stop/upgrade/restart all members, preserving identities, manifest,
bindings and stores, without initialize/prepare. No mixed peers or source-only rollback;
use reviewed complete pre-upgrade backups. Do not discard history or migrate metadata.

Creation staging still uses at most 11 relevant keyed gets plus two existing begin
control/request gets. Five data writes plus three controls commit together; worst
symlink staged key/value total **5664 bytes**. Attribute/read costs are documented in
[FILESYSTEM_ATTRIBUTES.md](FILESYSTEM_ATTRIBUTES.md). Application work is O(name+target+
request length), bounded; no namespace scan per operation. Native decoded inode=4248,
record=4256, read result=7280 and RaftCmd=6080 bytes in executed unit builds. Pure packed
codecs use different C sizes but identical goldens. Temporary codec/txn/read fixed buffers
are O(4095); RocksDB/libraft caches and JSON parser overhead are not included in these
sizeof figures. Production graph workspace remains ~4 MiB at record cap; decoded objects
are reused, not retained per row. The scale-test-only fixed-value row fixture grows
roughly to 518 MiB for 120005 rows; this is not production validator workspace.

Deferred: target replacement/traversal, runtime special-object access, sockets, content,
rename/link/unlink, junction/export/foreign relationships, principal authorization,
ACL/xattrs/security labels, client/Hi-Command/kernel integration, snapshots/GC, migration
and production. Review [S1_4B_RESULTS.md](S1_4B_RESULTS.md) before S1-6A.
