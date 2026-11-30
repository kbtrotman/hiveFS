# S1-1: proposed namespace and ownership contracts

S1-7A current lifecycle/removal/replacement contract is in
[FILESYSTEM_LIFECYCLE.md](FILESYSTEM_LIFECYCLE.md): active HGFR v1 bytes are preserved,
retained INODE values use explicit v2, peers HGRP v10 and exported checkpoints HGRS v7.
Private unlink/rmdir and explicit replacement retain objects forever; no resurrection,
reclamation or production activation. Historical stage/version descriptions below
remain their original context.

**S1-1 proposals, amended by the approved S1-2A requirements below.**
Established requirements are marked E; recommendations R require approval under the
D-numbers in [S1_1_REVIEW.md](S1_1_REVIEW.md). Source facts are F01–F14 in
[FILESYSTEM_METADATA_INVENTORY.md](FILESYSTEM_METADATA_INVENTORY.md). The record
relationships are in [FILESYSTEM_RECORD_MODEL.md](FILESYSTEM_RECORD_MODEL.md).

## Approved S1-2A amendments: logical volume and global object domains

These amendments supersede conflicting S1-1 recommendations. A logical volume is a
filesystem/administrative entity independent of nodes, disks, KV instances, pools,
placement or physical-capacity reservations. Its existence/root/namespace/inode
identity never requires physical assignment. Future storage policy may constrain
placement without changing identities; no policy engine is implemented here.

Distinguish global **object lookup**, the presented logical global filesystem tree,
individual volume namespaces, origin identity, administrative ownership, access/view
context and physical placement. Within the governed group, an INODE key containing
only the complete `(origin_volume_id:u64,inode_id:u64)` directly resolves an object.
It needs no root/path/filename/current-volume membership or placement knowledge.
The composite-keyed family is the global lookup namespace; no redundant registry is
needed. Addressability grants no permission: future external lookup must apply object,
principal, export and view authorization independently of locating that key.

Origin is the immutable allocation/identity domain, not necessarily current billing,
user/group owner, access/parent volume or storage policy. The parent directory owns
its name entry; the referenced object retains its origin. Final transfer, charging,
retirement and retention policies remain deferred. Never finally destroy an origin
volume while globally reachable or retained objects depend on that domain.

The governed namespace anchor and self-parent backing volume roots are approved.
Each `(V,11)` root is an ordinary globally addressable directory object. The anchor
selects a presented namespace entry point; it is not required for global object lookup.
Ordinary non-root directories have one canonical parent. Future junctions may target
any eligible globally addressable directory, including another volume's root, through
an explicit view relationship. Attaching/moving/removing a junction does not inherently
replace the target, change origin/canonical parent, copy content, move physical data
or increment ordinary directory hard-link counts. Canonical ancestry and view-specific
traversal/confinement stay separate. Junction schema/operations and advanced volume
management are deferred beyond this Stage 1 foundation; their requirements remain in
the roadmap/backlog. One authority per existing Raft group is approved; unresolved
imports and independent-cluster federation remain unsupported.

S1-2A authorizes portable foundational codecs only. No writer, RPC, mutation opcode,
managed checkpoint adoption, migration, storage policy or namespace traversal is
activated. See [FILESYSTEM_CODEC_FORMAT.md](FILESYSTEM_CODEC_FORMAT.md) for the actual
bounded subset; wider future record tables below do not reserve implemented fields.


## Identity and allocation domain (E; D01/D02)

An inode is identified by `(origin_volume_id:u64, inode_id:u64)`. Both integers use
explicit unsigned encodings. Zero origin volume is reserved for client cache use;
ordinary inode reservations start at 12. A directory/root/symlink uses this same
mechanism. No inode UUID, independent directory UUID, hash-derived inode identity,
path-derived identity or truncated composite is introduced.

Origin records the allocation/ownership domain at creation, not the volume containing
the latest directory name. Renames, hard-link aliases and permitted moves retain it.
Content updates change metadata/content generations, not that pair. Two logical
inodes with identical bytes remain distinct and may reference the same CAS objects.
A copy is a new object; a move is not a copy unless explicitly requested as a separate
operation. Local VFS inode, placement hash, SQL surrogate and content digest remain
separate domains.

R: begin with one authoritative namespace governance domain per existing Raft group.
Its volumes have unique positive u64 IDs allocated through existing HGAC staging.
No new consensus or allocator is proposed. Independent clusters can allocate the
same volume IDs; their pairs are not globally collision-free merely because each
cluster was initialized correctly. Refuse ungoverned cross-cluster references/imports
until ownership/collision handling is approved. Adding a hidden cluster integer to
inode keys or remapping origins is an identity change, not transparent federation.

## Proposed ownership matrix

| Information | Proposed authority | Other representations / prerequisite |
| --- | --- | --- |
| Volume existence, stable origin ownership and retirement | Replicated RocksDB through the FSM | Client mount volume is an access context, not an owner; allocator scope alone creates no volume |
| Inode attributes, type, generations and identity | Replicated inode record keyed by composite | Kernel/Hi-Command copies are versioned caches; legacy SQL remains unadopted |
| Name and namespace location | Replicated parent/name dentry | Regular inode has no authoritative filename or sole parent |
| Ordinary directory parent | Canonical replicated directory relationship | View-specific parent traversal belongs to a view context |
| Link/ref accounting and retained lifecycle | Replicated relationship records and atomic derived counts | Local i_use_count is insufficient; physical refcount is not nlink |
| Version head and immutable manifest ownership | Future replicated heads/reachability and immutable content descriptors | Need durable publication before references become authoritative |
| CAS content and deduplication identity | Independent algorithm + 32-byte digest; future authoritative ownership records | Node caches do not allocate logical inode identity; equal hashes do not merge inodes |
| Physical fragments and allocator | Node-local ed/ea and local recovery state | Future replicated placement evidence may refer to them; bytes stay out of Raft checkpoints |
| Export/share/junction view and policy revision | Proposed replicated namespace/view bindings after ownership review | SQL GUI mappings are not automatically adopted; no bypass of underlying inode access checks |
| Authorization and quota policy | Must become explicit durable policy/identity contracts | Existing SQL has independent control-plane owners; no silent demotion or trust in bare client uid |
| Open-object pins | Future durable/fenced lifetime protocol | Kernel file references and Hi-Command caches are local, not cross-replica liveness proof |
| Kernel runtime / client cache | Local caches, VFS handles, dirty offsets and base generations | Never independent authoritative inode creators |

## Single global tree and roots (R; D01/D03)

Recommend one **governed logical global namespace**, assembled from ordinary
parent trees and explicit volume-root/junction bindings, with controlled export/share
views. Within an ordinary tree each non-root directory has one canonical parent.
Under the proposed self-parent volume-root convention, the backing ordinary edges
form a forest of volume roots; bindings connect them into the logical global view.
Multiple visible subtree locations are view/junction relationships, not ordinary
directory hard links or independently owned copies of the inode. A chosen view must
have bounded, unambiguous traversal. This preserves the README single-global-tree
intent without treating the GUI's SQL tree as authoritative implementation.

An alternative is one ordinary parent tree spanning all volumes, making a volume root
an ordinary child with an external canonical parent. That changes root protection,
parent counting and '..' semantics. D01 now approves self-parent backing volume roots. D06 defers detailed view/mount
schema and operations; do not mix in the alternative ordinary-root parent model.

Each volume has one permanent root `(V,11)`; ordinary objects use allocations >=12.
Root creation is an explicit idempotent transaction, not an exception to uniqueness
or a general counter decrement. The root has the normal directory object identity.
R: a versioned namespace-anchor record points at a designated positive governance
volume's root; allocate that volume normally, with no magic assumption that V=1.
Bootstrap must atomically establish its volume, root and anchor. Alternative: a
synthetic global VFS root above volume roots. That simplifies some projections but
adds virtual-root behavior; it must not silently become another persistent inode-ID
layer. **D01 now approves the governed anchor and self-parent volume roots; actual bootstrap remains S1-3.**

Recommend root canonical-parent=self, ordinary directories exactly one canonical
parent, and no ordinary parent entry for the namespace root. Do not store real '.'
and '..' names. Their lookup/enumeration behavior is computed; root '..' is constrained
by the caller's mounted/exported view. A volume root cannot be unlinked or renamed
as an ordinary child. A junction attaching it may be changed independently.

## Names, lookup and enumeration (R; D03/D13)

Recommend keys `(parent origin, parent inode, full name bytes)` referencing child
composites, with full name length delimiters. Proposed initial limit is 255 bytes,
case sensitive, no implicit Unicode normalization. Reject empty names, NUL, slash,
and mutation of '.' or '..'. UTF-8 display conversion is not identity. Case-folding
or normalization needs an explicit future feature/migration contract.

Lookup validates the parent is a live directory in the allowed view, applies search
permissions and view policy, and returns child composite, type and generation.
Leader/barrier reads or an explicitly consistent read view are authoritative;
follower local reads remain diagnostic. Missing dentry and corrupt dangling child
are different errors; do not fabricate an inode or silently repair a reference.

Enumeration needs a stable contract before mounted use. Recommend bounded pages
ordered by raw name bytes, with cursor bound to parent composite, view/policy revision
and directory generation. A changed directory returns a restart indication rather
than claiming a stable historical view. Alternative: pinned immutable enumeration
views, which need retention/release machinery. Do not keep a RocksDB sequence snapshot
across arbitrary clients without a bounded ownership/lifetime design. Readdir emits
local mapped inode numbers only at the future client boundary, never truncated pairs.

## Hard links and symlinks (R; D04/D07/D08)

Ordinary file hard links add a distinct parent/name entry to the **same** composite.
There is no distinguished original filename. Creation/removal, reverse alias index,
link count, parent generation and deterministic result must commit together. Metadata
updates through any alias affect that object. Recommend disallow ordinary directory
hard links to preserve one canonical parent; provide sharing via reviewed views.

A symlink is its own inode with literal target bytes in bounded metadata. Reading or
renaming it does not replace it with its target. Relative resolution begins from the
access path's containing directory/view, not origin volume; absolute resolution and
escape restrictions follow the mounted/exported namespace contract. Target length,
loop/depth bounds and dangling-link behavior need D08 approval. No source field was
found that already implements persistent symlink targets. Oversized or unsupported
symlink/special-object cases must remain explicit errors until their storage contract
exists; an ordinary mode field is insufficient.

## Moves, copies and cross-volume references (D04/D05)

| Alternative | Consequences | Recommendation |
| --- | --- | --- |
| Initially require source/target namespace mutations within the approved same-volume scope | Easier authorization/accounting and VFS integration; no cross-volume identity rewrite | Conservative initial operation boundary; cross-volume schema remains representable |
| Permit cross-volume names within the same authoritative group | Preserve child origin; parent can have a different origin; quotas, lifetime and retirement need foreign-reference accounting | Deferred to separately authorized volume-management operations/tests; not an implicit owner transfer |
| Reallocate inode on a move | Breaks hard-link/open identity; actually creates a copy plus removal | Reject as rename semantics; offer explicit copy when supported |
| Cross-independent-group atomic move | No shared Raft transaction or guaranteed volume uniqueness | Unsupported until separately designed federation/coordination; no new consensus in Stage 1 |

A permitted same-group move changes parent/name edges and directory parent (for a
moved directory), not the moved object's origin or descendants' origins. Descendants
must not be recursively rekeyed merely because a subtree crosses a volume boundary.
Copies allocate new composites in the approved destination allocation domain; they
can share durable CAS content under future ownership rules. Copying a hard-linked
subtree may preserve internal alias groups or duplicate them: choose explicitly;
never infer it from identical content or collapse distinct source identities.

Every cross-volume reference must account for:

- Identity and ownership: origin remains the record lookup/retirement domain; access
  volume and view context do not redirect ownership.
- Permissions: both parent namespace checks and object-origin policy apply, narrowed
  by export/share restrictions; a new path cannot grant forbidden object access.
- Quotas: historical proposal charged object/logical bytes by origin and names by destination.
  Final quota/billing policy is now explicitly deferred; origin is not billing identity.
  This earlier proposal is
  not a migrated SQL quota rule. Retained versions/zero-link objects and physical
  capacity need explicit accounting so unlink cannot evade retained-resource limits.
  Policy revisions and reservations must be atomic.
- Link counts: foreign ordinary aliases count toward the same inode's nlink, while
  junction/export holds are a separate reference category.
- Lifetime/volume deletion: retiring a volume refuses new allocations/references;
  deletion must fail busy or retain the origin domain while any foreign names,
  open handles, versions, snapshots or view bindings remain. Never SQL-cascade away
  an origin volume while foreign references survive.
- Traversal: the current view/parent context controls '..', symlinks and export-root
  confinement. Origin alone cannot reconstruct the accessed path.

Atomic rename validates source/destination identities and parent generations,
replacement type/emptiness and protected roots. Replacing a name adjusts the replaced
object's references/lifecycle in the same transaction. Renaming two aliases of the
same inode is a successful no-op under the selected Linux-compatible semantics.
Unsupported rename flags are explicit errors, not ignored. A copy+delete fallback
must never be advertised as an atomic rename.

## Directory cycles, junctions, sharing and exports (D03/D06)

Within canonical directory relationships, a move must reject a destination under
its own subtree. Validate ancestor edges and generations inside the existing serialized
metadata application. A cycle or missing parent is an integrity error. Define a bounded
ancestor-walk policy before codec/command activation; exceeding a bound rejects without
partial writes. Do not add separate distributed locking to repair missing invariants.

Recommend a junction/view binding from an attachment name to an existing directory
root with an explicit policy revision and a liveness hold. It is not another ordinary
hard link or an extra DIR UUID. DENTRY and JUNCTION may share a name space but cannot
both occupy one parent/name. An export has a stable configured name/handle and target
composite, plus rights/root-confinement policy. Moving the attachment does not rename
the target object's canonical parent. Private-to-shared changes update binding/policy,
not inode identity or content ownership.

Alternatives: special namespace edge plus mount/view context; proxy inode with its
own identity; or explicit separate mounts only. Recommend the first as a backend
relationship, but **do not expose multiple ordinary directory dentries for the same
inode within one Linux superblock without resolving VFS alias rules**. Whether a
junction needs a proxy for lstat/inotify/mount semantics is D06, not decided here.
View graph cycles must be rejected or bounded with explicit traversal identity/context;
symlink loops and canonical directory ancestry are different checks. An export root
must not leak an ancestor through '..' or a rewritten path. Sharing needs no content
copy, but does need authorization and retention; existing GUI virtual nodes are not
sufficient proof of either.

## Link counts, unlink/rmdir and open lifetime (D07/D10)

Recommend u64 internal counts with checked arithmetic and explicit client ABI limits;
no wrapping/saturation-as-success or narrowing. For ordinary files nlink equals live
ordinary dentry references. Directory reported nlink policy (e.g. conventional base 2
plus canonical child directories) is distinct from canonical parent existence and
view holds. Approve that convention and maximum representable client nlink before
exposure. Derived counters require atomic updates and consistency validation against
relationships; never reuse the conflicting legacy i_links/i_hrd_lnk blindly.

Unlink removes one name, decrements references and marks zero-link objects retained,
atomically. It does not release CAS content or IDs. Rmdir checks directory type,
emptiness, protected-root/attachment rules and expected generation, then removes the
canonical edge/parent accounting atomically. Existing child views/attachments need
an explicit busy/detach policy. Last-link removal must retain objects reachable through
open handles, snapshots, retained versions, exports/junctions or supported references.

The backend currently has no durable open-pin/fencing protocol. Safe alternatives:
keep unlink disabled until it exists; or allow test-only logical unlink while retaining
zero-link objects/content indefinitely and never reclaiming them. Recommend the second
only as an explicitly bounded backend-test milestone; it is not a functioning mounted
open-after-unlink guarantee. Distributed pins require authenticated session identity,
fenced renewal/release and deterministic failover; never infer final release from
local file->private_data, a disconnected socket or a replica-local clock. Defer final
object/content deletion and GC. Any later expiry instant must be fixed in the replicated
command and checked against a reviewed lifetime policy.

## Versions and snapshots (E/R; D09)

Recommend logical inode generation and content version/head as separate monotonic
values. Metadata-only edits need not rewrite CAS data. A retained version references
an immutable manifest plus inode generation; multiple versions/inodes may share CAS.
Future read-only snapshots retain the same logical composites in a versioned namespace
view. A writable independent clone allocates new composites and preserves lineage and
approved copy/alias semantics. These are proposed choices, not an existing snapshot
implementation. No new inode UUID is needed for either. A Raft checkpoint is recovery
state and creates no user-visible filesystem snapshot, pin or retention policy.

## Linux/VFS compatibility and security boundary (D06/D11/D15)

Linux expects hard-linked names to share an inode and open references to survive
rename/unlink. Backend metadata can represent origin separately, but a VFS inode is
scoped to a mounted superblock. Cross-volume backend capability does not make separate
mounts a single filesystem: normal cross-mount link/rename errors must be preserved.
A unified mount could map multiple origin domains into one local inode space; distinct
mount/export views need explicit dcache, st_dev/st_ino, parent and handle semantics.
No VFS or Hi-Command change is authorized in S1-1.

These compatibility findings are supported by the primary
[Linux VFS documentation](https://docs.kernel.org/filesystems/vfs.html),
[link(2)](https://man7.org/linux/man-pages/man2/link.2.html),
[rename(2)](https://man7.org/linux/man-pages/man2/rename.2.html) and
[unlink(2)](https://man7.org/linux/man-pages/man2/unlink.2.html).
The cited behavior is a constraint on a future integration, not evidence that HiveFS
implements it now. In particular Linux directory aliasing needs a view/mount design.

Recommend test-only administrative backend APIs until authorization, quota-policy
ownership, stale-writer fencing and durable open lifetimes are approved/delivered.
Authentication of a transport peer does not authorize every inode operation. Namespace
ACL checks and policy revision preconditions must be part of the same deterministic
transaction; do not perform SQL/network/time-dependent checks during replica replay.
No production or mounted multi-client write activation follows from S1-1 or Stage 1.

## S1-2B validation boundary

[FILESYSTEM_GRAPH_VALIDATION.md](FILESYSTEM_GRAPH_VALIDATION.md) implements complete-state
validation of the approved foundational graph. Same-origin ordinary relationships,
root exceptions, alias equality and internal relationship counts are checked; foreign
attachments and zero-link retained objects explicitly refuse. This restriction does
not narrow the composite schema or decide deferred POSIX nlink, quota, lifetime or
view policies. No mutation, lookup API, junction or bootstrap is implemented.

## S1-3A explicit bootstrap/volume creation

[FILESYSTEM_BOOTSTRAP.md](FILESYSTEM_BOOTSTRAP.md) implements only explicit governance
bootstrap and independent additional logical volumes with atomic reserved roots.
Root generations/attributes, typed staging, request results and old-history/checkpoint
safeguards are documented there. The accepted record bytes and graph invariants are
unchanged. No ordinary namespace mutations or advanced volume policy is enabled.

## S1-5A typed read boundary

[FILESYSTEM_READS.md](FILESYSTEM_READS.md) adds bounded leader/barrier-backed global
object, volume, anchor, child and basic directory reads with one view per operation.
Generation/context-bound cursors require the future checked generation updates
specified there. No ordinary namespace mutation, external filesystem API, physical
lookup or production authorization is enabled. Accepted persistent bytes are unchanged.

## S1-4A administrative creation subset

[FILESYSTEM_CREATION.md](FILESYSTEM_CREATION.md) enables same-parent-origin empty file/
directory creation including unattached roots, without path/physical attachment lookup.
Initial alias/canonical-parent/relationship-generation and checked parent enumeration
and subdirectory counts are atomic. Stored attrs imply no inherited setgid/umask/ACL
or principal policy. Foreign relationships, later mutations, final nlink presentation
and lifetime/content contracts remain separately gated.

## S1-4B additional types and attributes

Private new-type creation shares ordinary parent/allocation/forward/reverse accounting.
SYMLINK is raw pathname metadata, not a junction, export or followed identity edge;
FIFO/devices imply no runtime access. Attribute changes preserve namespace edges/type/
identity/counts and use checked inode generation. Directory attrs invalidate own cursors;
child attrs preserve parent cursor generation. See
[FILESYSTEM_ATTRIBUTES.md](FILESYSTEM_ATTRIBUTES.md). Stored attrs are not authorization.

## S1-6A ordinary relationship mutation

[FILESYSTEM_NAMESPACE_MUTATIONS.md](FILESYSTEM_NAMESPACE_MUTATIONS.md) implements only
same-origin nondirectory hard link and non-overwriting rename/move. Relationship
continuity increments on rename; new edges start 1. Generation alone is not key-incarnation
proof: stale-sensitive callers bind parent and child identity/generation conditions.
No-op same relationship/same nondirectory inode preserves all names/data; replacement
and retained-unlink remain unapproved. Canonical directory ancestry is checked with
constant-memory bounded linear traversal; no descendants rekey or extra identity.
