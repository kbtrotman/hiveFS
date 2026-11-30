# S1-6A results: atomic ordinary hard links and restricted rename

Accepted base: `90b266bb772edca142b276ee51b9de5ddfb34d2e`. Local stage1-development in
`/home/ktrotman/Documents/source/hiveFS-stage1`, no upstream. One local commit; its hash
is in the completion response/git log, not embedded in itself. Stop before S1-7A.

The initial source base matched. The only pre-existing worktree edit was the owner's
pasted completion summary in S1_4B_RESULTS.md. The owner explicitly approved preserving
that edit byte-for-byte and excluding it from this commit. It is neither rewritten nor
claimed clean. Original worktree/protected-reference baselines are retained separately.

## Implemented contracts

[FILESYSTEM_NAMESPACE_MUTATIONS.md](FILESYSTEM_NAMESPACE_MUTATIONS.md) documents exact
conditions, bytes, conflicts, generation/reference semantics, staging, ancestry bounds,
resource implications and upgrade policy. Only private fs_link and fs_rename are added,
using the existing uid-owned Unix socket, actual libraft and sync-WAL RocksDB transactions.
Production and later namespace operations stay disabled.

Hard links target any existing supported nondirectory: empty regular, symlink, FIFO,
character or block. They reference the same immutable OID; symlinks are not followed.
Directory/root targets refuse. Parent/target/volume/governance, raw name absence, same
origin, optional target/parent generations and checked count/generation capacity are
validated in serialized authoritative state. Existing names conflict even when already
referencing target; only identical request replay returns original successful creation.
Target aliases/gen increment once and ctime uses replicated operation time. Parent gen
increments once with mtime/ctime; target atime/mtime/payload and parent atime/incoming
aliases/subdirectory count/other attrs remain. No allocation, content or physical change.

One rename handles same-parent names and same-origin cross-parent moves, including
directories. It resolves source from replicated parent/name and exact reverse alias,
then child metadata. Optional source/destination parent generations, expected child OID
(pair, both fields or neither), and child generation guard stale requests. On same-parent
operations both supplied parent conditions must match the same prior inode; contradictory
values are deterministic parent-stale conflict. They are not dropped or normalized.
All applicable governance/relationship/child/parent conditions validate before no-op.

Absent source conflicts; absent destination permits actual mutation. Exact same edge
and distinct aliases to the same nondirectory inode are successful no-ops preserving
all names/filesystem bytes, counts, generations/times, even when generations are exhausted.
Different-inode destinations conflict, including empty directories. No replacement,
exchange/whiteout, automatic unlink or retained-zero-link state is implemented. Stored
corruption is a failure, not masked as a harmless destination conflict.

Actual rename removes exact source DENTRY/ALIAS, inserts matching destination pair,
updates child gen/ctime and each distinct parent's gen/mtime/ctime. Child incoming aliases,
identity/origin/type/content/size/payload/atime/mtime remain. Same parent is touched once,
with no subdirectory count change; cross-parent nondirectories change no subdirectory
counts. Moving a directory changes canonical parent and decrements/increments source/
destination immediate-subdirectory counts, preserving its own count. No descendants
are modified. Checked overflow/underflow never wraps, saturates or repairs values.

Volume roots remain reserved self-parent directories associated with their logical
volume. They can be ordinary parents but not ordinary rename sources/hard-link targets.
Anchor/volume records are read-only. Unattached roots work by global OID; underlying
independent-origin relationship fields are not narrowed by temporary same-origin policy.
No hard-link type, extra identity, path registry or physical-placement dependency.

## Relationship generation and cursor decisions

Fresh hard-link edges retain generation 1. Rename preserves relationship continuity
across keys through checked source generation +1 in both representations; moving away
and back yields 1->2->3 rather than reset. New edges at vacated names start 1 and do not
inherit a former edge's continuity. A relationship generation alone is NOT a per-key
incarnation token. Stale-sensitive references bind parent generation and/or child OID
plus inode generation; the new API accepts no standalone relationship-gen guard as
sufficient proof. These counters never wrap/reuse, and intervening membership/ref/attr
changes advance their relevant guards. Omitting guards intentionally acts on current
serialized state. No extra persistent incarnation allocation or tombstone was introduced.
Future unlink/replacement must preserve this qualified-reference contract or seek review.

Link invalidates destination cursors; rename invalidates one/two parent cursors. Moved
or renamed directory inode generation also conservatively invalidates its own cursors
without immediate-child changes. Unrelated cursors stay valid. No-ops/failures do not
change data generations; retries do not repeat updates. Controls/applied metadata position
still advance for logged no-op/conflict results, distinct from filesystem record bytes.

## Engine, commands and deterministic results

New hive_guard_fs_namespace.c/.h owns command validation, keyed relationship/parent/child
checks, outcomes, ancestry, typed complete-plan construction and result bytes. New
hive_guard_fs_namespace_control.c/.h parses only two strict administrative operations.
Existing txn.c hg_meta_txn_fs_namespace takes a complete command, obtains its OWN prepared
plan and rechecks every exact prior/absence under the same existing mutex, then stages
all changes. Callers cannot supply edits; no independent edge deletion, arbitrary typed
overwrite, raw SQL/KV writer, separate database/consensus/lock or unlink endpoint exists.
The no-op progress seam enables separately linked test-only wrappers to abort at each
staged edit; no production fault switch or metadata bypass is added.

One existing synchronous WAL-enabled WriteBatch persists all edges/inodes/parents and
original request/result, receipt and actual Raft term/index. Business conflicts discard
all provisional writes, including source removal; storage/corrupt/uncertain errors retain
existing fail-stop and committed-command recovery. Success is released only after actual
quorum commit and durable local FSM apply. No synthetic mutation position, fabricated
relationship, counter reconstruction or migration. All node modes share the codec/FSM.

Unique new **61 FS_LINK / 62 FS_RENAME**, unchanged HGRC v1 envelope. Explicit BE payload
schema u16=1/reserved u16=0, length-delimited request/names, complete OIDs, conditions,
positive selected generations/zero absent values, i64 seconds/u32 nanoseconds. Link flags
bits0/1 select target/parent generation; rename bits0/1/2/3 select source parent,
destination parent, child OID and child generation. Unknown bits/versions/reserved/lengths
reject deterministically. Exact layouts are in the operation doc. Link payload 77+R+N,
max command 476/aligned 480; rename 103+R+S+N, max 757/aligned 760. Both fit unchanged
4096-byte admin frames; large marked extension refuses them. All previous 41 command
vectors, including 58/59/60, compare byte-identically against actual accepted S1-4B source.

One **HGNS v1**, 64 bytes, avoids separate redundant link/rename results: magic/schema/
reserved, child OID, child generation, source parent generation (zero for link), destination
parent generation, destination relationship generation, changed byte/seven zeros. Actual
change generations are >=2; link source=0/relationship=1/changed=true. No-op returns actual
prior generations and existing destination edge generation. Failure fields are zero
placeholders; inspect outcome. The common domain is fn+cluster:u64 BE. Full canonical
fingerprint includes opcode/conditions/time; same request returns original result even
after source disappeared; different contents, including across commands, yield conflict 6.
Timeout/lost leadership is unknown outcome, resolved with IDENTICAL ID and contents.

New outcomes 65549 cross-origin, 65550 root protected, 65551 directory link prohibited,
65552 alias-count exhausted, 65553 source missing, 65554 expected child OID changed,
65555 relationship generation exhausted, 65556 directory-cycle refusal. Existing parent/
target/name/gen/subdirectory/conflict outcomes remain; malformed/corrupt/storage errors
are not successful business operations. First-error precedence is explicitly documented.

## Ancestry and resource bounds

Directory cross-parent moves validate the canonical source relationship then follow
only destination's canonical parents to its actual volume root. Missing/type/origin/
canonical/cyclic corruption fails, including bad paths that also contain moved inode;
valid self/descendant movement refuses as business conflict. Symlink/junction targets
and descendants are never followed or enumerated. Iterative Brent detection performs
one point get per advance with constant memory. Bound 4*131072=524288 derives from the
existing accepted graph record cap, not a new small depth restriction. Accepted 40000-
depth graphs remain valid; no global checkpoint limit or persistent format was changed.

Real RocksDB unit fixture: 40020 point gets for 40000 directory depth; final normal CPU
0.068 s, sanitizer 0.361 s. This is a verified deep fixture, not 40000 actual
create RPCs or a cold-disk latency promise. Worst-case slow-storage traversal blocks
the serialized FSM/event loop up to that get bound, potentially causing elections/
client deadlines. No latency or production scalability qualification; unknown-outcome/
recovery rules remain. Existing whole-graph code, roots/aliases/count/authority/cycle
invariants, checkpoint caps/install/prefix/receipt/counter/local-data rules stay unchanged.

Relevant reads: link <=11 +2 begin controls/request; same-parent rename <=15+2;
cross-parent nondirectory <=17+2, directory adds ancestry D. No whole-namespace scan per
operation. Link stages 4 puts; same-parent rename 4 puts/2 deletes; cross-parent 5 puts/
2 deletes, plus three existing controls. Max staged key/value bytes: 5599/6173/6328
respectively; existing 1024 writes/4 MiB data/1 MiB values/4096-byte result limits stay.
Plan fixed heap 59704 bytes (7 before/after rows), freed on all paths. S1-4B decoded
inode 4248, command 6080 and read result 7280 remain future client-cache/concurrency
memory concerns; no optimization is attempted. Application ancestry memory does not
scale with depth; library/cache/JSON overhead is not claimed bounded by sizeof numbers.

## Compatibility and real recovery

HGRP v9 excludes v1..v8 unable to apply 61/62; HGRS export v6 preserves capability after
compaction removes unknown entries despite unchanged readable record schemas. Current
reads supported v1/no-HGFS, original-type v2/v3/v4 and v5; pre-v5 special-type protections
remain. Record/control/allocation/binding/manifest/identity/CAS/EC/client formats unchanged.
Actual S1-4B source was archived/built. It refuses new retained history, rename-only
history, compacted v6 and incompatible current peers. Old stores upgrade without
rebootstrap/identity replacement. Full-history replay from an explicit earlier private
DB recovers original aliases/moves/results; same-store restart/checkpoint recovery and
lagging voter+learner graph installation preserve multiple aliases and directory state.
Coordinated stop/upgrade/restart keeps identities/manifest/bindings/stores and omits
initialize/prepare; no history deletion/migration, rolling old-peer mixing or source-only
rollback. Use reviewed complete pre-upgrade backups for rollback.

## Executed verification

| Verification | Actual final result |
| --- | --- |
| Forced fresh native guard build | Passed, no warnings in final native builds |
| Namespace native real RocksDB + packed pure codec tests, normal | Passed; 12/12 process cases, 40.226 s; zero skips |
| Same strict ASan/UBSan | Passed; 12/12 cases, 38.997 s; zero skips/runtime findings |
| Existing filesystem codec normal / sanitizer | Native/packed golden, boundaries/truncation/mutation/classifier passed |
| Existing graph/checkpoint normal / sanitizer | Real RocksDB atomic install/refusal/failure/reopen, 120005-record/40000-directory scale and large Stage 0 history passed |
| Recovery normal / sanitizer | 5/5 each, 11.471 / 13.483 s; zero failures/skips |
| Bootstrap/volume normal / sanitizer | Units +12/12 each, 29.354 / 32.337 s; zero failures/skips |
| Reads normal / sanitizer | Units +9/9 each, 22.633 / 24.233 s; zero failures/skips |
| Ordinary create normal / sanitizer | Units +9/9 each, 23.356 / 26.586 s; zero failures/skips |
| Special/attrs normal / sanitizer | Units +11/11 each, 36.096 / 39.492 s; zero failures/skips |
| Full Stage 0 normal | 11/11 suites, 83/83 Python cases plus C/static checks; zero failures/skips; 220.63 s |
| Full Stage 0 strict sanitizer | 11/11 suites, 83/83 cases plus C/static checks; zero failures/skips/runtime findings; 276.751 s |
| Previous command preservation | All 41 actual accepted vectors identical; only 61/62 added |
| Mutation/scope/whitespace/link/ref checks | Passed as recorded; 43 opcodes classified, existing raw SQL/KV owners unchanged |

Twelve actual-process cases cover all supported nondirectory aliases and payload/attribute
visibility, same/cross-parent/root/nested subtree moves, max raw names, same-name/same-inode
no-ops, destination conflict, missing/stale/contradictory guards, root/dir/cross-origin
refusal, unchanged identity/count/allocation/physical state and every cursor rule. Actual
concurrent page reads see complete names, never a provisional half-rename. Races cover
same/different hard-link names, one source, multiple sources/destination, rename vs link,
attrs and ordinary create, expected-gen contention and competing directory cycles.
All validate committed serialized prior state, not independent client prechecks.

Both commands exercise eight process-kill boundaries and RocksDB errors before/after
persistence, original-result recovery, real leader replacement/quorum loss, committed-
before-apply replay, full retained history, graph-bearing compaction/voter+learner catch-up
and restart. Physical fragments/counters are independently stored and remain unchanged;
logical counter hashes remain identical for namespace-only operations. Concurrent ordinary
create may legitimately allocate using its unchanged existing path; that is not new
namespace allocation. Actual old peers/history tests use no consensus mocks.

Native units use explicit test positions plus isolated max-count/root/corrupt ancestry/
deep fixtures, not production fixture writers. Abort wrappers after all seven staged
rename edits prove source/destination/inode/parent rollback, with conflict controls durable.
They cover alias/gen/relationship/subdirectory exhaustion and underflow, malformed paths,
root-source protection and exhausted-generation no-ops. Independent BE goldens cover
both commands and common result, every truncated prefix and invalid schema/presence/
reserved fields, native and packed codecs. No fixtures/fault flags/wrappers are linked
into normal daemon; default progress function is read-only/no-op observability.

Initial failures corrected: four new native formatting warnings; unit missing allocation
header and loop formatting warnings; process test reused a rename request ID for a
hard-link missing-target check. The shared domain correctly returned 6. The test now
explicitly verifies cross-command reuse conflict and uses a unique missing-target ID.
No product validation was weakened. Earlier failed logs remain; final completed runs
alone support passing claims. There were no final failures/skips/runtime sanitizer reports.

Installed libraft 0.22.1/libuv 1.48.0/RocksDB 8.9.1 are real prebuilt libraries; sanitizers
instrument repository code, not those libraries. Existing sanitizer EC logger/FORTIFY
null-format compiler warnings remain. Tests establish process-crash/injected-error
behavior, not arbitrary hardware power loss/media corruption, hostile peer hardening,
native ISA-L, production security or latency/scalability beyond current bounds.

Evidence: `/tmp/hivefs-s1-6a-bgeinh04/`, final normal/sanitizer suite logs, complete
stage0-normal/asan reports, earlier failed harness logs, accepted/current vectors,
older binary digests, excluded-report hash and preservation snapshots. Checksummed durable
copy is outside Git under `hiveFS-development-archive/stage1/s1-6a-<commit>-<UTC>/`.
Binaries/databases/baseline source trees are excluded from Git/archive.

## Remaining S1-7A decisions and stop boundary

Retained-unlink/open handles/version/snapshot references, tombstone/pin/fencing/lifetime
and final deletion contracts must precede unlink/rmdir or replacement (including empty
directory replacement). Keep qualified relationship references/incarnation rules stable.
No reclamation/reuse, cross-volume moves/links, directory links, junction/views/export/
path/symlink resolution, nonempty content/CAS/physical allocation, runtime special files,
volume policy/ACL/security/principal authorization, SQL/legacy migration, clients/kernel,
filesystem snapshots/GC or production is enabled. Ancestor latency and existing read/
checkpoint/history/memory limits remain explicit future qualification work.

Original working files and protected main/history/tags/remotes are unchanged; only local
stage1-development advances, no upstream/publication. Owner-approved S1_4B_RESULTS.md
edit stays byte-identical and UNCOMMITTED; it is excluded below. **Stop after S1-6A for
review. Do not begin S1-7A.**

## Exact changed-file inventory (excluding owner edit)

- `hive/guard/ALLOCATION.md`
- `hive/guard/CHECKPOINTS.md`
- `hive/guard/CLUSTER_TEST.md`
- `hive/guard/FILESYSTEM_ATTRIBUTES.md`
- `hive/guard/FILESYSTEM_BOOTSTRAP.md`
- `hive/guard/FILESYSTEM_CODEC_FORMAT.md`
- `hive/guard/FILESYSTEM_CREATION.md`
- `hive/guard/FILESYSTEM_GRAPH_VALIDATION.md`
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
- `hive/guard/S1_6A_RESULTS.md`
- `hive/guard/STAGE1_PLAN.md`
- `hive/guard/hive_guard_control.c`
- `hive/guard/hive_guard_fs_namespace.c`
- `hive/guard/hive_guard_fs_namespace.h`
- `hive/guard/hive_guard_fs_namespace_control.c`
- `hive/guard/hive_guard_fs_namespace_control.h`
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
- `hive/guard/tests/fs_namespace_inspect.c`
- `hive/guard/tests/raft_command_samples.h`
- `hive/guard/tests/run_fs_create_tests.sh`
- `hive/guard/tests/run_fs_create_unit_tests.sh`
- `hive/guard/tests/run_fs_graph_tests.sh`
- `hive/guard/tests/run_fs_namespace_tests.sh`
- `hive/guard/tests/run_fs_namespace_unit_tests.sh`
- `hive/guard/tests/run_fs_special_tests.sh`
- `hive/guard/tests/run_fs_special_unit_tests.sh`
- `hive/guard/tests/run_fs_volume_tests.sh`
- `hive/guard/tests/run_fs_volume_unit_tests.sh`
- `hive/guard/tests/run_raft_codec_tests.sh`
- `hive/guard/tests/run_snapshot_store_tests.sh`
- `hive/guard/tests/test_fs_checkpoint.c`
- `hive/guard/tests/test_fs_namespace.c`
- `hive/guard/tests/test_fs_namespace.py`
- `hive/guard/tests/test_fs_recovery.py`
- `hive/guard/tests/test_fs_special.c`
- `hive/guard/tests/test_metadata_routing.py`
- `hive/guard/tests/test_mutation_audit.py`
- `hive/guard/tests/test_mutation_fences.c`
- `hive/guard/tests/test_raft_codec.c`
- `hive/guard/tests/test_raft_dispatch.c`
- `hive/guard/tests/test_raft_snapshots.py`
