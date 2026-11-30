# Retained unlink, directory removal and rename replacement (S1-7A)

This stage enables only private administrative `fs_unlink`, `fs_rmdir` and
`fs_rename_replace` on the existing UID-owned Unix socket in development/cluster-test.
They use the existing real libraft FSM and one synchronous WAL-enabled RocksDB batch.
Production remains disabled. Removal of a name, retention of an inode and physical
reclamation are separate events. No inode is deleted or reused; no reclamation,
resurrection, runtime special-file access, content or physical-storage change exists.

## Lifecycle and portable records

Decoded `hg_fs_inode.lifecycle` is ACTIVE=0 or RETAINED=1, independent of content/type.
All accepted ACTIVE HGFR v1 bytes and HGFS v1 keys remain unchanged. HGFR **value
schema 2 is exclusively a retained INODE**: same 16-byte envelope and common inode
fields/offsets, the applicable existing type payload, then exactly one lifecycle byte
=1. Schema-2 active, unknown state, other schema-2 kinds, reserved fields, trailing
bytes and invalid type payloads refuse. This is not a reinterpretation of a reserved
field or content discriminator. V1 decodes as active; an unexplained active orphan
still fails graph validation. No on-disk rewrite occurs at upgrade.

Ordinary active nondirectories have positive incoming aliases; retained have zero.
Active nonroot directories have one alias and a valid canonical parent. Retained
directories have zero aliases, zero immediate subdirectories and no child edges;
`has_parent=false`, omitted parent bytes and decoded `(0,0)` is their explicit detached
representation. They are never self-parented roots. Roots `(V,11)` are always active,
self-parented directories with zero ordinary incoming aliases and their existing volume.

Retained value sizes: regular/FIFO/detached directory 117; device 125; symlink 119+L,
maximum **4214 bytes** for L=4095. Active sizes stay 116/132/124/118+L. Maximum key295,
transaction value1MiB, checkpoint32MiB/131072 records and all existing bounds stay.
No open counters, retention clocks, deletion tombstones or speculative policy fields.

## Removal contracts

Both removal commands take cluster context, request ID, parent composite, raw name,
optional expected parent generation, expected child OID and child generation, and the
replicated operation timestamp. Expected OID requires both components; absent conditions
encode zero and present generations are positive. All checks use serialized prior state.
Governance and volume must exist; parent must be active directory; source and exact
reverse alias must exist and agree with an active same-origin child. Roots refuse.
Missing source is a durable conflict, not a successful idempotent delete. Only identical
request replay returns its original successful result after the name disappears.

Unlink accepts every supported nondirectory: empty regular, symlink, FIFO, character,
block. It removes one exact pair, decrements child aliases and increments child gen/ctime,
increments parent gen/mtime/ctime, preserving other attrs, payloads and parent counts.
Remaining aliases keep the inode active; final removal encodes it retained. Symlink
strings are never resolved and device/FIFO host resources are never accessed.

Rmdir requires ordinary active directory aliases=1 and exact canonical-parent agreement.
Its bounded child-prefix check performs **one seek, at most one row, no next()**. Any
observed edge is validated with its reverse/child before returning nonempty. Missing
children with positive subdirectory count, or an observed directory with zero count,
is corruption. Full recovery graph certification supplies the other count invariants;
this probe does not claim to count a directory. A legitimate file/special child also
makes it nonempty. No recursive scan or descendant edit occurs. Success removes the
edge pair, decrements parent subdirs, updates parent once, and retains/detaches the child
with gen/ctime increment. Its own atime/mtime and all unrelated fields are preserved.

## Explicit replacement, preconditions and no-ops

Opcode62 / `fs_rename` retains exact accepted bytes, HGNS results and non-overwriting
semantics. `fs_rename_replace` is a **new operation**, not an option that changes old
commands. It takes all opcode62 source/destination parent/name, generation and expected
source OID conditions plus mandatory administrative `destination_presence`:

| Presence | Meaning | Optional destination conditions |
| --- | --- | --- |
| `any` /0 | Act on current destination, absent or present | None |
| `absent` /1 | Require no destination | None |
| `present` /2 | Require a destination | OID and/or positive inode generation |

Unknown/absent presence text, half OIDs, guards with any/absent or noncanonical absent
binary fields reject. Present without guards intentionally acts on the current object;
specific observed-object replacement supplies complete OID, optionally generation.
Both same-parent expected generation conditions must match the same prior inode.

Nondirectory can replace any supported nondirectory. Directory can replace only an
empty ordinary directory using the same bounded probe. Type mismatch/nonempty/root/
foreign-origin/cycle refuse. Exact same edge and distinct names to the same nondirectory
are successful no-ops **after all applicable relationships and guards**, including
destination conditions, validate. No-op does not require emptiness or spare generation
capacity and changes no filesystem bytes. It does not remove either same-inode alias.

One plan removes the source pair, replaces the destination dentry with the moved edge,
removes the victim reverse alias, inserts the moved reverse alias, updates source,
victim and each distinct parent once. Source alias count stays fixed; victim count
falls one, retaining it only at zero. Victim directories detach. Source identity/type/
content/payload/size/atime/mtime and victim unrelated attrs/payload/atime/mtime stay.
Actual inode updates increment gen once and use replicated ctime; parent updates also
set mtime. Directory moves change canonical parent but never descendants.

| Directory case | Source parent subdirs | Destination parent subdirs |
| --- | --- | --- |
| Same parent, destination absent | unchanged | same inode |
| Same parent, directory replaced | minus1 | same inode, updated once |
| Distinct parents, destination absent | minus1 | plus1 |
| Distinct parents, directory replaced | minus1 | unchanged (remove1+add1) |

Arithmetic is checked as net effects; no saturation/repair/wrap. Nondirectory moves
change no subdir counts. Active destination ancestry uses accepted iterative Brent
validation, at most524288 gets and constant traversal memory, accepts the existing
40000-depth graph. Missing/cyclic/retained ancestry is corruption; valid self/descendant
movement is a deterministic refusal. No path/symlink/junction/subtree traversal.

## Qualified references and reads

Moved source relationship generation increments checked from **its own** generation;
it never inherits a victim generation. Dentry and reverse alias remain equal. New edges
at reused names begin1 under the existing contract. Relationship generation is not a
per-key incarnation proof: stale-sensitive callers use parent generation and/or child
OID plus inode generation. Removed relationships leave no filename tombstones. Reused
names allocate fresh identities only through unchanged creation; counters never retreat.

Actual removals/replacement invalidate affected parent cursors; moved directory's own
inode gen conservatively invalidates its cursors. No-ops, conflicts and retries do not
repeat filesystem changes. Unrelated cursors remain valid. Transaction controls and
actual metadata applied position still advance for logged no-op/conflict outcomes.

Direct private `fs_object_get` and diagnostic `fs_readlink` retain leader/barrier
consistency and report `lifecycle` = active/retained-unlinked. Readlink may inspect a
retained symlink target by OID without resolution. This grants no handle/principal
rights. Child lookup and enumeration require active parents; retained returns ESTALE.
An edge to a retained child is corruption. No per-entry inode reads were added to basic
paging. Removed edges are absent. Volume/anchor roots remain active/protected.

All existing creation, special creation, attributes, hard-link and rename routes refuse
retained requested targets/parents as applicable. An active edge referencing retained
state is corruption. No lifecycle setter, generic overwrite/delete, independent edge
removal, resurrection or reclamation endpoint is exposed. Stored attributes still are
not authenticated principal authorization.

## Command and result layouts

HGRC v1 envelope remains unchanged. All integers below BE, OIDs two u64, signed seconds
i64, names raw1..255, requests1..128. Unknown flags/versions/reserved and truncation reject.

**63 FS_UNLINK /64 FS_RMDIR**, identical payload layout, differentiated by opcode:
schema u16=1, reserved u16=0, request length u16+R bytes, cluster u64, parent OID16,
name length u16+N bytes, flags u8, expected parent gen u64, expected child OID16,
expected child gen u64, operation seconds i64 and nanoseconds u32<1e9. Flags1/2/4
select parentgen/childOID/childgen. Payload77+R+N; maximum command476/aligned480.

**65 FS_RENAME_REPLACE**: exact opcode62 payload field sequence (schema1) followed by
presence u8, destination flags u8, expected destination OID16, expected destination
gen u64. Destination flags1/2 select identity/generation; allowed only with presence2.
Payload129+R+S+N; maximum command783/aligned784. The unchanged opcode62 payload is not
extended or reinterpreted. All ordinary administrative frames remain4096 bytes.

All five namespace operations share `fn + cluster:u64` request scope. Fingerprint is
the complete canonical command, including opcode/conditions/time. Identical retry returns
original outcome/results, including after name removal; cross-command/different contents
reuse is outcome6. Timeout/leadership loss is unknown outcome, never rollback; retry
identical ID/contents. Successful apply requires actual quorum commit and local durable FSM.

**HGLR v1,104 bytes** for63/64/65 (HGNS64 unchanged for61/62):

| Offset | Field |
| --- | --- |
|0|HGLR magic4, schema u16=1, reserved u16=0|
|8|Affected/moved OID16|
|24|Affected/moved inode generation u64|
|32|Source/removal parent generation u64|
|40|Destination parent generation u64; zero for removal|
|48|Moved destination relationship gen, or removed source relationship gen u64|
|56|changed u8|
|57|removed u8 (unlink/rmdir only)|
|58|has_replaced u8 (actual replacement only)|
|59|Affected object lifecycle u8|
|60|Replaced lifecycle u8; zero absent|
|61|Three reserved zero bytes|
|64|Replaced OID16; zero absent|
|80|Replaced inode gen u64; zero absent|
|88|Sixteen reserved zero bytes|

No-op reports prior generations and changed=false, no replaced object. Removal reports
resulting lifecycle; replacement identifies its victim and resulting lifecycle. Inspect
outcome before result fields: conflict JSON placeholders are not successful identities.

Error precedence: syntax before submit; existing request replay/reuse before execution;
governance, origin policy/volume, parent state, expected parent conditions, source/root,
exact alias/child integrity, expected child/type, destination integrity/conditions,
no-op, victim type/emptiness/gen, source/parent/relationship capacity, ancestry/count
checks, then complete staging. Removal checks type/emptiness/count before capacity.
New outcomes65557 retained,65558 nonempty,65559 removal/replacement type mismatch,
65560 destination condition changed. Existing missing/source/name/root/cycle/stale/overflow
outcomes remain documented in [FILESYSTEM_NAMESPACE_MUTATIONS.md](FILESYSTEM_NAMESPACE_MUTATIONS.md).
Corruption/storage/uncertain writes fail-stop rather than business-success; no repair.

## Transaction ownership, recovery and resources

Existing `hg_meta_txn_fs_namespace` prepares its own complete plan and compares all exact
priors/absences under the existing transaction mutex before staging. Callers cannot
supply edits. One existing sync-WAL batch includes all edits, results/idempotency,
receipt and actual Raft term/index. Provisional failures discard filesystem edits.
No raw write owner, database, allocation, consensus or lock implementation was added.

Graph validation remains O(N log N) time/O(N) workspace. It validates lifecycle-specific
counts/parents, allocation authority and every old volume/anchor/edge/type/gen/count/cycle
invariant. Retained records cannot own/receive ordinary edges or appear in active ancestry.
A zero-alias active object remains corrupt. No recovery repair or inferred adoption.
Retained inodes are immutable: checkpoint install must preserve every local retained
record exactly; ahead-state verification must retain checkpoint-retained records exactly.
Existing receipt-prefix/counter-monotonicity and one-batch install guarantees remain.

Current **HGRP v10**, **HGRS v7** preserve capability after compaction. Prior supported
checkpoint versions remain readable with their prior type/graph restrictions; pre-v7
cannot carry retained schema2 even if resealed. Actual S1-6A binaries must refuse new
retained history and compacted v7, and cannot exchange current peer messages. Some old
startups refuse the new value before log validation; active-only new-command histories
separately test unknown-opcode refusal. Stop/upgrade all members together, keep all
identities/bindings/manifest/history, restart without initialize/prepare. Source-only
rollback unsupported; use reviewed complete pre-upgrade backups. No migration/rebootstrap.

| Operation | Filesystem puts/deletes | Point gets including two begin controls |
| --- | --- | --- |
|Unlink / empty rmdir|2/2|at most14; rmdir adds one prefix probe|
|Replacement same parent, occupied|5/3|at most21|
|Replacement distinct parents, occupied|6/3|at most23, directory adds ancestry D|

These are transaction reads; existing callback durability verification, diagnostic/status
reads and checkpoint/recovery work are separate.

Nonempty probe adds two point gets for observed alias/child. No directory/filesystem
scan occurs per mutation. Maximum staged filesystem key/value bytes (delete keys included):
removal4966; same-parent replacement10705; cross-parent10860. Add existing controls;
all stay below16KiB for these bounded commands/results, far below existing4MiB/1024-write
transaction caps. No cap was raised. Plan heap76776 bytes (nine complete before/after
rows), native inode4248/RaftCmd6080/read result7280 remain the existing large decoded
structure concern. Native GCC O2 stack-usage frames: prepare43136, relationship18016 and engine4672
bytes (nested; not a summed process-memory or sanitizer-stack promise). Fixed record/codec
scratch is bounded with no recursive ancestry. Compiler stack-usage evidence is retained; library
cache/transport/RocksDB memory is not described by these application sizes.

Ancestry work is O(depth), constant traversal memory; slow point reads block the Raft
FSM/event loop, can cause elections/deadlines, and carry the existing unknown-outcome
rules. No latency/scalability claim. Retained objects, receipts and original results
accumulate indefinitely in RocksDB/checkpoints and consume existing caps. Checkpoints
are not retention/GC boundaries. No automatic pruning/expiry/deletion. Deep ancestry,
barrier/paging throughput, bounded snapshot transfer/export, receipt history and decoded
structure memory remain future production work.

Run `make -C hive/guard test-fs-lifecycle` and
`SANITIZE=1 bash hive/guard/tests/run_fs_lifecycle_tests.sh`, all existing Stage1 suites
and complete normal/sanitizer Stage0 acceptance. [S1_7A_RESULTS.md](S1_7A_RESULTS.md)
records actual final results and distinguishes authoritative operations from isolated
boundary/corruption fixtures. Tests never replace actual consensus with mocks.

Stop after S1-7A. Open-handle/fencing/pins, snapshot/version reachability, final deletion/
GC, nonempty content, external authentication, client integration and Stage1 completion
need separate contracts and authorization. S1-8A is not authorized. Production stays off.

## S1-7A local-log completion ordering

Full sanitizer acceptance exposed a leader with committed401/stored400 before its local
append callback. The FSM correctly fail-stopped without applying/acknowledging401. The
shared 0.22.1 receive guard now discards only successful current-term AppendEntriesResult
hints beyond the leader's backend-confirmed last_stored. Actual native heartbeats retry;
no message queue, fabricated acknowledgment, quorum, term, vote or applied index is added.
Higher-term results and rejections always reach libraft. Existing follower commit-hint and
snapshot-overlap guards plus the independent FSM position check remain unchanged. Deferral
can delay results under slow local I/O; unknown outcomes and fail-stop rules remain.

The separately linked test wrapper delays only the completion of actual libuv worker I/O,
leaving work/data/requests and network/event-loop processing intact. An isolated comparison
binary with only this receive guard removed reproduces the original fail-stop; the normal
guard succeeds and records actual deferral. This qualifies the installed backend, not an
untested native-AIO implementation or arbitrary hardware durability. No production fault
switch or alternate consensus is added.
