# S1-1 architectural review: identity, ownership and migration

Status: **S1-1 commit 28b34664 accepted; S1-2A amendments and portable codecs authorized**.
The dispositions below record the owner's approval/deferred boundaries. S1-2B and
namespace operations require separate authorization. Production remains disabled.

## Baseline and Git policy

Worktree: `/home/ktrotman/Documents/source/hiveFS-stage1`, local branch
`stage1-development`, base `939e965b44161e39c212c173a165f8f4d7d5353e`; initial tree
was clean and no upstream is configured. Original `/home/ktrotman/Documents/source/hiveFS`
remains separate and unmodified, including pending kernel/Hi-Command/tools work and
pre-existing results-document deletions. The owner previously confirmed intentional
removal of its 12 generated tools artifacts; they are not restored or adopted here.

The owner's updated milestone policy is authoritative: every accepted stage has a
historical branch and annotated milestone tag before the next begins. Local and
cached origin hist-prod-stage-0 and main, plus annotated stage0-complete, resolve to
accepted Stage 0. No live GitHub fetch or publication is needed/performed. At future
Stage 1 acceptance the owner verifies preserved Stage 0 history, promotes accepted
Stage 1 into main, creates hist-prod-stage-1 and annotated stage1-complete, and
explicitly authorizes local stage2-development preparation. Codex does not change
main, historical branches, tags, upstreams or remote references. No archived proposed
policy or accepted evidence is rewritten. The S1-1 documentation commit remains local.

## Deliverables and evidence classes

| Document | Contents / evidence class |
| --- | --- |
| [FILESYSTEM_METADATA_INVENTORY.md](FILESYSTEM_METADATA_INVENTORY.md) | F01–F14 confirmed committed-source paths, structures, widths, keys, callers, recovery/fences and reuse limits |
| [FILESYSTEM_NAMESPACE_CONTRACTS.md](FILESYSTEM_NAMESPACE_CONTRACTS.md) | Established identities (E) versus proposed ownership, namespace semantics, alternatives and VFS constraints (R) |
| [FILESYSTEM_RECORD_MODEL.md](FILESYSTEM_RECORD_MODEL.md) | Proposed conceptual keys/fields/relationships, invariants, atomic boundaries and Stage 0 integration; no format versions assigned |
| [FILESYSTEM_MIGRATION_ASSESSMENT.md](FILESYSTEM_MIGRATION_ASSESSMENT.md) | Conditional recoverability and unknown dataset facts, preservation/migration alternatives and owner questions |
| [STAGE1_PLAN.md](STAGE1_PLAN.md) | Revised split/reordered implementation roadmap, disabled boundaries and prerequisites |
| This review | Consolidated decisions, conflicts, source responsibility map and verification |

These documents propose architecture; they do not make schemas/operations functional.
[STAGE0_ARCHITECTURE.md](STAGE0_ARCHITECTURE.md), [CHECKPOINTS.md](CHECKPOINTS.md),
[ALLOCATION.md](ALLOCATION.md) and [MUTATION_INVENTORY.md](MUTATION_INVENTORY.md) retain
implemented infrastructure contracts. [PRODUCTION_READINESS.md](PRODUCTION_READINESS.md)
is unchanged; Stage 1 completion is not production acceptance.

## Important confirmed conflicts

- **Stable identity vs mutable hash:** numeric volume/inode appears in old lookups,
  while 32-byte metadata object IDs hash epochs/maps/attributes. They are different
  domains. Do not reinterpret an object hash, s_uuid[16], SQL surrogate or path as
  an inode origin. The established identity remains two u64 integers, no inode UUID.
- **Alias representation:** di(volume,inode) retains one name per inode; dp has two
  incompatible value types and hash-only indexing; inode i_name is not an alias set.
  Proposed full parent/name -> child composite plus atomic reverse aliases addresses
  new writes; missing old aliases cannot be recovered by invention.
- **Global tree vs views:** README requirements and GUI SQL virtual mounts do not
  implement a governed backend namespace. Multiple directory appearances need explicit
  view/mount relationships, not ordinary directory hard links or a second DIR UUID.
- **Origin vs access volume:** old messages carry one volume around both parent and
  child. Cross-volume references need full independent composites and explicit
  ownership/accounting/retirement; current-path volume cannot overwrite origin.
- **Kernel/wire limitations:** committed native inode message is 5496 bytes on this
  userspace ABI versus 5120-byte frame; local dir references are u32, wire owners
  u16, competing link counts u8/u16. They cannot silently carry the new contracts.
  A syntax-only host_register compile also confirms duplicate superblock/machine
  declarations in committed Hi-Command headers; the pending original fix is not adopted.
- **CAS discrepancies:** guard SHA-256 is 32 bytes, SQL hash is BINARY(16), kernel
  SipHash fallback computes 128 bits and leaves the rest of its output untouched.
  Placement hashes have distinct inputs. Preserve formats and fence publication;
  any repair/migration is separately approved, not inode conversion.
- **Publication/lifetime gaps:** native iw then fingerprint writes are separate;
  MCL/WBL intent is not a committed namespace/version graph; physical send is not
  durable receiver ACK; open/lease client hooks are scaffolding. Final deletion,
  external writes and GC cannot be enabled on those assumptions.
- **SQL evidence limitations:** actual deployed ownership/data are unknown; source
  DDL contains syntax fragments, lacks parent/name uniqueness and has an inode join
  missing volume in the GUI view. Do not treat it as a certified deployed schema.

## Architectural decision dispositions after S1-2A authorization

The following supersedes the S1-1 pending recommendation table. Logical volumes are
independent of placement, disks, nodes, KV instances, pools and capacity reservations.
The composite-keyed INODE family is the direct global object lookup namespace, with
no redundant registry, root/path traversal or current-volume membership prerequisite.
Addressability grants no unrestricted access. Origin is immutable allocation/identity
domain, separate from administrative ownership, billing, view context and placement.
See approved amendments in FILESYSTEM_NAMESPACE_CONTRACTS.md and FILESYSTEM_RECORD_MODEL.md.

| Decision | Disposition | Approved requirement / retained boundary |
| --- | --- | --- |
| D01 | Approved | Governed namespace anchor; self-parent volume roots (V,11), ordinary globally addressable directories. Anchor selects presented entry point and is not global object lookup. |
| D02 | Approved with boundary | One governed authority per existing Raft group. Independent-cluster federation and unresolved imports unsupported. |
| D03 | Approved | One canonical parent for ordinary non-root directories; raw case-sensitive names <=255 bytes; computed dot entries; bounded generation-based enumeration. Enumeration implementation remains later. |
| D04 | Approved schema; operations limited | Parent/child composites independently carry both origins. Initial mutations restricted to approved same-volume scope; codecs activate no mutations. |
| D05 | Approved principle; operations deferred | Origin immutable; copies receive new identities, moves preserve them. Final copy/ownership-transfer/retirement operations deferred; origin is not fixed administrative or billing owner. |
| D06 | Approved principle; schema deferred | Junction/view relationships target any eligible existing directory composite, including other volume roots; no inherent target replacement, reparenting, storage relocation or ordinary directory hard-link increment. Schema/implementation await volume-management review. |
| D07 | Approved foundation; policies deferred | Checked u64 internal counts and ordinary alias accounting, with directory counts separated from future view/retention holds. Final quota/billing/capacity policy not assigned. |
| D08 | Approved foundation | Widened attributes, explicit object types, validated timestamps, explicit empty content. Omit unsupported special-object data rather than guess fields. |
| D09 | Separation approved; schemas deferred | Metadata generation, content version and CAS identity remain distinct. Manifest/version-head/snapshot/clone formats omitted from foundation codecs. |
| D10 | Principle approved; reclamation disabled | Absence of names is not proof of safe reclamation. Final deletion and GC remain disabled. |
| D11 | Approved restricted trust boundary | Trusted administrative backend-test boundary only. No external authorization or lease shortcuts; codecs expose no API service. |
| D12 | Approved development dataset path | Fresh isolated development datasets; preserve all legacy datasets. No migration/adoption/reset/destruction. Tooling remains separately authorized. |
| D13 | Approved codec/recovery contract | Explicit portable schemas and deterministic key order. Complete recovery/graph/capability validation before any authoritative writer; S1-2B remains separately authorized. |
| D14 | Preserved | Independent 256-bit CAS. No repair/reinterpretation of SQL hashes, SipHash or existing content/placement IDs. |
| D15 | Future direction approved; implementation deferred | Collision-free finite local u64 client mapping and versioned IPC; no Hi-Command/kernel/cache changes now. |
| D16 | S1-2A only approved | Amendments + portable identity/volume/inode/dentry/reverse-alias/anchor codecs. No writer, opcode, RPC, checkpoint adoption or S1-2B work. |

Deferred fields are omitted from the foundational codecs, or represented only by an
explicit reviewed absence state. Wider S1-1 conceptual tables are not permission to
encode a junction, manifest, storage policy, retirement or authorization schema.
The actual bounded format is [FILESYSTEM_CODEC_FORMAT.md](FILESYSTEM_CODEC_FORMAT.md).

## Migration feasibility and remaining owner questions

Existing numeric pairs and surviving full name records may be preserved if origin,
schema and alias provenance are proven. di alone cannot preserve all hard links;
verified surviving dp/de/SQL rows might add evidence, but ambiguities/collisions,
missing heads, 16-byte hashes and unproven high-water are blockers for affected data.
No real datasets were classified as disposable or requiring full migration. Ask the
owner to identify datasets, source-of-truth conflicts, alias/version preservation needs,
external volume allocations and whether isolated fresh namespace development is
acceptable while old data remains preserved. See the full migration assessment;
no migration tooling or direct live-store adoption is proposed for S1-2.

## Proposed functional responsibility map

These are implementation responsibilities, not mandatory new files. Existing working
code remains in its subsystem; no cosmetic relocation or duplicate implementation.

| Responsibility | Reuse / proposed boundary in later authorized work |
| --- | --- |
| Volume/root management | New typed namespace functions using existing allocation/transaction helpers; avoid raw legacy super/root setters |
| Inode management | Cohesive typed object/lifecycle helpers within namespace domain; shared composite and generation rules, no second allocator |
| Directory/namespace management | Typed create/link/rename/lookup/ancestor/enumeration functions; one place for name/parent/count/view invariants; split files only when functional size warrants |
| Record serialization/validation | A bounded portable namespace-record module shared by namespace operations and snapshot validators; legacy hive_guard_meta hashes/objects remain distinct and fenced |
| Namespace transactions/routing | Extend existing hive_guard_metadata registry/typed dispatch; stage complete operations via hive_guard_txn and hg_allocation_reserve; no parallel FSM/lock engine |
| Consensus/transport/command compatibility | Existing consensus, HGRC visitor/registry and peer capability gates; no namespace network work during apply |
| Client identity translation | Future Hi-Command/local cache responsibility with versioned IPC; not embedded in storage-node inode IDs or duplicated in kernel independently |
| Filesystem snapshots/retention | Separate future namespace/version reachability functionality; do not reuse SQL dump/join scaffolding as FS snapshot correctness |
| Raft checkpoints | Existing snapshot_store + raft_snapshot; call shared namespace record/graph validators and preserve local isolation |
| Node initialization/recovery | Existing development/cluster bindings, consensus load/replay and checkpoint recovery; explicit namespace bootstrap command later, no automatic missing-root repair |
| Migration/SQL compatibility | Separately authorized offline detection/import/progress tools; independent SQL/control-plane ownership remains until explicitly transferred |
| Physical bytes/placement | Existing local fragment allocator, transport and EC modules; later durable publication evidence without replicating bytes or changing algorithms here |

## S1-1 verification record and current stopping boundary

Verification performed for this documentation task: branch/base/clean-start/upstream
and milestone-reference inspection; committed-source cross-reference/caller/key/field
review; temporary GNU11 userspace ABI probe (5496-byte inode message vs 5120-byte
payload); expected-failure host_register syntax probe confirming pre-existing header
redefinitions; raw SQL/KV/opcode ownership audit; documentation relative-link/source-line
and decision-reference checks; whitespace and documentation-only diff review; original
working-tree hash/status and protected-reference comparisons before/after commit.
The probe is not a kernel build or a portable ABI guarantee. Actual executed checks
and final commit are reported in the completion message and local audit evidence.

During S1-1 the accepted full normal/ASan Stage 0 suites were not rerun for its
documentation-only changes; no new runtime behavior was claimed tested. S1-2A's
focused codecs and full Stage 0 regression results are separately recorded in
S1_2A_RESULTS.md. During S1-1 no live SQL, metadata DB, cache image, physical data
or production service was opened/migrated. S1-1 changed documentation only, not source code,
persistent formats, existing IDs, client protocols, VFS, CAS, EC or placement.

S1-2A now implements only the approved foundational codecs and amendments, with its
executed verification documented in FILESYSTEM_CODEC_FORMAT.md. **Stop after S1-2A;
S1-2B checkpoint/recovery/graph validation is not authorized.**
