# Stage 1 roadmap after S1-1 architectural review

S1-6A `fc47dd5c` is accepted. **S1-7A only is authorized**: explicit retained lifecycle,
ordinary unlink/empty rmdir and opt-in atomic rename replacement. Production remains
disabled. Review [S1_7A_RESULTS.md](S1_7A_RESULTS.md) and
[FILESYSTEM_LIFECYCLE.md](FILESYSTEM_LIFECYCLE.md); stop before S1-8A or later work.

Review entry point: [S1_1_REVIEW.md](S1_1_REVIEW.md), with consolidated D01–D16
approval decisions. Findings, proposals and unknown dataset facts are separated in
its linked inventory/contracts/record/migration documents.

## Permanent milestone policy and worktree

Use local-only stage1-development in `/home/ktrotman/Documents/source/hiveFS-stage1`,
with no upstream or automatic publication. Do not modify original working files,
main, historical branches, milestone tags or remote references. The owner has already
published hist-prod-stage-0 at accepted Stage 0, alongside annotated stage0-complete;
local and cached remote references were verified during S1-1. Historical branches
and annotated milestone tags must exist for each accepted stage before the next begins.
At Stage 1 acceptance the owner verifies preserved Stage 0 history, promotes accepted
Stage 1 into main, creates hist-prod-stage-1 and annotated stage1-complete, and authorizes
preparation of local stage2-development. Codex performs none of those remote/reference
changes without separate explicit authorization. Older proposed prod-stage-0 naming
is superseded by this policy; archived evidence is not rewritten.

## Established identity constraints

Persistent identity is `(origin_volume_id:u64,inode_id:u64)`. Origin is fixed through
rename/permitted moves/aliases, independent of access volume and view. Directories
and roots use inode identities; no independent persistent inode or DIR UUID. Local
Linux VFS IDs remain u64, and CAS is independently algorithm-qualified 256-bit content
identity. Metadata object hashes and placement IDs are separate from logical identity.
Independent clusters can collide on numeric volumes; federation/import ownership
cannot be inferred from cluster-scoped counters.

## Approved scope amendments

Logical volumes are independent of physical placement/capacity assignments. Composite
inode keys provide direct global object lookup without namespace traversal, current
volume membership or a separate registry; authorization remains independent. Origin
is immutable allocation identity, not fixed billing/user/group/physical-policy ownership.
See the approved amendments in FILESYSTEM_NAMESPACE_CONTRACTS.md.

Stage 1 establishes foundational logical metadata, including minimal volume/root
creation when separately authorized. Advanced administration, storage policies/tiers,
cross-volume sharing, junction/export management, charging, ownership transfer and
retirement move to separately authorized volume-management work. Their prerequisites
remain explicit; S1-6B is transferred, not silently removed. External/mounted activation
still depends on content durability, authorization, fencing, lifetime and compatibility.

## Revised reviewable sequence

Original S1-1 through S1-10 responsibilities remain recognizable, but large steps
are split and dependencies moved earlier. Labels below are planning labels, not a
commit-count commitment or authorization to implement them together.

| Proposed step | Scope and dependencies | Gate before proceeding |
| --- | --- | --- |
| S1-1 (accepted) | Committed-source inventory, ownership/namespace alternatives, conceptual record graph, migration feasibility and decisions | Accepted at 28b34664; D-dispositions amended by S1-2A authorization |
| S1-2A (this task): identity/record codecs | Approved primitive/composite, logical volume/inode/dentry/ordinary-alias/namespace-anchor codecs; explicit version/length/validation and raw-byte name ordering; no physical assignments or deferred schemas | Golden/cross-layout/boundary/truncation tests; aliases and origin fields preserved; no writer/RPC activated |
| S1-2B: checkpoint/recovery schema support | Register reviewed record families, type/graph validators, export/install/replay and coordinated capability checks; keep unknown legacy keys refused | Atomic install/corrupt graph/missing child/count/parent/counter tests, bounds maintained; no writes before full recovery support |
| S1-3A: volume/root and governance bootstrap | Complete typed transaction: volume reservation + volume + (V,11) + selected namespace anchor + deterministic result; explicit ownership and D12 dataset decision | Real Raft concurrent/replay/failover/crash/restart/checkpoint tests; root never fabricated on mount/recovery; no reuse of unproven legacy IDs |
| S1-5A (moved earlier): read primitives | Direct composite-keyed global object lookup independent of root/path/current-volume traversal, plus directory prefix paging and generation/cursor rules, starting with reviewed test fixtures/root state | Leader/barrier and follower rejection, bounded pagination/order, malformed/dangling references and view limits; no claims of mounted operation |
| S1-4A: empty file and ordinary directory create | Atomic inode allocation + inode/dentry/reverse alias + parent/count/policy changes; explicit empty-content tag; same-volume, local administrative backend-test scope recommended initially | Name conflicts deterministic, allocation rolls back with business failure, no orphan pairs after crash; D11 trust/authorization limits enforced |
| S1-4B: additional types and attributes | Bounded symlink target, special objects/xattrs only with approved storage and permission semantics | Type/target/permission/overflow tests; unsupported cases remain explicit; no accidental physical content publication |
| S1-6A: rename and regular hard links | Atomic namespace operations and counts with fixed origins, cycle checks and same-volume policy first | Alias and overwrite/no-op rules, directory bounds, generation conflicts, failover/idempotency and checkpoint consistency |
| S1-6B transferred: future volume-management work | Deferred beyond Stage 1 foundation: foreign-reference operations, any-directory junction targets, holds, charging, retirement and mount/view semantics; retain full independent parent/child origins now | No ancestor rekeying, no ordinary directory hard links as a view shortcut, no cross-independent-group atomic transaction claim |
| S1-7A: logical unlink/rmdir | D10-approved zero-link retention only, or defer entirely; atomic edges/counts/retained state; no physical deletion | Empty/protected-root/type tests, replay/crash safety; retained objects never reclaimed without authoritative lifetime proof |
| S1-8A: authenticated external service boundary | Complete typed API/capabilities, principal/view/volume authorization, policy revisions and reviewed fencing/open-handle protocols before exposing affected operations | No trusted-client uid shortcut, SQL fallback or arbitrary KV writes; stale writer/open lifetime/failover tests; namespace admin fixtures do not constitute security qualification |
| S1-9 (conditional separate authorization): legacy transition | Fresh isolated development is approved with all legacy data preserved; any preservation/selective import/full migration tooling requires separate authorization and read-only classification first | Preserve identities/aliases/versions/CAS/high-water; refuse ambiguity/mixed writes; approved import/history/binding and cutover/recovery procedure |
| S1-10A/B: eventual client integration | Separately approved Hi-Command/IPC composite-to-local-u64 mapping, view/superblock identity, cache recovery and then VFS integration; review pending original client work separately | No truncation; stable hard links/remount/eviction/open handles; 5496-byte inode message cannot fit old 5120-byte frame; no automatic adoption of uncommitted compact-cache work |

## Dependencies that are not namespace-only work

- **Content publication:** durable receiver receipts/placement evidence, immutable
  content enforcement (numeric ed put is overwritable), manifest ownership/version-head contract and CAS reachability must precede nonempty
  file write/head publication. A metadata-only empty object needs none of the false
  success shortcuts in old WBL/MCL. Full write support may require a separate stage
  before S1-10 can expose writable mounts.
- **Authorization and quotas:** define ownership before even test-only create; restrict
  initial trusted-admin interfaces explicitly. External users/shares need authenticated
  principals, policy checks and transactional quota rules. Move that design before
  activation, not after all namespace handlers have been opened.
- **Open handles and retention:** logical unlink can retain forever under approved
  test limits; actual final deletion/open-after-unlink and stale writer control need
  durable/fenced pins. Filesystem snapshots, retained versions and GC remain separate
  implementations; Raft checkpoints are not retention policy.
- **CAS/SQL compatibility:** 16-byte SQL hashes, SipHash fallback and divergent placement
  hash inputs require explicit contracts and separate migrations, not incidental
  conversion during identity work. New persistent CAS references must follow the
  approved 256-bit algorithm contract; preserve existing stored formats meanwhile.
- **Legacy data:** D12 approves fresh isolated development with legacy preservation.
  No automatic adoption/reset/destruction; any future selective/full migration requires
  actual provenance review and separate authorization. No existing data is assumed disposable.
- **Scalability:** ancestor walks, batch/payload/value sizes and checkpoint caps bound
  operations. Recursive copy/deletion, streamed manifests and history pruning need
  separate bounded recovery protocols, not a split advertised atomic operation.

S1-2A implements only the approved bounded codec subset described in
[FILESYSTEM_CODEC_FORMAT.md](FILESYSTEM_CODEC_FORMAT.md). S1-2B now integrates
checkpoint/recovery/graph validation with an explicit compatibility gate. The S1-2B review boundary preceded the explicit S1-3A authorization below.

## Source responsibilities and common gates

[FILESYSTEM_RECORD_MODEL.md](FILESYSTEM_RECORD_MODEL.md) gives transaction/snapshot
requirements; [S1_1_REVIEW.md](S1_1_REVIEW.md) maps future responsibilities to appropriate
existing modules and narrowly scoped new functionality. Do not reorganize working code
for cosmetic symmetry or duplicate allocators, KV stores, consensus, checkpoint or
client mapping implementations.

After later integration changes, run the full normal and ASan/UBSan Stage 0 entry point
plus new real libraft/RocksDB operation tests. Include stable identity, names/aliases,
cycles, cross-volume permissions/accounting, malformed records, interruption at every
durability boundary, replay, checkpoints, old-schema refusal and explicit unsupported
operations. Documentation review is not a claim that those future tests exist/pass.
Production remains blocked after Stage 1 unless separately qualified and authorized.

## S1-2B review boundary

See [S1_2B_RESULTS.md](S1_2B_RESULTS.md) and
[FILESYSTEM_GRAPH_VALIDATION.md](FILESYSTEM_GRAPH_VALIDATION.md). The initial managed
graph accepts same-origin ordinary edges, complete roots/anchor and positive-link
ordinary objects with exact internal relationship counts. Zero-link retention,
foreign attachments, junctions and POSIX directory nlink remain deferred. S1-2B enabled no writer; the now-authorized S1-3A implements only typed logical
volume/root creation, documented below. Generic NUL-key writes remain blocked.

## Historical S1-3A review boundary

[S1_3A_RESULTS.md](S1_3A_RESULTS.md) and [FILESYSTEM_BOOTSTRAP.md](FILESYSTEM_BOOTSTRAP.md)
describe the explicit administrative creation subset and HGRP v6/HGRS v3 safeguards.
This is not ordinary file/directory creation or advanced volume administration.
That assignment stopped before S1-5A/S1-4A; their later explicit approvals are
recorded in the following sections.

## Historical S1-5A stop boundary

[S1_5A_RESULTS.md](S1_5A_RESULTS.md) and [FILESYSTEM_READS.md](FILESYSTEM_READS.md)
describe implemented point reads, bounded basic enumeration, cursor/consistency and
future generation obligations. That assignment stopped before S1-4A. Its later explicit
approval and bounded ordinary writer are documented below.

## Historical S1-4A stop boundary

Accepted S1-5A c6bd8af1 is the base. [FILESYSTEM_CREATION.md](FILESYSTEM_CREATION.md) and
[S1_4A_RESULTS.md](S1_4A_RESULTS.md) document private ordinary creation with unchanged
record/graph/read/allocation contracts and HGRP v7/HGRS v4 capability guards. Stop for
review. S1-4B type/attribute and S1-6A rename/link/count/cycle/overwrite contracts remain
pending and unapproved. Add administrative-versus-client pagination and authoritative
per-read-barrier scalability to the existing capacity/authorization/content backlog.

## Historical S1-4B stop boundary

Accepted S1-4A 0186fc3d is the base. Private symlink/FIFO/device creation, readlink and
permitted atomic attrs are implemented under
[FILESYSTEM_SPECIAL_OBJECTS.md](FILESYSTEM_SPECIAL_OBJECTS.md) and
[FILESYSTEM_ATTRIBUTES.md](FILESYSTEM_ATTRIBUTES.md). Review
[S1_4B_RESULTS.md](S1_4B_RESULTS.md). Stop before S1-6A. Rename/link/cycle/overwrite/root
mutation contracts, content/truncation, target replacement/traversal, runtime devices/
FIFO/sockets, external auth/ACL/security and client representability remain unapproved.

## S1-6A stop boundary

Accepted S1-4B 90b266bb is the base. Private hard links and restricted non-overwriting
rename/move are implemented under [FILESYSTEM_NAMESPACE_MUTATIONS.md](FILESYSTEM_NAMESPACE_MUTATIONS.md).
Review [S1_6A_RESULTS.md](S1_6A_RESULTS.md). Stop before S1-7A. Retained-unlink/open/version/
snapshot lifetime must be resolved before destination replacement, unlink/rmdir or final
reclamation. Cross-volume/views/security/content/client integration remain separate.

## S1-7A stop boundary

Retained removal and explicit replacement are implemented only for the reviewed private
administrative boundary. Retained objects are never reclaimed or resurrected. Earlier
stop statements above document predecessor gates. Open handles/pins/fencing, snapshot/
version reachability, content publication, external service security and client/legacy
transition/completion scope require separate review. S1-8A and all subsequent work are
not authorized. No source-only downgrade after new commands or HGRS v7.
