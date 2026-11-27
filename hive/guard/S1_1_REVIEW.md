# S1-1 architectural review: identity, ownership and migration

Status: **documentation completed for review; proposed semantics are not approved**.
Only S1-1 is authorized. Stop here; S1-2 codecs/record types and all namespace operations
require separate explicit authorization. Production remains disabled.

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

## Consolidated approval decisions

Established requirements (composite u64 identity, independent 256-bit CAS, no separate
inode/directory UUID, storage-node authority and Stage 0 reuse) are not reopened.
Everything in the recommendation column below is **pending architectural approval**.
Rejecting/deferring a recommendation keeps its dependent operation disabled.

| Decision | Alternatives / consequences | Recommendation for review | Required before |
| --- | --- | --- | --- |
| D01: global/root ownership | Designated governance volume/root vs synthetic presentation root; root reservation is not creation | One namespace anchor -> allocated positive governance root (V,11), explicit bootstrap; ordinary backing trees joined through explicit bindings, self-parent volume roots; approve this versus one ordinary tree spanning roots; no root fabrication | Volume/root codecs and bootstrap |
| D02: volume allocation domain | Governed same-group volumes vs ungoverned federation; equal numbers across clusters can collide | Start within one existing authority; reject unresolved imports/cross-group mutations; owner supplies global ownership contract later | ID ownership/schema scope; imports remain deferred |
| D03: canonical directories/names/enumeration | Directory alias DAG vs one canonical parent plus views; raw bytes vs normalization; generation restart vs pinned historical cursors | One canonical parent, no ordinary directory hard links; 255-byte case-sensitive names, computed dot entries, bounded generation-bound enumeration; approve depth/cursor limits | Parent/name codecs and lookup/mutation |
| D04: cross-volume aliases/moves | Same-volume initial boundary vs same-group foreign origins; crossing Linux mounts has separate constraints | Encode full parent/child composites now, initially restrict mutations to reviewed same-volume scope; later preserve origin for approved same-group moves/links | Identity fields now; expanded operations later |
| D05: copying/ownership/retirement | Copy new objects vs rekeying a move; charge by origin vs access path; busy retirement vs transfer/orphan rules | Copies allocate new identities; moves never rekey; refuse origin-volume final deletion while reachable refs survive. Choose copied hard-link-group behavior explicitly | Copy/cross-volume and volume deletion; defer activation |
| D06: junction/share/export projection | Special view edge vs proxy inode vs separate mounts; Linux directory alias and confinement effects differ | Review a special attachment/view relationship with target hold, no ordinary directory link count; keep exposure disabled until VFS projection/rights/.. are decided | Junction/export records and external traversal |
| D07: counts and quotas | Reuse inconsistent legacy counters vs explicit invariants; origin vs per-alias billing | u64 checked internal counts with client representability limits; file nlink from ordinary aliases, distinct directory/view holds; origin logical charge once and destination name overhead proposed | Count/accounting fields and create/link/unlink |
| D08: attributes and object types | Legacy narrow owners/times vs explicit widened fields; implicit empty digest vs tagged absence | u32 owner/mode, u64 generations/size/counts, i64 seconds+u32 ns; explicit empty-content state; approve bounded symlink/special fields and timestamp policy | Record codecs, type creation |
| D09: versions/manifests/snapshots | One inline or separate authoritative head; immutable view same identity vs independent clone identity | Separate metadata/content generations; one head only; read-only snapshots retain OIDs+versions, independent clones allocate new OIDs. Content publication remains deferred | Version/head schema and any content writes/snapshots |
| D10: zero-link/open lifetime | Disable unlink vs backend-test unlink with indefinite retention; final deletion requires pins | Permit only explicitly approved retained logical removal tests or keep disabled; no reclaim. Deliver authenticated/fenced open pins before mounted lifetime guarantees | Unlink/rmdir activation and later deletion |
| D11: trust, permissions and leases | Local trusted-admin fixtures vs authenticated external service; policy/SQL ownership unresolved | Test-only admin boundary first, no client uid trust; approve durable principal/view/quota checks, stale-writer fencing and open lifetimes before external use | Namespace request activation; external service separately |
| D12: legacy data obligations | Fresh isolated namespace, read-only preservation/selective import, full migration | Owner classifies actual datasets and conflict sources first; preserve unknowns. Prefer fresh isolated tests only if explicitly approved; no automatic migration | New namespace allocation domain/adoption strategy; tooling separately |
| D13: key/schema/recovery contract | Name length-first ordering vs raw-name ordering; adding writes before graph-aware checkpoints is unsafe | Specify binary key order and bounds explicitly; codec+snapshot+startup/replay validation before writers; preserve old formats/caps; no new version/opcode numbers in S1-1 | S1-2 codecs/recovery, before all writes |
| D14: CAS compatibility | Treat all 32-byte buffers as SHA-256 vs validate actual algorithm/width; SQL repair can change identities | Persistent CAS requires approved 256-bit algorithm contract; preserve and refuse mismatched legacy cases; separate SQL/SipHash/collision migration | Content/reference activation, not implemented in S1-1 |
| D15: client/local identity | Truncation vs finite collision-free local mapping; single unified vs multiple mount views | Versioned IPC and bounded stable local-u64 mapping; handle/capacity exhaustion explicit; review pending cache work independently | Hi-Command/VFS integration, deferred |
| D16: sequence and activation boundary | All legacy endpoints functional now vs typed namespace milestones with explicit fences | Approve split roadmap, S1-2A only next; no production activation, whole legacy rewrite or automatic migration | Any subsequent implementation authorization |

Decisions can be approved as an explicit bounded subset. To start S1-2A, settle the
record/identity/root/parent/name/count/attribute/key-order choices it encodes
(D01–D04, D07/D08/D13), the initial authority/dataset/trust boundary (D02/D11/D12), and
D16 scope. A future-only field may remain absent/tagged unsupported, not guessed or
silently assigned a permanent format. D05/D06/D09/D10/D14/D15 dependent features can
remain deferred with explicit fences. No response or elapsed time constitutes approval.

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

## Verification and stopping boundary

Verification performed for this documentation task: branch/base/clean-start/upstream
and milestone-reference inspection; committed-source cross-reference/caller/key/field
review; temporary GNU11 userspace ABI probe (5496-byte inode message vs 5120-byte
payload); expected-failure host_register syntax probe confirming pre-existing header
redefinitions; raw SQL/KV/opcode ownership audit; documentation relative-link/source-line
and decision-reference checks; whitespace and documentation-only diff review; original
working-tree hash/status and protected-reference comparisons before/after commit.
The probe is not a kernel build or a portable ABI guarantee. Actual executed checks
and final commit are reported in the completion message and local audit evidence.

The already accepted full normal/ASan Stage 0 suites are not rerun for documentation-
only changes; no new runtime tests were added and no new filesystem behavior is
claimed tested. No live SQL, metadata DB, cache image, physical data or production
service was opened/migrated. S1-1 changes documentation only, not source code,
persistent formats, existing IDs, client protocols, VFS, CAS, EC or placement.

Next proposed step: explicit approval of a bounded S1-2A record-codec task and its
applicable decisions. **Do not implement it in this task.**
