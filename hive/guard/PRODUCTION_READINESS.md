# Production-readiness backlog after foundational Stage 1

**Production startup remains disabled.** Stage 1 qualifies a private trusted-admin
namespace substrate, not a production or mounted filesystem. This is the authoritative
current backlog; historical Stage 0/operation reports record their original scope.
[STAGE1_ACCEPTANCE.md](STAGE1_ACCEPTANCE.md) documents executed evidence. A future
production feature/deployment profile needs explicit qualification and authorization.
No row is closed merely by namespace acceptance.

The implemented subset now includes explicit logical volumes/roots, portable typed
records, authoritative reads, empty ordinary objects, inline symlinks/FIFO/device metadata,
attributes, links/renames and retained removal/replacement. Legacy SQL/native records
remain unadopted. These updates correct obsolete statements that all namespace operations
were disabled. No runtime feature or limit is changed by this backlog.

| Required work | Existing limit/risk | Gate / likely workstream |
| --- | --- | --- |
| Logical volume administration and storage policies | Volume record is logical identity/root/generation, no ownership/quota/capacity/retirement policy | Stage 2 contract: origin distinct from administration/access/storage; policy may constrain placement, never rekey identity |
| Physical storage pools/failure domains | Existing EC placement is not proof of qualified topology or durability | Real domain model, durable placement evidence and failure testing; three-voter majority is not 4+2 stripe survival |
| Cross-volume relationships, junctions/shared roots/views/exports | Same-origin ordinary policy enforced; independent-origin schemas retained | Stage 2 ownership, views, authorization, foreign holds/retirement and cycle/transaction bounds before activation |
| Content publication and immutable manifests/version heads | Empty ordinary files only; numeric ed put is overwritable; no atomic durable manifest publication | Immutable content rules, algorithm-qualified CAS256, atomic reference/version ordering and recovery |
| Durable fragment receipts and placement authority | Sending bytes/hash existence does not prove synced durable ownership | Versioned receiver receipts, sufficient distinct placement evidence, retries/reconciliation before metadata references |
| Open handles, leases, pins and fencing | No handle/lease rights or final-lifetime proof | Durable failover-safe fencing, renewals/stale writers, open-after-unlink and crash recovery before affected client paths |
| Authenticated external service and principal authorization | UID-owned Unix admin control and manifest digest are not authentication/authorization | S1-8A deferred implementation until contracts; peer authentication/encryption, policy revisions, credentials/revocation, audit and overload controls |
| ACLs/security attributes, umask and inheritance | Stored mode/UID/GID and admin validation only; ownership changes clear privileged bits, symlink mode777 | Reviewed permission/inheritance/ACL/security-label and credential mapping before external users; no Linux shortcut assumed |
| Hi-Command/Linux VFS and local inode mapping/cache compatibility | Legacy single-u64 and frame/cache formats unchanged;5496-byte inode message exceeds old5120 frame | Stage 4 versioned composite-to-local-u64/view mapping, remount/eviction/links/handles and end-to-end durability; original pending work independently reviewed |
| Runtime special objects/symlink traversal | Metadata only, no host-device/FIFO/socket/path execution | Device-number representability, mount restrictions, path/view/security and runtime semantics before clients |
| Filesystem snapshots/version reachability | Raft checkpoints are recovery artifacts, not user views or retention policy | Persist view/version/CAS reachability, restore/reference ownership and retention contracts |
| Safe retained-object reclamation and CAS GC | Retained inodes/results/receipts accumulate forever; zero aliases is insufficient | Complete handle/version/snapshot/shared-content proof, candidate revalidation and durable deletion progress; no reuse/resurrection/automatic expiry |
| Legacy SQL/native metadata migration | di loses aliases, dp ambiguous, SQL16-byte vs32-byte hashes, SipHash/placement disagreements | Separate conditional source-of-truth inventory, offline restartable mapping/high-water verification, backups and cutover; refuse ambiguity/mixed writes |
| Dynamic membership/node replacement | Immutable initial configuration; lost history refuses | Authorized libraft membership/replacement/provenance protocol and physical accounting, not JSON edits or fresh adoption |
| Backup and disaster recovery | Arbitrary independent Raft/KV copies can disagree | Consistent bound-pair/manifest/identity backup, offline validation, restore drills and disaster runbook; source rollback is not state rollback |
| Native ISA-L qualification | Existing regressions use real portable RS backend | Target hardware packaging/backend/cross-version/stripe tests before claiming native ISA-L |
| Hardware durability/power-loss/media qualification | Real process kills and injected errors do not simulate arbitrary power cuts | Storage fsync/WAL/rename/controller/media tests and recoverability under actual deployment failures |
| Checkpoint capacity and bounded transfer |32MiB/131072 records, synchronous export, native complete buffer, bound validation after native receive | Capacity monitoring/reserve; reviewed larger/streamed bounded export/transfer/install and compatibility; caps are not permanent filesystem limits |
| Receipt/result history and retained accumulation | No safe pruning/expiry; refusal prevents compaction, logs can grow | Formal retry/history/reference retention contract and failure proofs before pruning; alerts before disk/capacity exhaustion |
| Capacity/latency/scalability | Small correctness tests, per-read barrier, eight-entry pages, deep ancestry up to524288 gets, large decoded structs/plan/stack | [STAGE1_RESOURCES.md](STAGE1_RESOURCES.md): cold/tail latency, churn/concurrency, memory, overload, election and recovery measurements |
| libraft/backend integration requalification | Version-pinned receive/callback guards, slow I/O affects liveness | [LIBRAFT_INTEGRATION.md](LIBRAFT_INTEGRATION.md): explicit requalification on library/backend change; preserve local durable prefix |
| EC logger/FORTIFY compiler warnings | Existing sanitizer builds emit null-format/shared logger warnings | Separate diagnosed logger fix and full regression; acceptance does not hide or qualify them as resolved |
| Supervision/operations and production activation | Exit74/HGAF require operator attention; check-config structural only | Alert/quarantine/backoff, metrics/resource reserves, authenticated deployment preflight and separate supported-profile acceptance |

See [PROTOCOL_FORMAT_REGISTRY.md](PROTOCOL_FORMAT_REGISTRY.md) for coordinated upgrades.
No source-only downgrade, mixed unsupported peers, history deletion or reinitialization
is an approved recovery strategy. No automatic production activation follows milestone
names or promotion. No unsafe dependency deferral was found for the current private
metadata-only foundation; every broader affected path stays blocked above.
