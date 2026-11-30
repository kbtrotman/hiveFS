# S1-1: conceptual authoritative record model

S1-7A current lifecycle/removal/replacement contract is in
[FILESYSTEM_LIFECYCLE.md](FILESYSTEM_LIFECYCLE.md): active HGFR v1 bytes are preserved,
retained INODE values use explicit v2, peers HGRP v10 and exported checkpoints HGRS v7.
Private unlink/rmdir and explicit replacement retain objects forever; no resurrection,
reclamation or production activation. Historical stage/version descriptions below
remain their original context.

**Conceptual relationships with approved S1-2A amendments; dispositions D01–D16 are in
[S1_1_REVIEW.md](S1_1_REVIEW.md).** Implemented codec discriminators are documented separately; this wider model assigns
no future junction/version/manifest formats. Names below are logical
labels, not strings to write into RocksDB. The new codec implements only the separately
documented foundational subset; wider future structures remain unimplemented.
Source evidence is [FILESYSTEM_METADATA_INVENTORY.md](FILESYSTEM_METADATA_INVENTORY.md).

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


## Shared conventions: approved foundation and deferred extensions

`OID=(origin_volume_id:u64,inode_id:u64)` is two explicitly encoded unsigned integers.
Origin is positive and stable; ordinary inode IDs >=12, root 11. Root reservation
is an explicit creation contract, not evidence that a root exists. `NS` denotes the
existing governed namespace scope within a Raft group, not another inode identifier.
Any auxiliary export/view/request handle identifies a relationship or protocol
context, not a second inode/directory identity.

Recommend BE fixed-width integers for new records, consistent with Stage 0 controls,
with explicit bounded lengths and byte arrays. This does not change legacy LE/native
formats. A record has an explicit schema discriminator, length and validated reserved
fields; the implemented subset is fixed in FILESYSTEM_CODEC_FORMAT.md; future families need separate approval. Reject unknown
versions/kinds/extra bytes/truncation, invalid identities, unsupported required features
and inconsistent duplicated key/value identities before staging any mutation.

Proposed field widths: object type u8; mode/uid/gid u32 (not legacy u16 owner fields);
flags u64; metadata generation, content version, byte size, counts and policy revision
u64; timestamp seconds i64 plus nanoseconds u32 with range validation; content/manifest
algorithm identifier u16 plus fixed 32-byte identifier. This is a reviewable proposal,
not an assignment of hash algorithm numbers or a change to existing CAS hashing.
The implemented v1 codec subset omits deferred flags/policy/version/manifest/lifecycle
fields; it does not reserve permanent values for those proposals.
Represent optional references with an explicit presence/state tag; do not use an
all-zero digest as an undocumented empty-file manifest. Empty-object semantics must
be approved before creation.

S1-2A names are approved raw case-sensitive byte strings with length 1..255,
excluding NUL, slash and computed dot names. Ordered keys place a terminating zero
after raw name bytes, with no length-first sort; values carry an explicit u16 length.
Exact key/header ordering and bounds are implemented and tested in
[FILESYSTEM_CODEC_FORMAT.md](FILESYSTEM_CODEC_FORMAT.md). The wider future families
below still have no assigned byte layout or codec. Foundational v1 stores only logical
volume/root/generation descriptors, empty regular/directory inode attributes, ordinary
name/alias relationships and namespace anchors. No physical-policy assignments,
version/manifest/junction/export/lifecycle schemas are reserved in that format.

## Proposed records and owners

| Logical record / conceptual key | Proposed value and relationship | Owner / invariant |
| --- | --- | --- |
| VOLUME(origin_volume_id) | Echo u64 ID; root OID; lifecycle; metadata generation; allocation/authorization/accounting policy references | Volume owner in same replicated authority. Root must be (V,11); counter reservation is not volume existence |
| INODE(OID) | Echo OID, object type, attributes above, metadata generation, content-head state/reference, ordinary link count, lifecycle; canonical parent OID only for directories; type-specific bounded symlink target or device fields when supported | Origin identifies the record domain, independently of administrative ownership; no canonical filename or sole parent for ordinary files |
| DENTRY(parent OID, full name bytes) | Child OID, entry kind/type hint, generation or revision fields required by operation contract | Parent owns namespace entry; child origin may differ after approved cross-volume support; child type verified against inode |
| ALIAS(child OID, parent OID, full name) | Relationship type/revision sufficient to verify primary dentry | Proposed reverse index for all ordinary aliases; same transaction as DENTRY; not an independent dentry/inode identity |
| NAMESPACE_ROOT(NS) | Governance volume/root OID plus policy/configuration generation | Single explicitly initialized anchor; no implicit first-inode scan or root recreation |
| JUNCTION(attachment parent OID, name) | Target directory OID, approved mount/view binding and policy revision, durable liveness relationship | Mutually exclusive with an ordinary DENTRY at that name; not a directory hard link; D06 decides mount/proxy projection |
| EXPORT(NS, configured export name/handle) | Target root OID, view confinement/rights, policy revision and target hold | Presentation/access authority must be reviewed; name/handle does not replace target identity |
| VERSION(OID, content version) — future | Immutable inode/content attributes needed for historical view, manifest reference, parent/version lineage as approved | Origin owns immutable version; retained references survive live-head replacement |
| VERSION_HEAD(OID) — future, or inline in INODE | Current content version + manifest state, expected generation | Choose inline or separate record in D09; do not implement two competing authoritative heads |
| MANIFEST_REF(OID, version) — future conceptual ownership | Algorithm + 32-byte immutable manifest reference, logical length and required publication/placement evidence | Manifest may map many extents to many CAS objects; no redundant per-block records if a complete manifest already supplies mapping |
| RETAINED_STATE(OID) — future inline lifecycle or separate owner record | Zero-link state, retained versions/open/view references and deletion eligibility | Choose one authoritative lifecycle representation; absence of live names never implies safe physical deletion |
| OPEN_PIN(OID, authenticated session/handle) — future | Fencing generation, rights/version pin and reviewed release/expiry inputs | No local socket/file pointer is a durable pin; requires security/lifetime work before external open-after-unlink service |
| XATTR(OID, namespace, name) — future compatible attributes | Bounded value and generation/policy checks | Preserve unadopted SQL xattrs during migration; system/security namespaces need authorization |

For a future immutable manifest, propose extent logical_offset:u64, length:u64,
object_offset:u64 where needed, algorithm:u16 and CAS digest[32], with explicit
hole/type tags and validated ordering, nonoverlap and object bounds. One inode/version
can reference many objects; distinct inode/version manifests can share an object.
Manifest/placement evidence is separate from node-local node:u32, shard:u32,
handle:u64 and offset:u64 locations. Exact manifest structure and durability receipts
remain D09/D14 work; this is not a new per-block KV publication scheme.

These logical distinctions need not each become a separate physical KV family.
Inode/head/lifecycle may be one bounded record; reverse indexes are justified only
with atomic ownership and verification. Namespace, junction and export settings must
not be stuffed into free-form guard-admin gs settings to evade schemas or validation.
No independent SQL database, global ID allocator, inode UUID or second DIR ID is added.

```mermaid
flowchart TD
  N[Namespace anchor] --> V[Volume V and root V,11]
  V --> P[Parent directory OID]
  P --> D[Parent OID plus name]
  D --> I[Child OID]
  A[Another parent plus name] --> I
  I --> H[Content version head]
  H --> M[Immutable manifest]
  M --> C1[CAS digest 1]
  M --> C2[CAS digest 2]
  J[Independent inode OID] --> H2[Its content version head]
  H2 --> M
  E[Export or junction view] --> P
  Q[Open or retained version hold] --> I
```

The diagram is a proposal. Current Stage 0 has settings/controls and local physical
storage, not this graph. CAS objects can be shared; inode identity and parent names
cannot be inferred from that sharing. Placement records describe durability/location
of content; physical bytes remain node-local.

## Core invariants (proposed approval tests)

1. A persisted composite has exactly one origin owner and object type. No filename,
   local VFS number, content hash or current access-volume change can reassign it.
2. Every live ordinary DENTRY has an existing live/appropriately retained child and
   a live directory parent. The full name is unique within that parent. Every ALIAS
   index matches exactly one primary dentry, and conversely.
3. Regular-file nlink equals ordinary live aliases. Directory canonical parent is
   unique (root exception explicit); directory POSIX count policy and view holds are
   separate. Counts cannot overflow, underflow or silently saturate. Check client
   width limits before exposure, even if storage uses u64.
4. Canonical directory edges are acyclic and roots remain valid. Junction/view graph
   rules and view-specific '..' are checked separately, not inferred from an inode
   parent field or alias count.
5. Allocation high-water never rolls back and no reserved/retired ID is reused.
   A new ordinary inode reservation, inode record, all namespace/index/count edits
   and result/receipt/applied position must share the caller's single transaction.
6. Metadata generation, content version, inode ID, allocation high-water and Raft
   term/index are distinct quantities. Each counter advances only for its specified
   purpose, with exhaustion behavior defined before activation.
7. Content-head changes only publish manifests whose durable fragment/reference
   ordering has been proven. Metadata changes may retain existing heads without
   rehashing/reallocating identity. Empty content is an explicit tagged state.
8. Zero ordinary links does not mean zero holds. Open/version/snapshot/view references
   prevent destruction; a volume cannot disappear while it owns reachable objects.
9. Authorization, view constraints and quota-policy preconditions are evaluated against
   the same replicated prior state as namespace edits. SQL, replica-local clock and
   random generation are not replay inputs.
10. No record family is enabled for writes until command, snapshot/export/install,
    startup/replay and compatibility validation support it coherently. A schema
    definition alone is not authoritative ownership.

## Atomic operation boundaries to implement later

| Operation | Proposed atomic state change / checks |
| --- | --- |
| Governance bootstrap / volume+root create | Reserve volume once, validate ownership/request, create volume and reserved-root inode, create namespace anchor/binding where applicable, persist result; reject existing conflicting root/volume |
| Create child | Validate parent/name/type/policy/generation; stage origin-scoped allocation; inode+dentry+reverse alias+parent counts/generations+result together |
| Hard link | Validate target eligibility/rights, parent/name absence and link limit; add dentry+alias and increment target count/generation atomically; preserve target origin |
| Rename/move | Validate both parents, source child, destination generation/type/emptiness, ancestry and approved cross-volume policy; remove/add exact edges and indexes, adjust replaced inode/parents/counts/lifecycle; no rekey of moved inode |
| Unlink/rmdir | Validate exact parent/name/child/generations, root/emptiness constraints; remove edges/indexes and update counts/retained lifecycle; do not delete CAS or recycle IDs |
| Junction/export binding | Validate target/policy, attachment uniqueness, confinement/cycle policy and target lifetime hold; no implicit content ownership transfer |
| Publish new content — deferred | Durable physical evidence and immutable/hash-verified object storage first; atomically validate old head/generation/fencing, add immutable version/manifest ownership and change head; retain old reachable versions |

Whole-object comparisons/generation preconditions use existing transaction helpers.
No distributed-lock subsystem is proposed. The existing serialized FSM can validate
all reads before committing, but ancestor traversal and multi-key changes must fit
bounded work and batch limits. Stage 0 limits include 1024 writes, 4MiB batch bytes,
1MiB values, 1024-byte keys and 16384-byte HGRC payloads. Deep or oversized operations
must reject deterministically or use a separately reviewed resumable state machine;
never split an advertised atomic rename/create into independently visible batches.
Recursive copy/volume deletion is not a single unbounded atomic primitive.

## Integration and replay requirements (D13)

A future typed request becomes one explicit versioned HGRC command with request
scope/ID, both parent and child composites where needed, expected generations,
operation flags, policy inputs and fixed timestamps. Do not overload a legacy u64
inode field or the 32-bit PUT_DIRENT shape. No opcode/version numbers are allocated
by this document. Dynamic membership and the pinned Raft implementation are unchanged.

The leader validates admissibility and fixes nondeterministic inputs before replication.
The committed FSM revalidates deterministic preconditions, calls hg_meta_txn_begin
with actual term/index and canonical bytes, stages typed records plus existing
hg_allocation_reserve when needed, sets a bounded deterministic result, and commits.
Results carry the full allocated composite. A same-request retry returns the original
result; different contents under that identity conflict. Keep namespace request domains
explicit and separate from gs/ac; do not generate new IDs on follower replay.
Storage errors fail-stop/retain committed history; business conflicts discard all
staged namespace/counter edits but persist their deterministic result/receipt/position.
Only durable application can release success. No direct authoritative KV/SQL RPC.

Each new record needs bounded portable decode, type/identity/length checks and complete
relationship validation. Extend hg_snapshot_record_class, export/decode/install,
startup and ahead-of-checkpoint recovery rules together. Existing receipt/counter
validation does not prove new graph correctness: verify root uniqueness, aliases,
counts, parent acyclicity, origin ownership and manifest/retention relationships.
Snapshot installation must preserve committed-prefix and counter monotonicity and
replace replicated state atomically while keeping local ed/ea untouched. Do not
whitelist an unknown legacy family merely to make a checkpoint pass.

Retain Stage 0's 32MiB/131072-record caps and indefinite receipts until a separately
approved scaling/retention design. New schemas must fit those bounds or refuse capture;
namespace additions do not authorize raising limits or pruning history. Review peer
capabilities/coordinated upgrade before any new writer; earlier binaries must not
accept data/commands they cannot validate. S1-1 changes no HGRP/HGRC/HGRS/control or
legacy version. Recovery must never synthesize a missing root, reset a counter or
re-bootstrap a missing history. See [CHECKPOINTS.md](CHECKPOINTS.md).

## Client boundary and finite local identity space (D15)

A future client maps the currently represented composite set to collision-free local
u64 VFS/cache IDs, with generation/handle lifetime and restart rules. There is no
injective mapping of every possible 128-bit pair into 64 bits simultaneously; a finite
client namespace needs an explicit capacity/exhaustion policy and stable mapping for
active/retained handles. Never truncate, hash-without-collision-checking or reinterpret
one integer as the pair. Alias lookups must share the same local inode within the
chosen superblock; multiple mount/view contexts require explicit VFS handling.
Versioned IPC must carry origin separately from access/view context. The current
5496-byte native inode message cannot fit a 5120-byte kernel frame. None of this client
translation, local-cache conversion or VFS behavior is changed here.

## S1-2B implemented complete-state subset

The S1-2A wire model is unchanged. [FILESYSTEM_GRAPH_VALIDATION.md](FILESYSTEM_GRAPH_VALIDATION.md)
defines the implemented record/graph/allocation invariants, initial same-origin and
positive-link boundary, uninitialized versus incomplete namespace distinction, recovery
boundaries and HGRP v5/HGRS v2 compatibility. No operation-specific transaction or
namespace writer is activated. Generic metadata transactions still refuse NUL-prefixed
application keys; typed HGFS staging is a separately reviewed S1-3A dependency.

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

## S1-4A creation graph

[FILESYSTEM_CREATION.md](FILESYSTEM_CREATION.md) adds an invariant-preserving writer:
child inode, matching forward/reverse relationship, exact checked parent update,
allocation and controls. No redundant index/name/identity, generic overwrite, content
or lifecycle record. Codec/graph implementations and validations remain unchanged.

## S1-4B additive inode payloads

[FILESYSTEM_SPECIAL_OBJECTS.md](FILESYSTEM_SPECIAL_OBJECTS.md) adds inline raw targets
and portable u32 device components to existing type-independent composite inode keys.
No manifest/CAS/placement/extra identity or graph edge is inferred. Attribute-only
staging preserves immutable/type payload fields; no generic replacement is exposed.

## S1-6A graph-preserving transactions

Link adds edge pair and updates target/parent; rename removes source pair/inserts
destination pair and updates child/parent(s) in one existing transaction. Inode identity,
payload and counts follow [FILESYSTEM_NAMESPACE_MUTATIONS.md](FILESYSTEM_NAMESPACE_MUTATIONS.md).
No new record family, allocation/tombstone, generic overwrite/delete or independent
unlink path exists. Multiple aliases survive existing graph-aware checkpoints/recovery.
