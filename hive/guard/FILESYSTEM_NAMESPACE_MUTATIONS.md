# Ordinary hard links and non-overwriting rename (S1-6A)

S1-7A current lifecycle/removal/replacement contract is in
[FILESYSTEM_LIFECYCLE.md](FILESYSTEM_LIFECYCLE.md): active HGFR v1 bytes are preserved,
retained INODE values use explicit v2, peers HGRP v10 and exported checkpoints HGRS v7.
Private unlink/rmdir and explicit replacement retain objects forever; no resurrection,
reclamation or production activation. Historical stage/version descriptions below
remain their original context.

Private fs_link/fs_rename use the existing uid-owned mode-0600 Unix socket, only in
development/cluster-test, real libraft and the existing atomic RocksDB engine. No
external principal authorization, general path resolver or production activation.
This is restricted non-overwriting rename, not a full POSIX rename implementation.
Replacement, exchange, whiteout, unlink/rmdir, retained-unlink and reclamation remain
disabled. No inode/counter/content/physical allocation or identity conversion occurs.

## Preconditions and deterministic results

All identities remain complete (origin_volume_id:u64,inode_id:u64). Files, symlinks,
FIFO, character and block metadata can have ordinary hard links; directories and
reserved volume roots cannot. A symlink hard link names the inode, never its target.
Same-origin policy is enforced by these operations, not a narrower record encoding.
Roots (V,11) are valid ordinary parents and remain self-parented/root-associated;
anchor and volume records are read, never moved or rewritten. Unattached logical
volumes work through their global root OID. No junction/view/export relationship is added.

Requests carry configured cluster context, 1..128-byte persistent request ID and
replicated changed_seconds:i64/changed_nanoseconds:u32 (<1000000000). Raw names use
hex JSON, 1..255 bytes, no NUL/slash/dot/dot-dot or normalization. All optional generation
conditions have an explicit present bit and nonzero value; absent fields encode zero.
No replica clocks or random values are used.

**fs_link** fields: op, request_id, target_origin_volume_id, target_inode_id,
parent_origin_volume_id, parent_inode_id, name_hex, changed_seconds/nanoseconds.
Optional expected_target_generation and expected_parent_generation guard the target
and destination parent. Target/volume/parent must exist; parent is directory, target
is supported nondirectory with positive aliases, exact destination absent. Existing
names always conflict, even if already referencing this target. Only an identical
request retry returns the original successful result. Counts/generations are checked.

**fs_rename** fields: op, request_id, source_parent_origin_volume_id,
source_parent_inode_id, source_name_hex, destination_parent_origin_volume_id,
destination_parent_inode_id, destination_name_hex, changed_seconds/nanoseconds.
Optional expected_source_parent_generation, expected_destination_parent_generation,
expected_child_origin_volume_id plus expected_child_inode_id (both or neither), and
expected_child_generation. The child comes from the authoritative source dentry,
never caller-provided replacement metadata. Expected child OID protects against a
different object reacquiring the same name; parent/child generations protect other
intervening changes. For a same-parent operation, both supplied parent conditions are
conjoined against the SAME prior inode. Contradictory values deterministically conflict;
no condition is dropped, inferred or overwritten. These conditions apply to no-ops too.

Validation order is governance/scope/volume, parents and their guards, source/target
and exact relationship validation, child guards, destination, then actual-change
capacity/ancestry checks. With several invalid preconditions this defines a deterministic
first error; no-op does not ignore an invalid guard or corrupted relationship.

Rename outcomes: absent source is missing-source; absent destination permits mutation;
exact same parent/name is a successful no-op; distinct aliases referencing the same
nondirectory inode are a successful no-op preserving BOTH names. Different-inode
existing destinations conflict, including empty directories. Stored counterpart/child
corruption is a failure, not hidden by a name conflict. Directory duplicate aliases
are corruption, never same-inode no-ops. Root source and foreign operation scopes
refuse explicitly. No-op validates governance/parents/source/child/destination and
conditions, then preserves every filesystem record byte. It requires no generation
capacity and commits controls only. Exhausted valid generations can therefore no-op.

Both commands share persistent request domain **fn + cluster:u64 BE**. Full canonical
command fingerprint includes opcode, all flags/conditions, raw names and operation time.
Identical retries return original result without checking today's now-missing source
or repeating changes. Reuse with different contents, including across link/rename,
returns outcome 6. A timeout/lost leadership is unknown outcome: retry identical ID
AND contents/conditions, not a rewritten request. Reads/diagnostics retain their prior
consistency distinctions and no forwarding/stale mutation is introduced.

| Outcome | Meaning |
| --- | --- |
| 0 | Durable success, original success retry or successful no-op (inspect changed) |
| 2 / 3 / 6 | Typed expected absence / exact prior value / conflicting request identity |
| 65538 / 65539 | Namespace uninitialized / origin volume absent |
| 65540 / 65541 / 65542 | Parent absent / nondirectory / stale parent generation |
| 65543 / 65544 | Inode/parent generation exhausted / destination subdirectory count exhausted |
| 65545 / 65546 / 65547 | Destination exists / link target absent / stale target or child generation |
| 65549 | Cross-origin operation refused |
| 65550 / 65551 | Root target/source protected / directory hard link prohibited |
| 65552 | Target ordinary alias count exhausted |
| 65553 / 65554 | Rename source absent / expected source child OID changed |
| 65555 / 65556 | Source relationship generation exhausted / requested directory cycle |

Business conflicts durably record result/receipt without filesystem changes. Malformed
commands are negative errors before application; stored corruption/I/O/uncertain writes
are failures under existing fail-stop/recovery rules. In particular a missing/invalid
canonical ancestor or inconsistent count underflow is corruption, not a repaired count.

## Relationship, inode and cursor generations

INODE identity is immutable; ordinary relationship lookup is (parent OID, raw name)
with complete child OID/type in its value and reverse alias. A new hard-link edge starts
at established relationship generation 1. Rename carries relationship continuity across
keys by **checked source generation +1**, mirrored exactly in DENTRY and ALIAS. Moving
away and back along that continuity produces 1->2->3, never a reset. MAX refuses actual
rename. A fresh hard link at a vacated name is a NEW relationship with initial 1.

A relationship generation is NOT a globally unique identity or a standalone per-key
incarnation token. Stale-sensitive references must also bind parent generation and/or
child OID plus inode generation. All membership changes advance parent generation and
all link/rename/attribute changes advance affected inode generation, without reuse or
wrap. This prevents a stale guarded request treating a recreated same-name/same-inode
edge as current. No API accepts a standalone relationship generation as sufficient
staleness proof. Omission of optional guards intentionally means operate on current
serialized state. No new relationship UUID, pathname identity, tombstone/high-water
record or allocation namespace is introduced. Future unlink/replacement must preserve
this qualified-reference contract or propose separately reviewed incarnation metadata.

Actual hard link increments target ordinary aliases and inode generation once, sets
its ctime, preserves atime/mtime/content/size/type-specific target/device fields. It
increments destination parent inode generation once and sets parent mtime/ctime,
preserving atime/incoming aliases/immediate subdirectories/unrelated attrs.

Actual rename removes source DENTRY/ALIAS, inserts destination pair, increments child
generation/ctime and leaves child aliases, atime/mtime/type/content/size/payload unchanged.
Each distinct affected parent generation increments once with mtime/ctime changes,
atime/incoming aliases preserved. Same-parent rename touches that parent once, without
subdirectory count change. Cross-parent nondirectory move changes neither subdirectory
count. Cross-parent directory move decrements source parent's count, increments destination's,
and changes moved directory canonical parent, preserving its own subdirectory count.
No descendant record changes. Every arithmetic operation is checked; no wrap, saturation,
reuse or repair. These internal counts do not finalize POSIX directory nlink.

Actual link invalidates destination cursor; rename invalidates affected parent cursor(s).
Moving/renaming a directory also conservatively invalidates its own cursors because its
inode generation changes, even without child-membership changes. Unrelated directories
retain cursors. No-ops/failures preserve generations and retries do not repeat updates.
Filesystem bytes stay unchanged on no-op, but request/results/receipts/applied position
still advance in the existing transaction-control history.

## Portable commands and one common result

HGRC envelope/version and old bytes are unchanged. Integers below are explicitly BE;
payload schema u16=1/reserved u16=0, request_length u16 and R bytes begin each command.
No native structure/padding serialization.

**61 FS_LINK**, after common six-byte-plus-R prefix:
cluster u64, target OID16, destination parent OID16, name_length u16/N bytes,
conditions u8, expected_target u64, expected_parent u64, changed seconds i64/nanos u32.
Bit0=target generation, bit1=parent generation; unknown bits reject. Payload 77+R+N,
max canonical command **476**, aligned **480** bytes.

**62 FS_RENAME**, after the same prefix:
cluster u64, source parent OID16, source_name_length u16/S bytes, destination parent
OID16, destination_name_length u16/N bytes, conditions u8, expected source parent u64,
expected destination parent u64, expected child OID16, expected child generation u64,
changed seconds i64/nanos u32. Bits0/1/2/3 respectively select these four expectations.
Absent identity is all-zero, absent generations zero; selected identity is valid and
selected generations positive. Unknown bits/reserved/schema/lengths refuse. Payload
103+R+S+N; max canonical **757**, aligned **760** bytes. The existing 16 KiB codec cap
and 4096-byte ordinary JSON request limit remain; no large-frame extension is needed
or admitted for these operations. Both 255-byte names fit hex JSON with all conditions.

One new **HGNS v1, 64 bytes**, because prior HGOR/HGAT cannot express both parent
results and a destination relationship/no-op together: magic HGNS, schema u16=1/reserved
u16=0, child OID16, child inode generation u64, source parent generation u64 (0 for
hard link), destination parent generation u64, destination relationship generation u64,
changed u8 (0/1), seven zero reserved bytes. Actual changes have resulting inode/parent
generations >=2; hard link has source=0, relationship=1, changed=true. Rename no-ops
return current generations and destination relationship generation (which may differ
from source alias's generation). JSON adds existing status/outcome/index/original_index/
replayed. Failure fields are zero placeholders, never identities; inspect outcome.
All previous 41 command vectors, including 58/59/60, are compared to accepted source.

## Atomic plan and exact staging

`hive_guard_fs_namespace.c` owns pure command validation, shared keyed relationship
checks, deterministic business outcomes, count/gen/timestamp construction, iterative
ancestry and result encoding. The existing transaction engine's sole new internal
writer accepts a COMPLETE command, `hg_meta_txn_fs_namespace`. It obtains its own fixed
plan by invoking the planner; callers cannot provide edits. Preparation is read-only
apart from setting a transaction's business result. Every expected before record and
absence is rechecked canonically inside the same existing mutex before any edit stages.

Only then stage the full plan: link two new relationships + target + parent; rename two
exact source removals + two destination inserts + child + one/two parents. No public
standalone relationship deletion, generic HGFS/NUL overwrite/deletion or unlink RPC.
Generic key guards and all legacy write fences remain. A no-op has zero planned data
edits. The progress seam is a normal no-op observability function; separately linked
unit wrappers force aborts after each staged edit, without a daemon fault flag or
alternate transaction/consensus implementation.

One synchronous WAL-enabled RocksDB WriteBatch contains all data changes, original
request/result, receipt and actual Raft term/index. Conflict discards all provisional
writes, including removed source; failure marks uncertain/fail-stops without successful
acknowledgment. Real libraft apply completion releases success only after commitment
and durable application. Committed commands survive interrupted application; no missing
relationship/count/identity is fabricated on recovery. No new raw SQL/KV write owner.

## Ancestry and performance bounds

Cross-parent directory move checks canonical source against source edge, then follows
only destination canonical parent identities. Each ancestor must exist, be a directory,
have the same origin and terminate at the volume's actual existing root with valid
self-parent. Presence of the moved directory causes cycle refusal AFTER validating the
path; an observed malformed/cyclic path is corruption, not just a user cycle. Symlinks,
junctions, descendants and directory contents are never resolved/enumerated.

Iterative **Brent cycle detection** uses one keyed get per advance and constant memory,
not recursion, a visited set or repeated ancestor walks. At most **4*131072=524288**
advances; this derives from existing accepted graph-record bounds, not a new small depth
limit. A valid certified graph has fewer ancestor directories than that bound; corrupt
cycles terminate or hit corruption bound. All accepted 40000-depth graphs remain valid.
No new persistent namespace restriction or global checkpoint limit is introduced.
Startup/recovery graph certification plus invariant-preserving serialized mutations
remain the foundation; this is not a whole-namespace check per operation.

Relevant successful point reads: link <=11 + existing 2 begin controls/request reads;
actual rename same-parent <=15+2, cross-parent nondirectory <=17+2. Cross-parent directory
adds D ancestry advances (including root); no subtree-size term. No-op omits the exact
staging pass, but validates applicable existing relationships. All paths have bounded
keyed checks except the explicit linear ancestry walk. Deep fixture measured 40020
gets for 40000-directory depth; CPU timings are evidence, not storage-latency promises.

Data edits: link 4 puts; same-parent rename 4 puts/2 deletes; cross-parent 5 puts/2 deletes,
plus three existing controls for new requests. Worst staged key/value bytes (max symlink
and max names): link **5599**, same-parent rename **6173**, cross-parent **6328**. Deletions
count key only. Existing 1024 writes/4 MiB staging/1 MiB values/4096-byte results remain;
HGNS is 64 bytes. Complete decoded plan is **59704 bytes** on this platform, fixed seven
before/after rows, heap-owned and freed per application. Temporary decoded inode=4248,
RaftCmd=6080 and read result=7280 from S1-4B remain a future client-cache/concurrency
memory-optimization concern; no such optimization is attempted. Per-depth memory is
constant; existing RocksDB/libraft caches/JSON overhead are outside these sizeof totals.

Worst ancestry can block the serialized FSM/event loop for up to 524288 point reads
plus fixed checks, especially on cold/slow storage. There is no hard latency guarantee;
leader elections/client timeouts can occur. Existing unknown-outcome ownership and
idempotent recovery apply, never a synthetic success. Deeper/more concurrent production
work needs measured scheduling/latency design without weakening atomicity/consensus.

## Recovery, compatibility and tests

HGFS/HGFR/schema/identity/control/counter/result-history formats are unchanged; graph
validator algorithm remains unchanged and supports multiple ordinary nondirectory aliases.
Full graph/counter/alias/count/parent/cycle/root validation still guards startup, export,
install and completed recovery. Atomic install/prefix checks/retained receipts/counter
monotonicity and node-local ed/ea exclusion remain. No orphan/retained-unlink acceptance.

Current **HGRP v9** excludes v1..v8 unable to apply 61/62. Export is **HGRS v6**, unchanged
layout/checksum/caps, preserving the established compacted-history capability policy.
Current decoder retains supported v1/no-HGFS, original-type v2/v3/v4 and v5; pre-v5 new
special types still refuse. Old S1-4B can decode resulting records but must not silently
serve unsupported mutation history once log entries compact. Actual accepted S1-4B
executable refuses new retained commands (including rename-only history), v6 checkpoints
and current live peers. Existing stores upgrade without initialize/prepare, identity
replacement, history deletion or migration. Coordinated all-member stop/upgrade/restart
keeps manifest/bindings/stores; source-only rollback is unsupported after new history.

```sh
make -C hive/guard test-fs-namespace
SANITIZE=1 bash hive/guard/tests/run_fs_namespace_tests.sh
```

See [S1_6A_RESULTS.md](S1_6A_RESULTS.md) for actual executed evidence. Native units use
real RocksDB and explicit test positions; isolated max-count/root/corrupt-ancestry/deep
fixtures are not authoritatively created objects. The 40000-depth fixture validates
operational bounds without claiming 40000 real create RPCs. Process cases use actual
committed namespace operations, real libraft and independent databases. Test-only
partial-staging wrappers are never linked into normal guard.

Remaining S1-7A work: retained/open/version/snapshot lifetime, logical unlink/rmdir and
replacement contracts before any destination deletion; final reclamation/counter reuse
remain forbidden. No replacement/exchange, general unlink, cross-volume mutation,
directory hard links, junction/views/export/path following, nonempty content/CAS,
runtime special objects, volume-policy/ACL/security/client/SQL migration or production.
