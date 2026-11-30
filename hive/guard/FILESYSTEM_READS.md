# Authoritative filesystem metadata reads (S1-5A)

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


These S1-5A read implementations and their resource/consistency contracts are unchanged.
S1-4A now adds private ordinary creation, documented in
[FILESYSTEM_CREATION.md](FILESYSTEM_CREATION.md), with HGRP v7/HGRS v4 safeguards.
HGFS/HGFR/OID and allocation/control bytes remain unchanged; there are now 39 HGRC
opcodes, with no replicated read opcode. Reads add no SQL/physical lookup, database,
global object registry or production service. Bootstrap/volume creation is preserved.

## Private administrative request/response contract

Use the existing uid-owned mode-0600 Unix control socket, BE u32 byte length followed
by one bounded JSON object. Development/cluster-test only; this is trusted backend
testing, not principal/view/export authorization or an external filesystem protocol.
Inputs have exact allowed fields. IDs are exact unsigned JSON integers parsed from
text (not floating point), without signed narrowing; names and cursors are hex strings.
No raw key, key prefix, SQL query, placement or cluster override is accepted.

| Operation | Required input fields besides op | Optional fields |
| --- | --- | --- |
| fs_object_get | origin_volume_id, inode_id | None |
| fs_volume_get | volume_id | None |
| fs_anchor_get | None; uses governed configured cluster | None |
| fs_child_get | parent_origin_volume_id, parent_inode_id, name_hex | None |
| fs_dir_list | parent_origin_volume_id, parent_inode_id | limit, byte_limit, cursor, extended=false |

```json
{"op":"fs_object_get","origin_volume_id":2,"inode_id":11}
```

```json
{"op":"fs_child_get","parent_origin_volume_id":1,"parent_inode_id":11,"name_hex":"61ff"}
```

```json
{"op":"fs_dir_list","parent_origin_volume_id":1,"parent_inode_id":11,"limit":2,"byte_limit":640,"cursor":""}
```

Success has status=0, read_version=1 and consistency="linearizable". Object/child
responses carry the validated inode: complete oid, type/content, mode/uid/gid,
generation/size, internal ordinary_links/subdirectories, parent (null for regular
files) and explicit atime/mtime/ctime. Child responses also contain the dentry's raw
name_hex, complete parent/child, type and edge generation. Volume/anchor responses
contain their full logical record fields and root composite; no inferred ownership,
placement or attachment. Counts are internal, not final POSIX directory nlink.

Pages contain directory composite, generation, entries, entries_bytes, has_more and
cursor. Every basic entry is exactly name_hex, complete child and type. Extended
inode-attribute enumeration explicitly returns EOPNOTSUPP; use the clean typed API
extension point after separate review. No persistent duplicate attribute cache or
content/manifest/CAS/physical retrieval is introduced. Names preserve the accepted
case-sensitive raw-byte contract, including non-UTF-8; reject NUL, slash, '.' and '..'.
There are no persistent or synthesized dot/dot-dot entries, path resolution, junction
traversal or view-relative reinterpretation of a backing root's self-parent.

## Typed read responsibilities and error classes

`hive_guard_fs_read.c/.h` owns request/cursor validation, one short-lived view and
shared typed retrieval. `hg_fs_read_execute` requires the caller's committed read
barrier and the verified managed-store lifetime. It returns no partial result on error.
`hive_guard_fs_read_control.c/.h` owns bounded administrative parsing/formatting; the
existing control dispatcher delegates only the five named operations. Successful
network responses can only follow `hg_consensus_read_fs`, never direct execution.

- Object lookup directly encodes the INODE composite and performs one point read.
  It does not fetch an anchor, root, volume record, filename, membership or placement.
  Unattached volume roots and distinct origins sharing inode 11/13 remain separate.
- Volume lookup reads the keyed logical volume and verifies its root exists as a
  directory in the same view; it needs no attachment or physical assignment.
- Anchor lookup reads the configured-cluster anchor and its governance volume/root.
  If absent, a single HGFS-prefix seek distinguishes a valid uninitialized namespace
  (no HGFS) from an incomplete initialized graph. It never fabricates/bootstrap roots.
- Child lookup reads parent, exact parent/name dentry and the dentry's complete child
  identity. Validate parent directory/type agreement/canonical parent where relevant;
  do not infer child origin from the parent. Stored foreign ordinary edges/root aliases
  are outside the current managed graph and are integrity errors, not traversal.
- Basic enumeration reads the parent once and iterates only its DENTRY prefix. It
  validates each inspected record/key/value and current same-origin/root restrictions;
  it deliberately does not fetch child inodes. Existence/count/reverse-alias integrity
  is established at startup/recovery/checkpoints, not by extra per-entry lookups.

| Result | Meaning |
| --- | --- |
| EINVAL | Invalid ID/name/integer/request field/type |
| ENOENT | Requested object/volume/parent/name is absent |
| ENODATA | Anchor query in a valid uninitialized namespace |
| ENOTDIR | Existing parent is not a directory |
| EBADMSG | Malformed/oversized/invalid-checksum cursor or malformed hex |
| EPROTONOSUPPORT | Unsupported cursor schema |
| EXDEV | Cursor cluster, incarnation or directory mismatch |
| ESTALE | Directory generation differs; restart enumeration |
| E2BIG | Entry/byte/response resource limit violation |
| EOPNOTSUPP | Extended enumeration or unsupported operation |
| EAGAIN / ETIMEDOUT / EBUSY / ESHUTDOWN | Unavailable leader/barrier/request lifecycle; no authoritative result |
| EUCLEAN / EIO | Authoritative corruption/impossible observed relationship or storage error |

Expected outcomes are ordinary error responses. Stored codec errors (including unknown
record versions/invalid echoes/oversized persisted data) become EUCLEAN, never ENOENT.
A missing referenced root/child is corruption. The real adapter fail-stops with exit 74
on EUCLEAN/EIO before a successful response; retained state is not repaired/reinterpreted.
Read failures have no metadata mutation position, so no invented applied index/failure
receipt is persisted. Existing committed-mutation failure diagnostics remain unchanged.
Restart revalidates existing graph/history; persistent corruption is not silently healed.

## Read barrier and consistent-view boundary

`hg_consensus_read_fs` copies the fixed-size request into the existing heap/refcounted
job, supplies the current server incarnation and rejects invalid requests. Followers,
candidates and unready nodes return the existing not-leader result; no forwarding or
SQL/local fallback is implemented. The normal real Raft barrier must commit/apply.
The callback checks leadership/term against submission and actual commit/applied
positions, then captures one RocksDB sequence snapshot. Every related point read and
iterator uses its same read options. No logical writes can interleave on the Raft
thread between that committed barrier and view capture. The state at that applied
barrier is the read linearization boundary; concurrent later writes may follow it.
Queued higher-term/leadership loss produces an error when observed, not a stale
"current" success. Quorum loss cannot produce a successful new barrier-backed read.

The metadata mutex is held only while creating the consistent snapshot. Reads use
pinned values (checked before decode) and bounded iterator views; all read options,
pins, iterators and snapshots are released inside the operation. No per-client cursor
session or cross-page RocksDB snapshot is kept. A timed-out caller releases only its
job reference; the loop retains the job until the real late callback/shutdown. The
fault test forces this path and sanitizers verify cleanup. Existing local diagnostics
remain explicitly labelled local-diagnostic and are not authoritative read variants.

Read barriers/log maintenance may persist Raft barriers/checkpoints as before, but
reads do not update namespace attributes/atime, counts, allocators, results or durable
metadata applied positions. Tests compare authoritative metadata digests/positions
before and after reads. S1-3A creation may run concurrently; each read sees one complete
committed prefix, not partial volume/root/anchor changes.

## Enumeration bounds and cursor bytes

Defaults/maxima: 8 returned entries and 2048 bytes for the exact encoded entries JSON
array, including brackets/commas. Allowed limit=1..8, byte_limit=640..2048. The exact
shared basic-entry formatter is used for accounting and output. A valid maximum raw
255-byte name and two UINT64_MAX identity components encode to 616 bytes; 640 always
fits at least one valid entry with brackets. There is no permanently unreturnable
valid maximum entry. The decoder inspects at most P+1 records (P<=8), including one
lookahead to distinguish final/exact-boundary pages; iterator advances <=9 including
cursor skip. No whole-directory load, sorting, repeated scan from its beginning or
unbounded allocation occurs. A byte-limited page resumes before the unreturned entry.

Administrative response storage is 4096 bytes including C terminator: transmitted
JSON is at most 4095 bytes plus the existing 4-byte frame. Legal pages reserve ample
space for the 2048-byte array, at most 722 cursor hex characters and fixed metadata.
Requests stay within the existing 4096-byte JSON frame limit. Names max 255 bytes;
all request/result/page arrays are fixed sized. Library-internal RocksDB/OpenSSL memory
is not claimed to fit these application buffers.

HGFC cursor v1 uses explicit BE integers, no native struct layout:

| Offset | Field |
| --- | --- |
| 0 | HGFC magic (4) |
| 4 | u16 schema=1 |
| 6 | u16 reserved=0 |
| 8 | u64 governed cluster ID |
| 16 | directory OID (origin u64, inode u64) |
| 32 | directory inode generation u64, nonzero |
| 40 | raw last-name length u16 (1..255) |
| 42 | 32-byte incarnation digest |
| 74 | last returned raw name |
| end-32 | SHA-256 of all preceding cursor bytes |

Length is exactly 106+name_length, 107..361 bytes, administratively 214..722 hex
characters. Incarnation is SHA-256 of literal `HGFS.read.context.v1` without NUL plus
the existing group manifest digest (cluster-test) or existing validated store-pair
token (single-node development). No new persistent token, identifier layer, random
allocation, binding format or peer protocol is introduced. Group members share the
same manifest digest, so cursors survive eligible leader changes; a fresh independent
group reusing numeric cluster/directory IDs cannot accept an old cursor. Restart uses
the unchanged existing context. Store tokens are not copied into cursors verbatim.

Reject bad length/name/reserved fields/schema/checksum/context. Compare generation
against the snapshot parent before scanning. Resume by seeking the exact parent/name
key and skipping it if present; otherwise seek already positions strictly after that
raw name. Empty/final pages return has_more=false and cursor="". Checksums detect
accidental damage; they are not authentication. An administrator can construct a
valid continuation position; cursors grant no access and are not secret capabilities.

Future S1-4A and rename/link/unlink must atomically increase this directory inode
generation for every membership/name/child-identity/type-hint change, with entries,
reverse aliases and counts in the same transaction. Never wrap UINT64_MAX; conflict
or reject the mutation before modification. Conservative staleness for attribute-only
generation changes is acceptable. No separate enumeration generation schema is added.
A cursor cannot provide a multi-page snapshot if future writers violate that contract.
Client-visible POSIX counts, view/dot-dot semantics and authorization remain undecided.

## Access patterns, compatibility and limitations

For store size M and page P: object 1 point get; volume 2; initialized anchor 3;
child 3; page 1 parent get + one prefix seek + <=P+1 entry inspections. Expected point
lookup/seek cost follows RocksDB's index/LSM implementation; enumeration application
work O(P + encoded bytes), cursor work O(name length), fixed O(P_max) application
storage. No graph-wide check is placed on an ordinary read. Unit counters verify
basic enumeration makes exactly one inode get/page and bounded iterator advances,
including a 10000-entry / 1250-page directory fixture.

No HGRP/HGRS/HGRC changes are justified: these are local administrative reads through
existing committed barriers, not new replicated state. Only HGFC v1/read_version=1
are new ephemeral administrative encodings. S1-3A old-binary/upgrade/rollback protections
remain in force unchanged. Old guards may reject the new administrative op strings;
this is not a mixed-version Raft upgrade or metadata migration.

Actual authoritative tests use real Raft-created governance/additional roots and
native checkpoint/catch-up/restart/failover. Nonempty directories, aliases, max/raw
names and generation changes are explicitly isolated offline fixtures, since S1-4A
is not authorized. They do not demonstrate ordinary namespace creation. Extended
metadata enumeration is deferred. There is no junction/export/path/CAS/physical data
traversal, external principal authorization, Hi-Command/VFS integration, garbage
collection or production activation. Stop after S1-5A for review.

## S1-4A ordinary writer integration

[FILESYSTEM_CREATION.md](FILESYSTEM_CREATION.md) creates records observable through
these unchanged typed reads. Actual create invalidates parent cursors through atomic
generation updates; failures/retries preserve generation. Tests cover concurrent reads/
creates, raw paging and unattached roots without fixture substitution. Eight-entry
pages and extended refusal remain. Future administrative-versus-client pagination
and authoritative read-barrier scalability need separate contracts/measurements.

## S1-4B type-aware reads and readlink

Object/child responses include target length or device components where applicable,
without target bytes. READ_LINK/fs_readlink separately returns exact target bytes by
OID via the same leader/barrier/snapshot mechanism. Nonsymlink returns ENOLINK; no
resolution. Basic enumeration keeps one parent get, prefix scan, eight entries and no
per-entry inode read. Long target retrieval uses only the explicit bounded extension
in [FILESYSTEM_SPECIAL_OBJECTS.md](FILESYSTEM_SPECIAL_OBJECTS.md); ordinary limits stay.

## S1-6A cursor effects

Link invalidates destination parent; actual rename invalidates one/two parents and
conservatively the moved directory itself. Failures/no-ops/retries do not repeat bumps;
unrelated directory cursors remain valid. One consistent page never exposes provisional
source removal/destination insertion. Frames/page sizes and read implementations stay
unchanged. [FILESYSTEM_NAMESPACE_MUTATIONS.md](FILESYSTEM_NAMESPACE_MUTATIONS.md) documents
child-OID/parent/child-generation guards for stale-sensitive ordinary relationships.
