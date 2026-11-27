# Proposed Stage 1: authoritative filesystem metadata

Planning only. Stage 0 Commit 9 authorizes no Stage 1 code, schema migration or
production activation. Each proposed commit needs review after its predecessor's
evidence. Narrower stages may be required when the contracts below expose missing
information. Existing disabled operations remain disabled until their complete
correctness path is implemented and tested.

## Identity and ownership constraints

The agreed persistent inode identity is the unsigned 64-bit pair
`(origin_volume_id, inode_id)`. The originating volume remains part of object identity
through rename, permitted moves and hard-link creation. A directory has its inode's
identity; no second DIR ID or independent persistent 128-bit inode UUID is proposed.
Local Linux VFS inode numbers remain 64-bit client-local identifiers. Persistent CAS
objects use independent 256-bit identifiers; content changes do not allocate a new
logical inode identity, and equal content does not merge distinct inodes.

The authoritative owner is the storage-node Raft FSM and its atomic RocksDB
transactions, not the client cache or SQL. Cluster-scoped volume allocation does not
establish cross-cluster global uniqueness. Federation/import ownership must be resolved
before claiming a composite is globally unique across independently allocated clusters.
Keep the existing single-global-tree, junction, sharing and export requirements;
define their object/view/authorization relationships before enabling affected moves.

## Proposed reviewable sequence

| Proposed commit | Concrete changes and dependencies | Required review/verification gate |
| --- | --- | --- |
| S1-1: identity, ownership and migration contracts | Inventory legacy in/iw/ip/di/dp and SQL relationships, field widths, origins, root conventions and directory aliases. Specify authoritative volume/inode/dentry/version ownership, supported cross-volume moves, hard links and junction/export views. Define reserved root 11 usage explicitly; HGAC reserves it but does not create it. | Approve record semantics and migration feasibility. Legacy di loses multiple aliases and dp is ambiguous: missing relationships must be reported, never invented. No source-format conversion yet. |
| S1-2: backend record/key codecs | Introduce explicit versioned volume/inode/dentry keys and values with fixed-width BE fields and bounded names. Dentry is parent composite + name -> child composite + type. Separate generation/link counts from content manifests; preserve object type/ownership/times. Extend command validation and checkpoint whitelist/relationship validators together, with peer compatibility gate where necessary. | Deterministic encoding, malformed/truncated/version tests, no native struct persistence; old data unchanged. Existing checkpoint whitelist accepts only settings/controls, so adding writes without checkpoint support is forbidden. |
| S1-3: atomic volume and root creation | Add authorized/idempotent create commands. Stage typed reservation, volume record, reserved-root inode, namespace linkage and result in one existing transaction; validate ownership/existence/state. No public reserve-then-create RPC. | Real Raft concurrent/replay/failover/crash/checkpoint tests; root stable after restart; supplied legacy IDs cannot be presumed free. |
| S1-4: atomic object and directory creation | Create file/dir/symlink/other supported inode types through one allocation/identity mechanism. Stage inode, parent/name dentry, generations, parent counts and result together. Empty-file semantics must be explicit; do not pretend content publication is implemented. | Same parent/name conflicts deterministic; no orphan inode/dentry on interruption; counter unchanged on business failure; directories use their inode identity. |
| S1-5: authoritative lookup/enumeration | Leader/barrier-backed lookup and bounded enumeration with a documented stable-view/cursor contract. Parent/name resolution uses composite child identities. Define root, junction/export and cycle rules before exposing them. | Rename/enumeration concurrency, malformed names, stale follower rejection, remount/root recovery and authorization tests. Diagnostic local reads remain labelled stale. |
| S1-6: rename, move and hard links | Atomic source/destination/parent/generation/link-count changes, stable originating identity and expected-value preconditions. Support only namespace cases approved in S1-1; return explicit errors for others. | Alias preservation, overwrite rules, directory-cycle rejection, concurrent conflicting operations, failover/idempotency and checkpoint recovery. |
| S1-7: unlink/rmdir and retained-object state | Atomic name removal and link counts, empty-directory checks and logical tombstones. Define open-handle/version/snapshot reachability before final object deletion. No physical CAS deletion or counter reuse. | Last-link/open-handle behavior, replay and interruption tests. Keep final deletion disabled if lifetime contracts are incomplete. |
| S1-8: versioned backend service integration | Expose only reviewed typed operations with protocol capability/version checks and authorization requirements. Keep legacy SQL/session/lease/token endpoints fenced. Restrict provisional integration to test environments until authentication is delivered. | Unsupported messages fail explicitly; no arbitrary-key API or direct KV/SQL bypass; successful response follows real commit plus durable application. |
| S1-9: explicit legacy migration tooling | After independent approval, offline restartable transform with stable old-to-composite identity mapping, aliases/hard links, roots, origins, versions/CAS and high-water verification. Read-only detection first; backups, progress records and recovery procedure; refuse mixed writes. | Compare every relationship and content reference before/after; restart interrupted migration; refusal for ambiguous/missing metadata. SQL 16/32-byte hash mismatch requires its own approved migration. No automatic production rewrite. |
| S1-10: eventual Hi-Command/client integration | Separately reviewed versioned backend/client IPC and persistent composite-to-local-u64 mapping; no truncation/reinterpretation. Keep VFS behavior and cache identity distinct; incorporate existing local-cache work only through explicit review. | Hard links, rename, remount/cache eviction/recovery, cross-volume views, protocol mismatch and end-to-end durability. Original Stage 0 uncommitted client/tools changes are not implicitly accepted or overwritten. |

These are proposals, not a promise to enable every operation in ten commits.
Content publication may be a prerequisite for a functional write path: durable
receiver receipts, placement proof, immutable manifests/version heads and atomic CAS
ownership must precede publishing references. Filesystem snapshots and reachability-
based reclamation need separate design and tests; a Raft checkpoint supplies neither.
Do not activate a write/delete path merely because namespace codecs exist.

## Common gates

Every schema addition must include command validation, deterministic transaction
results, actual Raft term/index recovery, snapshot classification/validation and
coordinated peer-version compatibility. Randomness/time-dependent inputs, if any,
must be fixed before replication and carried in the command. No new database,
consensus engine or allocation lock system is proposed.

Run the complete normal and ASan/UBSan Stage 0 acceptance entry point after integration
changes, plus new operation-specific tests against real RocksDB/libraft processes.
Cover namespace preconditions, hard links, stable identities after restart and rename,
shared/multiple CAS extents when publication is implemented, failure between every
durability boundary, idempotency, snapshots/compaction, invalid records and explicit
old-schema detection. Preserve existing formats until an approved compatibility path
exists. Do not call unimplemented functionality tested or passing.

Production remains blocked by [PRODUCTION_READINESS.md](PRODUCTION_READINESS.md).
Stage 1 approval must settle the contracts above and confirm its exact boundary
before implementation starts.
