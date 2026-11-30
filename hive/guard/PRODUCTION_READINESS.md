# Production-readiness backlog after Stage 0

Production runtime remains disabled. Stage 0 acceptance covers the implemented
metadata infrastructure and its fences; it is not permission to activate a filesystem.
This backlog records required future work, not newly approved architecture. Proposed
stages require separate review. Every row blocks production **for the functionality
described**, unless a narrower deployment explicitly excludes it through reviewed,
enforced limits. No such production deployment is approved here.

Dependency labels: **namespace** means reviewed composite-identity schemas and atomic
namespace semantics; **content** means durable publication and reachability contracts;
**operations** means authenticated deployment, supervision and recovery procedures.
Stage 1 is proposed in [STAGE1_PLAN.md](STAGE1_PLAN.md). Later work is unassigned.

## Checkpoint scalability

| Issue / current implementation | Limitation and risk | Required work / dependencies | Proposed stage | Blocks production |
| --- | --- | --- | --- | --- |
| 32 MiB HGRS cap | Growing history eventually prevents new checkpoints; retained logs then grow | Capacity sizing, reviewed larger/streamed format and compatibility plan; depends on retention design | Later checkpoint scalability | Yes |
| 131072-record cap | Many small receipts exhaust capacity before byte cap | Measure workload; bounded record processing and capacity planning; retention dependency | Later checkpoint scalability | Yes |
| Indefinite receipts/results/idempotency | Safe retries retain every entry; unbounded long-term growth | Define client retry horizon and durable deduplication/compaction contract; consensus/recovery review | Later retention | Yes |
| Synchronous export on Raft event loop | Large exports delay heartbeats/proposals | Pinned-sequence asynchronous capture with correct ownership/cancellation; libraft integration review | Later checkpoint scalability | Yes |
| libraft complete-buffer snapshot interface | Full artifact must fit memory | Version-pinned interface assessment, safe ownership and compatible streaming strategy; no ad hoc transport replacement | Later checkpoint scalability | Yes |
| Bounded transfer/install | Application validates bounds after native transport receives payload | Preallocation/resource bounds, interrupted transfer cleanup, installation memory budget; authenticated transport | Later checkpoint/transport | Yes |
| History pruning absent | Unsafe pruning would break request/receipt/counter proofs | Formal retention invariants, snapshot-prefix recovery and failover tests before deletion | Later retention | Yes |
| Capacity monitoring limited to status/diagnostics | No operational alert before capture refusal/disk exhaustion | Metrics, thresholds, alerts and runbook with measured reserve; operations dependency | Later operations | Yes |

## Filesystem metadata

| Issue / current implementation | Limitation and risk | Required work / dependencies | Proposed stage | Blocks production |
| --- | --- | --- | --- | --- |
| Legacy inode formats; typed allocation only | Existing fields are not authoritative composite identities | Versioned unsigned `(origin_volume_id, inode_id)` backend schema; no UUID or truncation; explicit migration | Stage 1 schema/conversion | Yes |
| Volume/root creation disabled | Counter reservation alone creates no namespace or root | Atomic volume, root and result creation with ownership/preconditions; reserve-root contract | Stage 1 creation | Yes |
| Legacy di/dp directory representation | di collapses aliases; dp has ambiguous layouts | Parent/name dentry keys with explicit child composite identities and bounds; migration evidence | Stage 1 schema | Yes |
| Hard links disabled | Old representation cannot preserve distinct links reliably | Same child identity per link, atomic link counts and alias enumeration; namespace schema | Stage 1 links | Yes |
| Namespace mutations disabled | Partial parent/inode changes would orphan references | Atomic create/rename/move/unlink/rmdir semantics, cycles and concurrency preconditions; namespace | Stage 1 operations | Yes |
| Versions/manifests unadopted | No authoritative immutable version/head publication contract | Version schema and atomic reference ordering; namespace plus content durability | Later content/version stage | Yes |
| CAS reference publication disabled | Hash existence is not durable ownership or liveness | Define manifest-to-CAS ownership, algorithms/width validation and shared-object retention; content | Later content stage | Yes |
| Cross-volume/global-tree relationships deferred | Origin identity, mount views and export ownership may disagree | Preserve originating identity; define junction/sharing/export authorization and migration semantics; namespace | Stage 1 contracts, later integration | Yes |
| Filesystem snapshots disabled | Raft checkpoint is not a user-visible snapshot | Namespace/version view identity, retention and restore semantics; namespace/content | Later filesystem snapshots | Yes for snapshot support |
| Reachability and reclamation disabled | Last link may not be last open/version/snapshot reference | Authoritative reference graph, open-handle/retention rules, crash-safe deferred deletion; namespace/content | Later retention/GC | Yes for reclamation; safe bounded no-GC operation needs explicit review |

## Physical data durability

| Issue / current implementation | Limitation and risk | Required work / dependencies | Proposed stage | Blocks production |
| --- | --- | --- | --- | --- |
| TCP fragment transfer/receiver writes | Sending bytes does not prove synced receiver storage | Versioned durable acknowledgments, replayable receipts and error handling; operations/security | Later content durability | Yes |
| Logical publication fenced | No complete fragment-before-reference proof | Require sufficient durable fragment receipts before committing references; content contract | Later content durability | Yes |
| Existing placement algorithms unchanged | Placement choice alone does not prove durable failure-domain coverage | Persist/verify placement and durable quorum of physical fragments for supported topology; actual node/domain model | Later durability qualification | Yes |
| Incomplete content publication not reconciled | Crashes may leave physical bytes without metadata or vice versa | Deterministic publication states, retries and recovery; durable receipts plus metadata schema | Later content stage | Yes |
| No authoritative orphan registry | Unreferenced bytes cannot safely be identified for deletion | Candidate tracking and grace/lease/reachability checks; content ownership | Later GC | Yes for reclamation; bounded no-GC needs review |
| Physical deletion disabled | Premature deletion destroys shared or retained content | Crash-safe mark/revalidate/delete with durable progress and retained versions; reachability | Later GC | Yes for reclamation |
| Four-process tests: three voters + learner | Raft quorum two does not prove two-node physical tolerance or 4+2 stripe survival | Qualify real placement, distinct physical domains and minimum surviving fragments; unchanged EC algorithm | Later deployment qualification | Yes |
| EC tests use real portable RS backend | Existing ISA-L selection wrapper does not exercise native ISA-L deployment | Native ISA-L packaging/backend and cross-version compatibility tests on target hardware | Later deployment qualification | Yes for native ISA-L deployments |

## Security and cluster operations

| Issue / current implementation | Limitation and risk | Required work / dependencies | Proposed stage | Blocks production |
| --- | --- | --- | --- | --- |
| HGRP digest binds test peers; no authentication | An accessible peer can impersonate topology/incarnation | Authenticated encrypted peer transport, key rotation and identity binding; operations | Later security | Yes |
| Bounded application records, native transport allocation | Provisioned test networks do not bound hostile transport resource use | Connection/message/memory/rate limits and overload behavior; transport integration | Later security/transport | Yes |
| Owner-only local control socket | Local UID is not filesystem authorization | Authenticated principals and per-volume/namespace operation authorization; namespace and security model | Stage 1 contract, later security | Yes |
| Distributed leases disabled | Stale holder could publish after failover if simply re-enabled | Durable fencing generations, expiry/renewal and replay-safe enforcement; namespace/content | Later leases | Yes for lease-dependent paths |
| Session/token issuance/revocation disabled | Legacy SQL rows do not establish failover-safe credentials | Signing, issuance, revocation, expiry and audit model; authorization | Later security | Yes for authenticated external service |
| Immutable initial membership only | JSON edits cannot safely reconfigure voting | Validated libraft membership procedure, joint-transition/recovery tests and operator controls | Later membership | Yes for mutable production clusters |
| Explicit fresh genesis only | Existing identity/history cannot be adopted by fresh state | Authorized join/adoption protocol with cluster provenance and durable ownership | Later membership | Yes for expansion |
| Lost-history members refuse startup | No supported replacement workflow | Verified replacement identity, checkpoint/log catch-up and physical data accounting; membership/backup | Later recovery | Yes |
| Exit 74 and persistent HGAF diagnostic | Repository installs no supervisor policy; restart loops could be ignored | Alerting, readiness/liveness integration, backoff and operator quarantine; operations | Later operations | Yes |
| No qualified backup/disaster-recovery runbook | Arbitrary KV/Raft copies may be inconsistent; migration is not recovery | Consistent per-node backup including bindings/manifest/native Raft/KV, offline verify and restore drills | Later operations | Yes |
| Configuration validation is structural | --check-config does not certify stores, hardware or production deployment | Deployment preflight and controlled activation gate with resource/failure-domain/security checks | Later production acceptance | Yes |
| Every running guard currently has a Raft role | Separate membership arrays do not implement a pure storage-only daemon | Review desired deployment roles and lifecycle without changing quorum implicitly | Later topology | Conditional on deployment |

## Compatibility and migration

| Issue / current implementation | Limitation and risk | Required work / dependencies | Proposed stage | Blocks production |
| --- | --- | --- | --- | --- |
| Legacy KV prefixes unadopted/fenced | Ownership/aliases cannot be inferred safely; checkpoints reject them | Inventory source-of-truth relationships, explicit schema transition and verification | Stage 1 migration contract | Yes for existing data |
| SQL runtime fenced in guard only | Independent ORM/DBA/provisioning can still change SQL | Define authoritative fields vs projections, external writer controls and reconciliation; namespace/security | Later SQL transition | Yes for SQL integration |
| SQL BINARY(16), C 32-byte hashes | Width mismatch could truncate or misidentify content | Separate approved CAS/SQL format migration with evidence and compatibility checks; no hashing change in Stage 0 | Later CAS/SQL compatibility | Yes for affected paths |
| Legacy next_id_counter unchanged | Absent HGAC record does not prove any old ID is free | Prove occupied/reserved/high-water ownership, outstanding reservations and origin aliases before adoption | Stage 1 migration | Yes for legacy allocation |
| Existing native inode/dentry records unchanged | ABI padding/width and lost hard-link aliases obstruct conversion | Versioned offline restartable transform preserving links/roots/CAS/versions; refuse unrecoverable missing relationships | Stage 1 migration | Yes for existing data |
| Cluster-scoped volume allocation | Independent clusters can allocate identical numeric volumes | Explicit federation/import/export ownership contract and conflict handling; no assumption of global randomness | Stage 1 contract, later federation | Yes for cross-cluster namespace |
| Hi-Command translation unchanged | Backend composite IDs do not fit old single-u64 messages | Versioned mappings/capabilities, stable local cache mapping and recovery without truncation | Later Stage 1 client integration | Yes for mounted clients |
| Linux cache/VFS unchanged | Local inode/cache identity is not authoritative backend identity | Reviewed VFS/cache integration and remount/hard-link tests; Hi-Command/schema dependency | Later Stage 1 client integration | Yes for mounted clients |

See [STAGE0_ARCHITECTURE.md](STAGE0_ARCHITECTURE.md) for implemented ownership and
[STAGE0_VERIFICATION.md](STAGE0_VERIFICATION.md) for the evidence boundary. Passing
Stage 0 tests does not close these rows. Production activation requires a separate
review against an explicit supported feature set and deployment profile.

## S1-4A read scalability and administrative scope

Private ordinary creation now preserves the accepted typed-read contracts; it does
not deliver an external authorized filesystem service. Production remains disabled.

| Requirement | Remaining work |
| --- | --- |
| Administrative versus client pagination | Eight-entry admin pages remain; measure/design bounded client paging/cursors under namespace churn before client integration |
| Authoritative read-barrier scalability | Measure leader/barrier cost and consider reviewed batching/read-index strategies without weakening linearizability |

Content publication, authentication, lifetime/retention and existing checkpoint
capacity/receipt-history blockers remain unchanged. See
[FILESYSTEM_CREATION.md](FILESYSTEM_CREATION.md).

## S1-4B special metadata remains administrative

Inline targets/device numbers and attr changes are storage metadata only. Future
clients must qualify device-number representability, node/mount device restrictions,
symlink traversal/view/security semantics and umask/inheritance/ACL/security attrs.
No runtime devices/FIFO/sockets, content, external principal enforcement or production
activation is delivered. The marked 12288-byte control extension is limited to two
private operations, not a general client protocol. Existing read/checkpoint scalability
and retention blockers remain. See [FILESYSTEM_SPECIAL_OBJECTS.md](FILESYSTEM_SPECIAL_OBJECTS.md).

## S1-6A ancestry latency and memory backlog

The linear constant-memory ancestor walk preserves 40000-depth accepted graphs, but
up to 524288 keyed reads can block serialized FSM/event-loop work on slow storage.
Measure tail latency, election/deadline behavior and scheduling before production;
no synthetic success/partial transactions are permitted. S1-4B decoded inode 4248,
command 6080 and new fixed plan 59704 bytes are future client-cache/concurrency budget
concerns; this assignment does not optimize them. Replacement/unlink require S1-7A
retained lifetime contracts. See [FILESYSTEM_NAMESPACE_MUTATIONS.md](FILESYSTEM_NAMESPACE_MUTATIONS.md).

## S1-7A retained-object capacity and lifetime blockers

[FILESYSTEM_LIFECYCLE.md](FILESYSTEM_LIFECYCLE.md) retains every final-unlinked object
indefinitely. Zero ordinary aliases do not prove safety to reclaim. Retained records
consume unchanged 32MiB/131072-record checkpoint limits alongside indefinite receipts.
No expiry, inode deletion/reuse, resurrection or physical reclamation exists. Durable
open-handle/pin/fencing, snapshot/version/CAS reachability and approved GC proofs remain
required before any final deletion. External authentication, content publication and
client integration are separate blockers; these private administrative operations do
not qualify production. Existing deep-ancestry/barrier/paging/export/transfer/large decoded
structure memory limitations remain. No production activation is authorized.
