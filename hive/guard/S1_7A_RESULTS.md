# S1-7A results: retained unlink, directory removal and atomic replacement

The owner confirmed an intentional concurrent edit to the original worktree's README.md
and authorized preserving it and proceeding. Original initial SHA-256:
`006198762cda654ed6be37178d1aecb1bf98a1e3eb26923ab5e9bb5bfdb1a4f8`; owner-edit/final hash:
`9e2bb1ecd1f4b6ab8229688d80fb5e6be66b794a3f428299129de9cdf8762e63`.
Codex did not modify that README; it remains in the original directory and is excluded
from this commit. All other original hashes/status and protected refs match their initial
baselines. Initial evidence is retained, with the explicit owner exception recorded.

Accepted base: `fc47dd5cf3bb535d0ebab0f549354bde68c9b7be`. Local stage1-development in
`/home/ktrotman/Documents/source/hiveFS-stage1`, no upstream. One local review commit;
its hash is in the completion response/git log, not embedded in itself. Stop before S1-8A.

Initial verification matched the accepted commit and branch. The only pre-existing edit
was owner-authorized S1_4B_RESULTS.md. It stays UNCOMMITTED, byte-identical and excluded.
Initial/final SHA-256: `efd79f290378b5a23b1f3fafb9cd79b52f3160017a36a21ebd7a0e3f3130260e`.
Original worktree and protected reference baselines are separately retained outside Git.

## Lifecycle, mutations and administrative reads

[FILESYSTEM_LIFECYCLE.md](FILESYSTEM_LIFECYCLE.md) specifies exact fields/bytes, outcome
precedence, resource bounds, access rules and upgrade procedure. Only private fs_unlink,
fs_rmdir and fs_rename_replace are added, using existing UID-owned development/cluster-test
control, real libraft and synchronous WAL-backed RocksDB transactions. Production stays off.

ACTIVE inode HGFR v1 and all keys preserve accepted bytes. A retained inode uses HGFR
value schema2, common/type-specific fields followed by one explicit lifecycle byte=1.
No reserved/content bit is repurposed. Content/type/identity remain independent of lifecycle.
Active ordinary nondirectories have aliases>0; retained have0. Active ordinary directories
have one alias/canonical parent; retained directories have aliases0/subdirs0/no child edges,
has_parent=false and decoded zero parent, with no parent bytes. They are never self-parented
roots. Volume roots remain active reserved `(V,11)` self-parent directories with zero
ordinary incoming aliases. No retention clock, tombstone, pin or speculative counter.

Unlink validates governance/volume, active directory parent, exact source dentry/reverse
alias/active child, same-origin policy, expected parent/child identity/generation and
checked arithmetic. It accepts all five supported nondirectory types, never following
symlinks or touching host resources. One transaction removes the pair, decrements child
aliases, increments child gen/ctime, updates parent gen/mtime/ctime once, and transitions
only a final-unlinked child to retained. Inode/payload/identity/other attrs stay.

Rmdir is separate, rejects roots/type mismatch/nonempty directories and verifies exact
canonical parent/one alias. Actual emptiness uses one prefix seek, at most one observed
row and no iterator advances, validating the first edge/alias/child if present. Missing
children with positive subdir count or an observed directory with zero count is corruption.
It never counts/scans the complete directory. The valid starting graph supplies remaining
count invariants. Success removes the pair, decrements parent subdirs, updates each inode
once and retains/detaches the empty child. No recursive removal or inode deletion.

Replacement uses new opcode65; accepted opcode62/non-overwriting HGNS behavior remains.
Mandatory destination_presence distinguishes any/absent/present. Expected destination OID
and/or generation is allowed only with present; half identities and noncanonical absent
fields reject. Source conditions retain S1-6A's exact parent/child guards and conjoined
same-parent generation conditions. All relevant relationships/conditions precede no-op.
Nondirectory may replace any supported nondirectory; directory only empty ordinary directory.
Mismatched types, nonempty/root/cross-origin/cycle cases refuse. Same edge or distinct
aliases to the same nondirectory are successful no-ops preserving both names and every
filesystem byte, even with exhausted generations. No exchange/whiteout or implicit old-op
replacement exists.

One complete plan replaces the destination dentry, removes victim alias/source pair,
inserts moved alias, updates source/victim and each distinct parent once. Source aliases
stay fixed; victim aliases fall one, remaining active if others exist or retained at zero.
Victim directory detaches. Same-parent directory replacement net subdirs is minus1;
cross-parent source is minus1/destination net0; absent destination retains accepted move
counts. Known prior directory edges impose lower-bound checks even on net-zero effects.
No wrap/saturation/repair/double generation update. Replicated time supplies child/victim
ctime and parent mtime/ctime; unrelated attrs/timestamps/payloads remain. No descendants edit.

Moved relationship generation is checked source generation+1 in both representations,
never inherited from the victim. New relationships at reused names still start1. It is
not a standalone per-key incarnation proof. Parent generation and/or complete child OID
plus inode generation qualify stale-sensitive references. No filename tombstones or new
identity. Idempotent retries do not repeat updates; conflicts discard provisional edits.
Affected parent cursors invalidate; moved directory cursors conservatively invalidate;
no-ops/conflicts/retries/unrelated directories preserve their applicable generations.

Direct administrative object/readlink inspection reports active/retained-unlinked with
existing leader/barrier consistency. Retained symlink targets are diagnostic and never
resolved. Retained directory child lookup/enumeration returns ESTALE; edges to retained
children are corruption. Creation/special creation, attributes, linking and namespace
parents all enforce active lifecycle; no resurrection or generic lifecycle mutation.
No external authorization/handle-access qualification or content reads are claimed.

## Engine, portable commands/results and recovery

The existing namespace planner/helper module owns shared exact relationships, parent
checks, retirement, emptiness, timestamp/count changes and ancestry. The existing engine
obtains its OWN complete plan under its existing mutex and compares every exact prior/
absence before staging. Callers cannot provide edits or independent deletion lists.
No new database, consensus, allocation/locking system or raw persistence owner.

One existing sync-WAL WriteBatch includes filesystem edits, deterministic result/request,
receipt and actual Raft term/index. Success follows actual quorum commit and durable FSM
apply. Storage/corruption/uncertain writes retain fail-stop74 and verified replay; timeout/
leadership loss remains unknown outcome. No synthetic positions, repair or initialization.

63 FS_UNLINK /64 FS_RMDIR use HGRC v1, explicit BE schema1/reserved0, bounded request,
cluster, parent OID/name, flags for expected parent gen/child OID/child gen, canonical
zero absent values, positive selected gens and i64/u32 replicated timestamp. Payload77+R+N,
max command476/aligned480. 65 FS_RENAME_REPLACE has accepted62 field order plus presence,
destination condition flags/OID/gen, 26 explicit bytes: payload129+R+S+N, max783/aligned784.
Old61/62 command and result bytes remain unchanged. All43 accepted command vectors compare
identically against actual accepted source. Total46 opcodes are classified/fenced.

HGLR v1 is104 explicit bytes: affected OID/gen, source/removal parent gen, destination gen
(zero on removal), relationship gen, changed/removed/has_replaced/lifecycle bytes, replaced
OID/gen/lifecycle and zero reserved fields. Removal distinguishes still-active from final
retained transition; replacement identifies the victim. No-op reports prior gens/no victim.
All five namespace commands share existing fn+cluster request scope and complete-command
canonical fingerprints. Identical retry returns original result; other contents/opcode
reuse conflicts6. New outcomes65557 retained,65558 nonempty,65559 type mismatch,65560
changed destination condition. Other accepted root/source/name/stale/cycle/overflow outcomes
remain; corrupt state is not a successful business operation. Inspect outcome before JSON
placeholder identity fields. Exact offsets and first-error precedence are in the contract.

Graph validation keeps O(N log N)/O(N) iterative structure, all prior origin/allocation/
anchor/root/alias/type/generation/count/active-ancestry invariants, rejects active orphans,
retained positive links/children/edges/roots, and enforces detached representation. No
relationships/counts/lifecycle repair or inferred adoption. All graph/checkpoint caps stay.
Retained records export/install/replay unchanged. Installation must preserve every local
retained inode byte-for-byte; ahead-state validation also preserves checkpoint-retained
records exactly. No checkpoint can silently drop/resurrect/alter immutable retained objects.
Prefix/receipts/counter monotonicity, atomic install and physical ed/ea exclusion remain.

Current HGRP v10/HGRS v7 gate lifecycle/mutation capability after compaction. Old supported
checkpoint formats remain readable under their existing restrictions; resealed pre-v7
with retained records refuses. Actual fc47dd5c source was git-archived/built: incompatible
peers isolate, new retained history and v7 compacted history refuse. A separate active-only
v1-record new-command history verifies unknown opcode refusal; some retained stores fail
earlier at the old value decoder, also correctly refusing. Same-store old/current upgrade,
full-history reconstruction from an explicitly earlier PRIVATE test DB, original results,
checkpoint transfer to lagging voter/learner and restart are tested without reinitializing.
Stop/upgrade all members together, keeping histories/bindings/identities/manifest. No rolling
old peer mix, automatic migration, history deletion for downgrade or source-only rollback.
Use reviewed complete pre-upgrade backups for rollback.

## Access patterns and resource implications

Unlink/empty rmdir: <=14 point gets including two begin-control/request reads, two puts/
two deletes. Rmdir adds one prefix seek/no advances; observed nonempty adds two gets for
exact reverse/child validation. Occupied replacement: same-parent <=21 gets, five puts/
three deletes; cross-parent <=23 gets, six puts/three deletes; directory adds destination
ancestry D. No whole-directory or filesystem scan per mutation.

Max staged filesystem key/value bytes including delete keys:4966 removal,10705 same-parent,
10860 cross-parent replacement, plus bounded existing controls (<16KiB total here). Engine
1024 writes/4MiB batch/1MiB values/4096 result bounds are unchanged. Nine-row plan heap76776
bytes; native inode4248, RaftCmd6080, read result7280 remain existing optimization backlog.
Largest retained value4214 bytes (one more than maximum active symlink); global caps are
not raised. Ordinary admin frames stay4096; existing marked special/readlink extension
continues to carry maximum symlink diagnostic payloads only.

GCC O2 stack-usage frames are prepare43136, relationship18016, engine4672 bytes, nested and
compiler-dependent; these are not total process/cache or sanitizer memory promises. No
recursive ancestry. Accepted constant-memory Brent bound524288 point gets and 40000-depth
fixture remain. Slow storage can block the FSM/event loop, cause elections/deadlines and
unknown outcomes; no latency/security/scalability or power-loss qualification is claimed.

Retained objects, receipts and original results accumulate indefinitely in RocksDB and
checkpoints. They consume unchanged32MiB/131072-record caps; no GC/expiry/pruning/reclaim
boundary is inferred from checkpoints. Deep ancestry, barrier/paging scalability, export/
transfer limits, receipt retention and maximum decoded structures remain production backlog.

## Actual verification

Fresh final native builds succeeded without warnings. New normal native/packed units
passed with independent complete retained record, command and result goldens, truncation,
invalid lifecycle/detachment/presence fields and output-publication checks. Strict sanitizer
units also passed. New process tests use actual authoritative creates/removals/replacement
and real libraft/RocksDB; no offline fixture stands in for namespace success.

| Process suite (plus its C units where applicable) | Normal | Strict ASan/UBSan |
| --- | --- | --- |
| Recovery | 5/5, 11.557 s | 5/5, 14.440 s |
| Bootstrap/volume | 12/12, 27.509 s | 12/12, 34.557 s |
| Typed reads | 9/9, 21.448 s | 9/9, 25.247 s |
| Ordinary create | 9/9, 28.809 s | 9/9, 25.570 s |
| Special types/attributes | 11/11, 36.237 s | 11/11, 34.951 s |
| Accepted link/non-overwrite rename | 12/12, 36.865 s | 12/12, 42.055 s |
| New retained removal/replacement | 13/13, 59.075 s | 13/13, 62.316 s |

Filesystem codec native/packed and graph/checkpoint suites passed in both modes, retaining
120005-record/40000-directory scale and >32MiB valid Stage0-control-history reopen tests.
Full Stage0 acceptance: normal11/11 suites,83/83 Python cases, 226.222s;
strict sanitizer11/11,83/83, 263.569s, plus all C/static checks. Final failures0,
skips0, runtime sanitizer findings0. Mutation audit,43-vector preservation, source scope,
whitespace, documentation links, original hashes and protected refs pass as archived.

New thirteen-process coverage includes all nondirectory final/multiple aliases in governance
and unattached volumes, exact retained payload/attributes/identity, diagnostic reads and
mutation fences, rmdir with every child type, all25 nondirectory replacement pairs,
remaining-victim aliases, same/cross-parent directory replacement/net counts/subtree identity,
no-ops/cycles/type/nonempty refusals, old62 preservation, presence/source/destination guards,
max raw names/request sizes, name reuse without inode reuse, cursor behavior, conflicting
retries and original results. Races include unlink vs link/rename/attrs, concurrent final
alias removals, rmdir vs create/move, replacement vs link/create/competing observed victims,
and authoritative reads. Every result uses serialized prior state.

All three new commands exercise eight actual process-kill boundaries and RocksDB before/
after-persistence errors, original-result recovery and unchanged counter/physical digests.
Cluster tests cover real leader death committed-before-apply, surviving quorum/former-leader
refusal, follower/leader application errors, four processes/three voters+learner,140 retained
objects compacted/transferred to lagging voter and learner, replication/digest convergence,
restart and independent fragment persistence. Existing S1/Stage0 concurrency, directory
cycle contention, deep/corrupt ancestry, network-cut, persistent failure and checkpoint
interruption cases continue to pass.

A new real-I/O ordering case delays the installed libuv worker completion while peers
acknowledge actual replication. Without only the new receive guard, an isolated comparison
binary reproducibly fail-stops at committed7/stored6/applied6; no metadata success occurs.
The current guard completes replacement/unlink/rmdir and records actual acknowledgment
deferral. It drops only successful current-term AppendEntriesResult hints beyond the
leader's backend-confirmed prefix, leaving higher terms/rejections untouched. Native
heartbeats retry; no queued-message memory, fabricated vote/quorum/ack/index or alternative
consensus exists. The independent FSM fail-stop, follower commit-hint and snapshot guards
stay intact. Local I/O stalls still imply latency/unknown outcomes, not rollback.

Isolated native real-RocksDB fixtures additionally abort after all nine replacement stages
and all four unlink/rmdir stages, verify no partial source/victim/lifecycle/parent changes,
exercise overflow/count inconsistencies, reject active orphans/retained edge targets and
malformed detachment, export/decode/install retained graphs with local physical preservation,
and refuse immutable-retained rewrites and pre-v7 relabelling. Fixtures use explicit test
positions/raw helpers only in standalone tests; no fixture writer/fault flag is linked into
a normal daemon. Independent-process namespaces are created by actual commands.

Earlier failed runs are retained, not counted as passing: one new C test indentation
warning under Werror; old codec/checkpoint negative expectations for newly supported
versions; an intentional old-peer replication wait; old decoder refusal occurring before
log validation; restart readiness and a voter accidentally restarted without test-only
fault wrappers. Harness expectations/lifecycle fault setup were corrected. The first full Stage0 strict
sanitizer run also failed one real snapshot stress case (10/11 suites,82/83 Python cases):
its leader reached committed401/stored400 before local completion and correctly fail-stopped.
That exposed the leader acknowledgment-delivery ordering path above. The first attempted
file-write/AIO delay did not exercise the installed worker backend; the corrected real
worker-delay comparison proves the condition and fix. No failure was hidden with retries
or looser invariants; complete acceptance was rerun after the fix. Review also
added immutable-retained snapshot checks and known-edge net-count bounds. No validation
was weakened and no accepted command/active record encoding changed.

Installed libraft0.22.1/libuv1.48.0/RocksDB8.9.1 are real prebuilt, uninstrumented libraries;
sanitizers cover repository code. Existing sanitizer EC shared-logger/FORTIFY null-format
compiler warnings remain. Final new/native builds are warning-free; no runtime sanitizer
reports. Tests qualify process crashes/injected uncertain errors, not arbitrary hardware
power cuts/media failures, hostile peers, native ISA-L or production authentication.

Evidence: `/tmp/hivefs-s1-7a-g6s_jul7/`, *-guard-normal/asan final logs, complete Stage0 reports, earlier failures,
accepted/current vectors, old binary digest, stack usage, excluded-report initial/final
hash and original/reference preservation snapshots. Checksummed durable copy is outside
Git under `hiveFS-development-archive/stage1/s1-7a-<commit>-<UTC>/`. Binaries/databases/old
source archives are excluded. The report cannot contain its own commit hash.

## Remaining decisions and stop boundary

Retained is indefinite, not proof of reclamation safety. Durable/fenced open handles,
leases/pins, version/snapshot/CAS reachability and reviewed final deletion/GC are future
contracts. No automatic expiry, inode deletion/reuse/resurrection, content or physical
allocation/deletion, runtime special objects, cross-volume/junction/export/path operations,
external principal/ACL security, advanced volumes, SQL/legacy adoption, clients/kernel or
filesystem snapshots/GC is introduced. Production stays disabled.

Stage1 completion still needs explicit decisions on external authenticated service and
fencing, content publication prerequisites, legacy transition disposition and eventual
Hi-Command/client mapping/integration. Preparing these namespace foundations does not
authorize them or complete production qualification. S1-8A or any later work requires
separate authorization.

Only local stage1-development advances. The owner-confirmed original README edit is
preserved at its authorized hash; all other original files and main/history/tags/remotes
match initial baselines, no upstream/publication. The authorized S1-4B report edit stays byte-identical,
uncommitted and excluded. **Stop after S1-7A for review. Do not begin S1-8A.**

## Exact changed-file inventory (owner report excluded)

- `hive/guard/ALLOCATION.md`
- `hive/guard/CHECKPOINTS.md`
- `hive/guard/CLUSTER_TEST.md`
- `hive/guard/FILESYSTEM_ATTRIBUTES.md`
- `hive/guard/FILESYSTEM_BOOTSTRAP.md`
- `hive/guard/FILESYSTEM_CODEC_FORMAT.md`
- `hive/guard/FILESYSTEM_CREATION.md`
- `hive/guard/FILESYSTEM_GRAPH_VALIDATION.md`
- `hive/guard/FILESYSTEM_LIFECYCLE.md`
- `hive/guard/FILESYSTEM_NAMESPACE_CONTRACTS.md`
- `hive/guard/FILESYSTEM_NAMESPACE_MUTATIONS.md`
- `hive/guard/FILESYSTEM_READS.md`
- `hive/guard/FILESYSTEM_RECORD_MODEL.md`
- `hive/guard/FILESYSTEM_SPECIAL_OBJECTS.md`
- `hive/guard/METADATA_TRANSACTIONS.md`
- `hive/guard/MUTATION_INVENTORY.md`
- `hive/guard/Makefile`
- `hive/guard/PRODUCTION_READINESS.md`
- `hive/guard/REAL_RAFT.md`
- `hive/guard/S1_7A_RESULTS.md`
- `hive/guard/STAGE1_PLAN.md`
- `hive/guard/hive_guard_consensus.c`
- `hive/guard/hive_guard_control.c`
- `hive/guard/hive_guard_fs_codec.c`
- `hive/guard/hive_guard_fs_codec.h`
- `hive/guard/hive_guard_fs_create.c`
- `hive/guard/hive_guard_fs_graph.c`
- `hive/guard/hive_guard_fs_namespace.c`
- `hive/guard/hive_guard_fs_namespace.h`
- `hive/guard/hive_guard_fs_namespace_control.c`
- `hive/guard/hive_guard_fs_read.c`
- `hive/guard/hive_guard_fs_read_control.c`
- `hive/guard/hive_guard_fs_txn_internal.h`
- `hive/guard/hive_guard_metadata.c`
- `hive/guard/hive_guard_mutations.def`
- `hive/guard/hive_guard_raft.h`
- `hive/guard/hive_guard_raft_codec.c`
- `hive/guard/hive_guard_raft_opcodes.def`
- `hive/guard/hive_guard_raft_transport.c`
- `hive/guard/hive_guard_snapshot_store.c`
- `hive/guard/hive_guard_txn.c`
- `hive/guard/tests/README.md`
- `hive/guard/tests/raft_command_samples.h`
- `hive/guard/tests/raft_integration_faults.c`
- `hive/guard/tests/run_fs_lifecycle_tests.sh`
- `hive/guard/tests/run_fs_lifecycle_unit_tests.sh`
- `hive/guard/tests/run_raft_codec_tests.sh`
- `hive/guard/tests/run_raft_integration_tests.sh`
- `hive/guard/tests/test_fs_checkpoint.c`
- `hive/guard/tests/test_fs_codec.c`
- `hive/guard/tests/test_fs_lifecycle.c`
- `hive/guard/tests/test_fs_lifecycle.py`
- `hive/guard/tests/test_fs_namespace.py`
- `hive/guard/tests/test_fs_recovery.py`
- `hive/guard/tests/test_fs_special.c`
- `hive/guard/tests/test_metadata_routing.py`
- `hive/guard/tests/test_mutation_audit.py`
- `hive/guard/tests/test_mutation_fences.c`
- `hive/guard/tests/test_raft_codec.c`
- `hive/guard/tests/test_raft_dispatch.c`
- `hive/guard/tests/test_raft_snapshots.py`
