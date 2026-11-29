# S1-4B results: additional object metadata and atomic attributes

Accepted base: `0186fc3d62c3a2a73d47d1f957a7132b36b845f3`. Worktree
`/home/ktrotman/Documents/source/hiveFS-stage1`, local stage1-development, no upstream.
The single local commit hash is reported in the completion response/git log; a commit
cannot contain its own hash. Stop after S1-4B; S1-6A is not authorized.

## Implemented scope and record contracts

[FILESYSTEM_SPECIAL_OBJECTS.md](FILESYSTEM_SPECIAL_OBJECTS.md) and
[FILESYSTEM_ATTRIBUTES.md](FILESYSTEM_ATTRIBUTES.md) specify exact bytes, validation,
transport, outcomes, policies, access patterns and deferred responsibilities. New private
administrative operations are fs_create_special, fs_readlink and fs_setattr. They use
the same actual libraft/RocksDB pipeline and uid-owned Unix control service. Production
and general external filesystem access remain disabled.

Supported new metadata types: symbolic link 3, FIFO 4, character 5, block 6. Existing
empty regular 1 and directory 2 remain supported. All use the unchanged immutable
(origin_volume_id:u64,inode_id:u64), independent of CAS and local VFS IDs. Root 11 stays
a directory. No symlink identity, registry, hard-link type or junction shortcut exists.
Creation is restricted to parent origin and works in governance/unattached volumes.
No runtime pipe/device/socket access, host mapping, path following or nonempty file
content is implemented.

HGFS keys and accepted HGFR v1 regular/directory bytes remain unchanged. Common inode
fields end at absolute byte 116. Symlink adds BE u16 target length plus 1..4095 raw
non-NUL pathname bytes, content INLINE_TARGET=2, size=length; full record 118+L, max
4213. Absolute/relative/dangling/self/cyclic/non-UTF-8 targets are accepted without
resolution or normalization. They are not graph ancestry/CAS/manifest edges. FIFO is
NONE/size-zero with no suffix, 116 bytes. Devices are NONE/size-zero plus BE u32 major/
minor at 116/120, 124 bytes; both components allow 0..UINT32_MAX, never native dev_t.
Nondirectories have no canonical parent/subdirectories. Inactive payloads and malformed
size/type/content/length/reserved combinations refuse. Target replacement is forbidden.

New objects start generation 1/incoming ordinary alias count 1, with matching dentry/
alias generation 1 and complete independent composites. Child timestamps use the encoded
creation time. Shared creation increments parent generation and mtime/ctime, preserves
atime/incoming aliases/other attrs and does not increment subdirectories for these types.
Same typed reservation/high-water/nonreuse and business-conflict rollback guarantees
apply. No CAS or fragment allocation is introduced.

Symlink mode is fixed 0777. Other types accept stored permission/special bits 0..07777;
new special defaults are 0644, UID/GID 0/0. These are administrative attributes, not
external principal authorization. Device metadata never grants local host access.
Future clients need native representability checks, mount/node restrictions and access
policy. No inferred umask, inherited setgid, ACL/security labels or credential mapping.

## Mutation, result and transport encodings

Accepted **58 FS_CREATE_OBJECT** bytes/type restrictions/replay are unchanged. Actual
accepted S1-4A source-generated vectors for all 39 previous opcodes compare byte-for-byte
to current output. New **59 FS_CREATE_SPECIAL** reuses explicit BE schema-1 common create
payload, types 3..6 only, then type suffix (symlink u16+bytes; FIFO none; devices u32/u32).
Maximum canonical command 4562 bytes, libraft-aligned 4568. It shares fo+cluster request
domain and existing HGOR v1 32-byte result with ordinary creation. Cross-opcode identity
reuse conflicts. One common creation transaction path is used, without duplication.

New **60 FS_SETATTR** uses schema u16=1/reserved u16=0/request length+bytes, cluster u64,
OID16, mask u32, expected-present u8/expected u64, mode/uid/gid u32, atime/mtime/operation
time (each BE i64 seconds/u32 nanos). Payload 91+R; max command 235/aligned 240 bytes.
Unselected replacements must encode zero. Idempotency scope fa+cluster is separate from
creation. Success HGAT v1 is 40 bytes: magic/schema/reserved, OID16, generation u64,
changed u8, seven zero reserved bytes. Changed=true requires generation >=2. No native
structures or noncanonical reserved fields enter encoding. Existing HGRC envelope,
old layouts, controls/allocation/bindings and identity formats remain unchanged.

Existing unmarked BE u32-length JSON frames remain 1..4096 with <=4095-byte responses.
An explicit bit31 marker admits low31 lengths 1..12288 for **only special create and
readlink**; fixed buffers are 12288 input/12289 output, response is ordinary BE u32 length
and <=12288 JSON bytes. This solves full hex target capacity without widening ordinary
ops or building a client protocol. Worst max-target/max-OID readlink is 8365 bytes.
Tests exercise maximum target with 255 raw name bytes, 128 request bytes, max UID/GID
and signed-time boundaries. Old-frame oversize closes; short-frame long readlink returns
E2BIG; marked overflow closes and marked unrelated operations refuse. Parser depth/node
bounds remain 16/4096, global ceiling 64 KiB, with tighter 12288 input here. Unknown
fields/invalid combinations refuse; there is no truncation or unbounded frame allocation.

Object/child reads return new types and target length/device components, not target
bytes. READ_LINK reuses the existing leader/barrier and one consistent RocksDB view,
with one direct inode get, returning exact raw bytes as hex. Invalid identity (-22),
absence (-2), nonsymlink (-67), unsupported (-95), response limit (-7), corruption and
storage/consensus failure remain distinct. I/O/corruption fail-stop before success.
Basic enumeration retains eight entries and one parent get/prefix scan, no per-entry
inode/target lookup, and no resolution or physical dependency.

## Attribute policy, atomicity and generations

Mask 1=mode, 2=UID, 4=GID, 8=atime, 16=mtime. Empty/unknown masks, absent selected values,
present unselected values (even zero), invalid times/modes and immutable replacements
reject. Zero selected values are valid. Optional expected generation uses explicit
presence/nonzero semantics. Operation time is replicated, never generated in replay.
No caller ctime replacement is permitted.

For nonsymlinks mode supports 07777 bits; symlink mode selection accepts 0777 only,
otherwise durable conflict 65548. Actual UID/GID changes clear setuid/setgid (06000)
after selected mode replacement, even when mode is also selected; sticky is preserved.
This is an explicit conservative metadata policy, not emulated Linux authorization.
No origin, administrative volume/billing ownership or device access changes are implied.

If effective selected values are unchanged, return changed=false/original generation,
preserve ctime/all inode bytes, and commit only controls. Operation time alone does not
force mutation; no-op is valid at generation MAX. Expected-generation conflict is checked
first. Actual changes increment generation once (MAX refuses) and set ctime from encoded
operation time; unselected atime/mtime stay. Retries return original result without
repeated updates. Directory attrs invalidate its own cursors conservatively; child attrs
leave parent generation/namespace/cursor untouched. Roots permit ordinary attrs while
keeping reserved OID/type/self-parent and volume relationships.

New outcomes: 65546 missing target, 65547 stale target generation, 65548 forbidden
symlink mode; existing 65538 uninitialized, 65539 origin absent, 65543 generation
exhausted and 3/6 expected-value/request-reuse remain. Business conflicts persist
results/receipts but discard provisional data. Negative storage/corruption/codec errors
are failures. Timeout/leadership loss is unknown outcome, resolved with identical retry.

`create_stage` keeps shared governance/parent/name/generation/allocation/relationship/
result responsibilities together. `hg_meta_txn_fs_setattr` compares exact expected inode
bytes and constructs only permitted fields, preserving immutable/type payload bytes.
Generic HGFS/NUL access/overwrite remains blocked. No new database, lock, consensus,
raw RocksDB/SQL write owner, separate commit or authoritative bypass is added.

One existing synchronous WAL-enabled WriteBatch commits creation counter+child+dentry+
alias+parent and controls, or attrs inode+controls. Success follows real quorum commitment
and durable local FSM application; fail-stop retains committed commands for verified
recovery. No recovery fabrication, repair, counter reset or migration exists. All earlier
idempotency, receipts, actual term/index/gaps, prefix/counter monotonicity, node-local
physical exclusion and checkpoint/recovery guarantees remain.

## Compatibility and resource review

Current peer **HGRP v8** refuses v1..v7 unable to apply 59/60. Current export **HGRS v5**
retains unchanged layout/checksum/caps; v1/no-HGFS and original-type v2/v3/v4 remain readable.
Resealed pre-v5 checkpoints containing new types refuse. V5 preserves the established
compacted-history capability protection when unknown mutation commands disappear from
retained logs, including attribute-only history whose records remain old-type readable.
Record compatibility alone does not authorize mixed peers or older writer semantics.

Actual accepted S1-4A source was archived/built and tested: new records fail graph checks;
with a compatible earlier private DB its loader rejects new retained commands; with v5
and a compatible earlier DB it rejects checkpoint recovery. Current binary then performs
full-history replay or checkpoint restore and recovers exact targets/attrs/results.
Attribute-only history independently proves opcode-60/v5 refusal. Live old peer is
isolated; replacing its executable recovers/catches up with same stores. Existing actual
Stage 0/S1-2B/S1-5A upgrade regressions pass. All-current upgrades preserve identities,
manifest, bindings, stores and history, omitting initialize/prepare. Rollback requires
reviewed complete backups; no history deletion or automatic adoption/migration is allowed.

Creation uses <=11 relevant point gets (+2 existing begin control/request reads), five
data writes + three controls, maximum 5664 staged key/value bytes. Attrs use <=6 relevant
gets (+2 begin), one data write + three controls, max staged inode 4236; no-op/conflict
zero data writes. Readlink one get; existing page bounds/access unchanged. No directory/
whole-namespace scan per mutation. Work is bounded O(name+target+request) or O(record size),
plus RocksDB LSM costs. Existing 4 MiB batch/1024 writes/1 MiB values/4096-byte results
remain. Max record is 4213, key 295, dentry 317. Native inode/record/read-result/command
sizes measured 4248/4256/7280/6080 bytes; these are decoded memory, not wire layouts or
library/cache guarantees.

Graph algorithm remains byte-identical: O(N log N), 32-byte nodes (~4 MiB at 131072),
with larger bounded reused decoded temporaries, never one decoded target per production
row. Existing 32 MiB/131072-record checkpoint caps and synchronous export/indefinite
history are unchanged. The scale-test-only fixed-value fixture grows to ~518 MiB at
120005 rows; production validator workspace does not. No capacity/validation relaxation.

## Changed files and responsibilities

| Area | Files / change |
| --- | --- |
| Portable records | hive_guard_fs_codec.c/.h: added type/content discriminators, bounded payload validation/encoding; old bytes unchanged |
| Shared mutations | hive_guard_fs_create.c/.h: shared creation, special validation, attr orchestration/results; hive_guard_txn.c and hive_guard_fs_txn_internal.h: attribute-only exact-expected staging |
| Replicated protocol | hive_guard_raft.h / hive_guard_raft_opcodes.def / hive_guard_raft_codec.c: 59/60, decoded fields, explicit payloads; hive_guard_metadata.c / hive_guard_mutations.def: domains/classification/routing |
| Administrative boundary | hive_guard_control.c / hive_guard_control_internal.h / hive_guard_development.c: typed parsing/results and marked bounded existing-socket extension |
| Reads | hive_guard_fs_read.c/.h / hive_guard_fs_read_control.c: READ_LINK, recognized type hints and type metadata; consistent-view/barrier mechanism unchanged |
| Compatibility | hive_guard_raft_transport.c / hive_guard_snapshot_store.c: v8/v5 and supported-old-artifact checks |
| New verification | tests/test_fs_special.c / test_fs_special.py / run_fs_special_unit_tests.sh / run_fs_special_tests.sh / Makefile: independent goldens, real RocksDB and eleven real-process cases |
| Existing verification | tests/raft_command_samples.h, codec/dispatch/fence/audit, graph checkpoint and peer-version expectations: all 41 opcodes, same raw sink owners and old bytes |
| Documentation | New special-object/attribute/result documents and applicable codec, graph, namespace, creation, read, transaction, allocation, checkpoint, compatibility, roadmap, tests and readiness docs |

The exact file list is below. Consensus, KV, allocation, volume creation, graph and legacy
Raft implementations remain byte-identical. No client/kernel/Hi-Command/CAS/placement/EC/
SQL or legacy native persistent format is modified.

## Executed verification

| Suite / check | Actual final result |
| --- | --- |
| Fresh normal guard builds, forced headers in acceptance | Passed, no new warnings |
| New real RocksDB/native + pure packed codecs, normal | Passed; 11/11 real-process cases, 37.270 s, zero skips |
| Same strict ASan/UBSan | Passed; 11/11 cases, 35.471 s, zero skips/runtime diagnostics |
| Existing filesystem codec, normal + strict sanitizer | Native/packed goldens, bounds/truncation/mutation and classifier checks passed |
| Graph/checkpoint, normal + strict sanitizer | Real RocksDB validation/atomic install/error/reopen, 120005-record/40000-directory scale and large Stage 0 history checks passed |
| Filesystem recovery normal / sanitizer | 5/5 each, 12.328 / 13.437 s, zero failures/skips |
| Volume/bootstrap normal / sanitizer | Units + 12/12 each, 28.890 / 30.402 s, zero failures/skips |
| Typed reads normal / sanitizer | Units + 9/9 each, 23.348 / 23.961 s, zero failures/skips |
| Ordinary creation normal / sanitizer | Units + 9/9 each, 24.862 / 31.360 s, zero failures/skips |
| Full normal Stage 0 | 11/11 suites, 83/83 Python cases plus C/static checks; zero failures/skips; 203.5 s |
| Full Stage 0 ASan/UBSan | 11/11 suites, 83/83 cases plus C/static checks; zero failures/skips/runtime diagnostics; 268.59 s |
| Accepted command preservation | All 39 actual accepted vectors identical, including opcode 58; only 59/60 added |
| Mutation audit / whitespace / scoped source and protected refs | Passed as recorded outside Git; 41 opcodes classified, same raw SQL/KV owners |

Eleven actual-process cases use genuine libraft/RocksDB, including three voters+learner
(quorum two) and single-node development. Coverage includes all new types, governance/
unattached volumes, complete identities/relationships, raw/absolute/relative/dangling/
self/cyclic targets without following, max target/name/request/UID/time fields, exact
readlink, new type hints/paging, no physical allocation, mode/owner/time mask combinations,
zero values, privilege clearing, no-op/stale/reused-ID/root updates, child-versus-directory
cursor behavior and immutable-field/endpoint refusal.

Both new mutation operations are killed at eight durability boundaries; real RocksDB
errors before/after persistence retain original results. A follower fails after an
actual write; a leader fails before persistence; healthy quorum and verified restart
recover committed commands. Committed-before-apply leader death, partition/no-quorum
acknowledgment safety, 12 same-name contenders/one winner and 12 expected-generation
contenders/one winner execute. Actual graph-bearing compaction/checkpoint transfer to a
lagging voter+learner recovers new types/attrs/max target, preserving each node's physical
fragments/counters. Readlink I/O/corrupt records fail-stop with unchanged metadata digest
and healthy restart. Actual older source/binary tests establish all compatibility gates.

Units use explicit log positions and isolated overflow/orphan-alias/expected-record
fixtures; they do not replace actual operations. They prove partial create staging/counter
rollback, attribute rollback after staging/later conflict, generation MAX/no-op, typed
payload separation, truncated/invalid records/commands/results and resealed-v4 refusal.
New independent BE oracles cover four new record types, both commands and HGAT, in native
and packed codec builds. Ordinary golden vectors remain. No fixture writer, fault switch,
allocation bridge or simulated consensus is linked into the normal special test guard.

Initial harness failures were corrected: test-only signedness warnings; attempting to
pack the whole transaction engine exposed its existing short-enum warning; pure packed
link initially omitted the real attr validator; and an old-binary assertion expected a
later diagnostic although startup correctly refused the new graph first. Tests now prove
graph/log/checkpoint refusals independently. Review also restored the unchanged fuzz seed
after updating opcode-count labels. No product validation was weakened, and only final
completed runs above support passing claims. Earlier logs remain in evidence.

Installed libraft 0.22.1, libuv 1.48.0 and RocksDB 8.9.1 are real/prebuilt; sanitizer
instrumentation covers repository code, not those libraries. Existing sanitizer EC
builds retain logger/FORTIFY null-format compiler warnings; no runtime sanitizer findings.
No final test failed or skipped. Process/injected-error tests do not qualify arbitrary
hardware power loss/media corruption, hostile peers, native ISA-L, production security
or scalability beyond bounds. Repeated runs are not added to case counts.

Evidence: `/tmp/hivefs-s1-4b-4e7kr3um/`, focused normal/asan logs, strengthened
fs_special-bounds-normal/asan logs, complete stage0-normal/asan reports, older executable
digests, accepted/current vectors, mutation audit and preservation snapshots. A checksummed
durable copy is archived outside Git under
`hiveFS-development-archive/stage1/s1-4b-<commit>-<UTC>/`. Binaries, databases and baseline
source trees are excluded from archive/Git.

## Remaining decisions and stop boundary

S1-6A needs separately approved rename/link/overwrite/cycle/count/generation/root protection
and alias rules; this assignment does not authorize it. Target replacement/traversal,
nonempty file writes/truncation/CAS publication, device/FIFO/socket runtime, junctions/
exports/foreign moves/path resolution, ACL/xattrs/security/credentials, advanced volume
policy, SQL/legacy migration, clients/Hi-Command/VFS, filesystem snapshots/GC and production
remain disabled. Client device representability, future permission/inheritance semantics,
read pagination/barrier scale, checkpoint cap/export and history retention remain blockers.

Original 22 status entries (16 existing-file hashes/six absent paths) and main/history/
tags/remotes are unchanged. Only local stage1-development advances, with no upstream or
publication. No CAS/fragment allocation or runtime special-object access was introduced.
Production stays disabled. **Stop after S1-4B for review; do not begin S1-6A.**

## Exact modified-file inventory

- `hive/guard/ALLOCATION.md`
- `hive/guard/CHECKPOINTS.md`
- `hive/guard/CLUSTER_TEST.md`
- `hive/guard/FILESYSTEM_ATTRIBUTES.md`
- `hive/guard/FILESYSTEM_BOOTSTRAP.md`
- `hive/guard/FILESYSTEM_CODEC_FORMAT.md`
- `hive/guard/FILESYSTEM_CREATION.md`
- `hive/guard/FILESYSTEM_GRAPH_VALIDATION.md`
- `hive/guard/FILESYSTEM_NAMESPACE_CONTRACTS.md`
- `hive/guard/FILESYSTEM_READS.md`
- `hive/guard/FILESYSTEM_RECORD_MODEL.md`
- `hive/guard/FILESYSTEM_SPECIAL_OBJECTS.md`
- `hive/guard/METADATA_TRANSACTIONS.md`
- `hive/guard/MUTATION_INVENTORY.md`
- `hive/guard/Makefile`
- `hive/guard/PRODUCTION_READINESS.md`
- `hive/guard/REAL_RAFT.md`
- `hive/guard/S1_4B_RESULTS.md`
- `hive/guard/STAGE1_PLAN.md`
- `hive/guard/hive_guard_control.c`
- `hive/guard/hive_guard_control_internal.h`
- `hive/guard/hive_guard_development.c`
- `hive/guard/hive_guard_fs_codec.c`
- `hive/guard/hive_guard_fs_codec.h`
- `hive/guard/hive_guard_fs_create.c`
- `hive/guard/hive_guard_fs_create.h`
- `hive/guard/hive_guard_fs_read.c`
- `hive/guard/hive_guard_fs_read.h`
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
- `hive/guard/tests/run_fs_special_tests.sh`
- `hive/guard/tests/run_fs_special_unit_tests.sh`
- `hive/guard/tests/run_raft_codec_tests.sh`
- `hive/guard/tests/test_fs_checkpoint.c`
- `hive/guard/tests/test_fs_codec.c`
- `hive/guard/tests/test_fs_recovery.py`
- `hive/guard/tests/test_fs_special.c`
- `hive/guard/tests/test_fs_special.py`
- `hive/guard/tests/test_metadata_routing.py`
- `hive/guard/tests/test_mutation_audit.py`
- `hive/guard/tests/test_mutation_fences.c`
- `hive/guard/tests/test_raft_codec.c`
- `hive/guard/tests/test_raft_dispatch.c`
- `hive/guard/tests/test_raft_snapshots.py`
