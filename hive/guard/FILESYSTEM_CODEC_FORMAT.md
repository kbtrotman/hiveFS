# S1-2A portable identity and foundational record codecs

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


Scope: standalone codecs introduced by accepted S1-2A `f58e012b`, based on S1-1
`28b34664`. S1-3A now uses these unchanged codecs for narrowly authorized logical
volume/root bootstrap and creation; S1-4A also uses them for private empty-file and
ordinary-directory creation. Other namespace writers and external RPCs remain disabled.
S1-2B integrates these unchanged bytes with graph/checkpoint/recovery validation in
[FILESYSTEM_GRAPH_VALIDATION.md](FILESYSTEM_GRAPH_VALIDATION.md). Managed records are now created only by the narrow S1-3A/S1-4A authoritative operations
and isolated tests; no legacy owner dataset is adopted. Existing
Stage 0 record schemas are unchanged; checkpoint/peer compatibility advances explicitly.

Implementation: [hive_guard_fs_codec.h](hive_guard_fs_codec.h) and
[hive_guard_fs_codec.c](hive_guard_fs_codec.c). These decoded C structs are not a
serialized ABI. No packed/native struct bytes are written to a record; integer fields
use explicit encodings. All format integers are unsigned BE except timestamp seconds,
which are explicit signed 64-bit two's-complement BE. Scalar widths/8-bit bytes have
compile-time assertions. No DB, allocator, transaction, consensus, clock or operating-
mode dependency is introduced.

## Architectural amendments and responsibility map

Logical volumes have existence/root/namespace/identity independent of node, disk, KV
instance, pool, tier or physical capacity reservation. Future storage policy may affect
placement without re-identifying objects. Origin is immutable allocation identity,
not necessarily administrative/user/group ownership, billing, access/parent volume or
physical policy. Those deferred policies have no guessed fields in these codecs.

The governed **global object lookup namespace** is the INODE key family keyed directly
by `(origin_volume_id,inode_id)`. It does not require global/volume-root traversal,
filename, current presented volume membership or placement knowledge. The namespace
anchor separately chooses the presented logical global filesystem entry point. There
is no redundant global registry. Direct addressability is not permission to access;
external authorization, view/export and object ownership checks remain future gates.

| Responsibility | Implemented now | Deliberately outside this module |
| --- | --- | --- |
| Identity | hg_fs_oid_valid/equal/encode/decode; full composite keys | Allocation/existence, authorization, cross-cluster federation |
| Key/name rules | hg_fs_name_validate, key_validate/encode/decode, prefix_encode | KV lookup/scan, enumeration cursors, namespace mutations |
| Logical volume/root/anchor | Portable root and generation descriptors | Bootstrap, physical assignments, policy engine, administration/retirement |
| Inode/ordinary relationships | record_validate/encode/decode; independent parent/child origins and reverse alias representation | Graph reads, alias count updates, content/version publication, junction creation |
| Recovery/adoption | Shared record codec reused by S1-2B classifier and graph validator | Checkpoint/recovery orchestration and future operation-specific transaction checks |

Future junctions may target any eligible global directory composite, including another
volume's root. OID/key representation already accommodates those targets. No junction
family, proxy identity, export schema or mutation is allocated here. Attaching/moving/
removing such a relationship must not inherently reparent/re-identify/copy/relocate its
target or increment ordinary directory hard-link counts. Its persisted schema and
view/mount behavior belong to separately approved volume-management work.

## Identity and name domain

OID is exactly 16 encoded bytes: origin_volume_id:u64 followed by inode_id:u64.
Origin zero is invalid (the existing zero cache-volume convention is preserved).
Inode IDs 0..10 are invalid in this persistent domain; 11 identifies a volume root,
12..UINT64_MAX ordinary objects. Both integers can reach UINT64_MAX. Two inode numbers
that match but have different origins remain distinct. No UUID, hash, truncation or
physical ID substitutes for either field. Kernel/VFS local IDs remain separate.

Names are explicit byte arrays with length 1..255. Reject NUL, slash, '.' and '..'.
Accept non-UTF-8 and other raw bytes; compare case sensitively without normalization.
A decoded name has no required C terminator. A stored ordered key uses a final NUL,
which is unambiguous because NUL cannot occur within a valid name. The value separately
contains a BE u16 name length. There is no length prefix in the ordered name portion.

## Key format v1

All keys start with this exact 7-byte header:

| Offset | Field |
| --- | --- |
| 0..4 | bytes `00 48 47 46 53` (NUL HGFS) |
| 5 | key schema u8=1 |
| 6 | kind u8: 1 volume, 2 inode, 3 dentry, 4 ordinary alias, 5 namespace anchor |

These keys are distinct from NUL-HGTX, gs and all legacy ASCII families. Unknown
magic/schema/kind is rejected, without legacy fallback. S1-2B adopts these five
families for validated checkpoints/recovery only; no legacy adoption or writer.

| Kind | Bytes after header | Complete length |
| --- | --- | --- |
| VOLUME (1) | volume_id:u64, nonzero | 15 |
| INODE (2) | OID | 23 |
| DENTRY (3) | parent OID, name bytes, terminal NUL | 24 + name length (25..279) |
| ALIAS (4) | child OID, parent OID, name bytes, terminal NUL | 40 + name length (41..295) |
| ANCHOR (5) | cluster_id:u64, nonzero | 15 |

`hg_fs_prefix_encode(DENTRY,parent)` produces the 23-byte parent prefix. For ALIAS,
its OID is the child, producing a child-alias prefix. These are scan prefixes, not
complete decodable keys. All parent fields are fixed-width before name bytes, so
RocksDB bytewise ordering is ascending composite then raw-byte name order; a shorter
name sorts before its extension via terminal zero. For example `a`, `a\\x01`, `aa`,
`a\\x80`, `\\x80`, `\\xff` have that order. Length-first ordering is not used.
Alias order is child composite, parent composite, then raw name. Different origin
volumes/parent IDs cannot share an exact parent prefix.

The anchor's cluster ID scopes one governed group's presented namespace. It is not
part of the inode lookup key or an added inode-identity layer, and does not solve
independent-cluster numeric volume collisions.

## Value envelope v1

| Offset | Width | Meaning |
| --- | --- | --- |
| 0 | 4 | ASCII HGFR |
| 4 | u16 | schema exactly 1 |
| 6 | u8 | kind, must equal key kind |
| 7 | u8 | reserved, exactly zero |
| 8 | u32 | reserved envelope flags, exactly zero |
| 12 | u32 | exact payload byte length |
| 16 | payload | no implicit padding or trailing bytes |

Maximum complete value is 317 bytes, key 295 bytes. Validate declared and actual
lengths before accessing fields. No checksums/authentication are invented here;
portable local validity is not a proof of trusted origin, relationship correctness
or durable publication. Future graph/recovery integration preserves existing Raft
receipts/checkpoint integrity and storage-error rules.

### Volume and namespace anchor (each 48 bytes total)

VOLUME payload: volume_id:u64, root OID, metadata_generation:u64.
Require nonzero volume/generation and root exactly `(volume_id,11)`. The volume ID
must equal its key. No node, disk, pool, capacity, placement, quota, administrative-
owner or retirement fields are assigned.

ANCHOR payload: cluster_id:u64, root OID, metadata_generation:u64.
Require nonzero cluster/generation and valid root with inode 11. Cluster must match
the key. Configured-cluster binding and volume/root existence are enforced by S1-2B checks.
No extra root identity is created: the referenced object is an ordinary INODE directory.

### Foundational inode (116 bytes regular; 132 bytes directory)

The v1 payload has these absolute value offsets:

| Offset | Field |
| --- | --- |
| 16 | OID (16 bytes), exactly matches key |
| 32 | object type u8: 1 empty regular file; 2 directory |
| 33 | content state u8: 1 EMPTY for regular file; 0 NONE for directory |
| 34 | canonical-parent-present u8, exactly 0 or 1 |
| 35 | reserved u8, zero |
| 36 | mode u32: permission/special bits only, mask 07777; object type is separate |
| 40 | uid u32 |
| 44 | gid u32 |
| 48 | metadata_generation:u64, nonzero |
| 56 | size:u64, must be zero in this foundational subset |
| 64 | ordinary_links:u64 |
| 72 | canonical subdirectories:u64 |
| 80 | atime seconds:i64 + nanoseconds:u32 |
| 92 | mtime seconds:i64 + nanoseconds:u32 |
| 104 | ctime seconds:i64 + nanoseconds:u32 |
| 116 | parent OID only when present (directory) |

Each nanosecond field is 0..999999999; seconds support the entire i64 range without
implementation-dependent unsigned-to-signed overflow. ctime is change time, not a
new birth-time field. No clock is read by encode/decode. All u32 UID/GID values are
representable; this is not proof that a principal exists or that a caller may set it.

Regular files require ordinary inode ID >=12, EMPTY, no parent, zero subdirectories
and zero size. Their ordinary link count can be any u64 including zero; zero does not
establish deletion eligibility. The absent decoded parent must be `{0,0}` and has no
serialized bytes. Ordinary files have **no authoritative filename** field.

Directories require NONE, a valid canonical parent and zero size in this subset.
A root inode 11 requires self-parent and zero ordinary parent links. Other directories
require a different valid parent and ordinary_links=1. Parent origin is independent
of the inode's origin: foreign-parent representation is supported, not a cross-volume
mutation. Subdirectory count is an internal u64; this codec performs no increment or
POSIX nlink derivation. Later mutations must check overflow/client limits and verify
counts against the graph. View/retention holds are not encoded as directory hard links.

No complete symlink-target, special-object, nonempty-file, version-head, manifest or
lifecycle schema was approved. V1 rejects other object types and nonzero content sizes
rather than serialize guessed fields or incomplete symlinks. OID and INODE keys are
type independent, so future symlinks retain exactly this global identity/lookup path
when their payload contract is approved. No extra identity layer is needed. A future
extension must use explicitly reviewed compatibility/schema rules, not trailing fields
accepted by an old decoder.

### Dentry and reverse ordinary alias (63..317 bytes total)

Both value payloads have the same fields, with distinct envelope kinds:

| Offset | Field |
| --- | --- |
| 16 | parent OID |
| 32 | child OID |
| 48 | child object-type hint u8 (1 regular, 2 directory) |
| 49 | three reserved zero bytes |
| 52 | metadata_generation:u64, nonzero |
| 60 | name length:u16 (1..255) |
| 62 | exactly that many raw name bytes |

Both origins are independently encoded. Parent != child; a root child hint must be
directory. DENTRY key echoes parent/name; ALIAS key echoes child/parent/name. All
fields actually duplicated in the key must match the value. Dentry child is a value,
so changing it to another locally valid composite does not constitute a key/value
identity mismatch; authorization/old-child/generation checks are later transaction
work. Multiple distinct name/parent keys can reference one child composite.

Local validation cannot prove that records exist, types agree across records, counts
match aliases, roots are protected from ordinary attachments, parents are acyclic,
volume ownership is valid, or the same-volume initial mutation restriction was applied.
A locally representable foreign reference or root target is not an implemented move,
hard link or junction. Matching primary/reverse records, operation preconditions and
whole-graph validation belong to S1-2B and later namespace transactions.

## API, errors and activation boundary

Encode/decode never mutate metadata. Caller-provided pointers must be valid; output
buffers/length pointers must not overlap. Encode failure leaves bytes and written
lengths unchanged. Decode builds a private temporary and publishes the decoded object
only on complete validation, including key/value agreement. Native padding, unused
name capacity and enum size do not enter canonical bytes.

Negative errno classes: EINVAL invalid native argument/local native field;
ENOSPC insufficient output capacity; EMSGSIZE truncated input; E2BIG oversized input
or bounded field; EPROTONOSUPPORT unknown magic/schema; EOPNOTSUPP unsupported kind,
object type or nonempty content; EBADMSG malformed bytes/reserved fields/name/length
or key/value mismatch; EFAULT indicates an internal encoder size-invariant failure.
All nonzero results are failures; no fallback to native layouts.

Future operations reuse these validators/codecs and the existing transaction/allocation
engine after a reviewed typed HGFS staging interface; the generic transaction API still
rejects NUL-prefixed application keys. This module has no commit method. S1-2B adds
classification and complete graph/recovery validation, documented in
[FILESYSTEM_GRAPH_VALIDATION.md](FILESYSTEM_GRAPH_VALIDATION.md). The classifier test
now checks all five families and anchor cluster mismatch without opening a store.
S1-2A bytes, HGRC commands, old record/counter schemas, limits and retention are unchanged;
Current S1-3A compatibility is HGRP v6 / HGRS v3; see
[FILESYSTEM_BOOTSTRAP.md](FILESYSTEM_BOOTSTRAP.md). Its typed transaction interface
creates only logical volumes, reserved roots and the explicit bootstrap anchor.
Ordinary namespace mutations and external filesystem RPCs remain disabled.

## Verification entry points

```sh
make -C hive/guard test-fs-codec
SANITIZE=1 make -C hive/guard test-fs-codec
make -C hive/guard test-stage0
SANITIZE=1 make -C hive/guard test-stage0
```

The new suite uses seven independently specified golden key/value pairs (all five
families, regular/root/foreign-parent directory), plus OID golden bytes. Native and
packed/short-enum builds run the same tests and compare byte vectors. Each build
covers 775 truncated record/key prefixes, 5000 deterministic arbitrary frames and
7000 valid-frame mutations; accepted mutations must re-encode canonically, failed
decodes must leave output untouched. Dedicated cases cover maximum identities,
reserved IDs, signed timestamp limits, owner/mode/count/name bounds, raw-byte order,
parent/child prefix isolation, aliases, record/key disagreement and unsupported fields.
These are codec/fence tests, not namespace creation or graph validation tests.
Exact executed results, warnings and remaining limitations are in
[S1_2A_RESULTS.md](S1_2A_RESULTS.md).

## S1-4A unchanged record encoding

[FILESYSTEM_CREATION.md](FILESYSTEM_CREATION.md) uses accepted empty-regular/directory
records and relationship generation 1. Independent parent/child fields, HGFS/HGFR
bytes and widths are unchanged; opcode-58/HGOR are separate operation encodings.

## S1-4B additive type payloads

[FILESYSTEM_SPECIAL_OBJECTS.md](FILESYSTEM_SPECIAL_OBJECTS.md) gives absolute offsets
and portable type-specific suffixes. Regular/directory/key bytes remain unchanged;
HGFR v1 adds type 3/4/5/6 and inline-target state 2. Max value is 4213, not old dentry
max 317. Nonempty ordinary files remain unsupported. Native/packed independent new
record goldens and accepted old golden vectors execute together.
