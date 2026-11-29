# S1-4A results: atomic empty-file and directory creation

Accepted base: `c6bd8af12afc76a728d8a3bd51e5af3998d42ef5`. Worktree
`/home/ktrotman/Documents/source/hiveFS-stage1`, local stage1-development, no upstream.
The single local commit hash is in the completion response/git log; it cannot be
embedded in its own commit. Stop after S1-4A; S1-4B/S1-6A are not authorized.

## Actual implementation and contract

Private administrative **fs_create** supports empty regular files and ordinary
directories only. [FILESYSTEM_CREATION.md](FILESYSTEM_CREATION.md) specifies all fields,
bytes, outcomes, access costs, limits, compatibility and trust boundaries. It uses the
existing uid-owned mode-0600 Unix socket, development/cluster-test runtime and actual
libraft proposal/FSM/RocksDB transaction path. Production remains disabled.

Parent is a complete immutable composite. New child origin equals parent origin;
unattached logical volume roots support creation directly, without path, anchor,
placement or physical attachment lookup to determine identity. Namespace governance
is separately validated through the existing anchor. Exactly one existing typed
inode reservation is staged with all namespace changes; ordinary IDs begin at 12,
respect gaps/high-water and never reuse/wrap. Reserved root 11 is never ordinary
allocation; existing root/volume allocation semantics and all identity schemas remain.

New regular: gen 1, one ordinary incoming alias, size 0, EMPTY, no canonical parent or
filename. New directory: gen 1, one incoming alias, zero immediate subdirectories,
size 0, NONE, supplied complete canonical parent. DENTRY and reverse ALIAS agree on
independent parent/child composites, raw name, type and initial relationship gen 1.
No dots, directory hard links, foreign relationship or redundant global index exists.

Raw names are 1..255 bytes, no NUL/slash/dot/dot-dot or normalization. Modes 0..07777
(permission/special bits only), defaults 0644/0755; UID/GID u32 default 0/0. Creation
i64 seconds/u32 nanoseconds are supplied before replication and initialize all child
timestamps. No clocks/randomness are generated during replay. No inferred umask,
setgid inheritance, ACL, ownership inheritance or principal authorization is added.

Optional expected parent generation has an explicit presence flag: absent 0/value 0,
present 1/nonzero value. FSM checks governance, origin volume, parent existence/type,
expected generation, checked generation/count capacity and exact name absence against
serialized replicated prior state. Distinct same-name requests have one winner;
existing-name conflicts never overwrite/return an unrelated inode. No caller chooses
the new child identity, foreign origin, overwrite or recursive behavior.

Parent generation increments once per success; immediate subdirectory count increments
only for directory creation. Parent mtime/ctime use replicated operation time; atime,
incoming alias count, identity, canonical parent, mode/ownership and unrelated attrs
are preserved. Arithmetic never wraps. Failures and retries do not repeat updates.
Successful membership changes make existing directory cursors ESTALE; failed creates
and retries preserve them. No POSIX directory nlink or quota presentation is finalized.

## Command, transaction and recovery boundaries

New unique opcode **58 FS_CREATE_OBJECT**, unchanged HGRC v1 envelope, explicit BE
payload schema 1/reserved 0: request length+bytes, cluster, complete parent, type,
expected-generation flag/value, name length+raw bytes, mode/uid/gid, seconds/nanoseconds.
Exact payload 66+R+N, maximum canonical command 465 bytes. Existing transport alignment
and canonical fingerprint rules remain. Successful **HGOR v1**, 32 bytes, carries
complete child identity plus original resulting parent generation. All 39 opcode
vectors, native/packed layouts, truncation and legacy preservation checks execute.

Request domain is `fo + cluster:u64 BE`, shared by both types. Original canonical
request returns its original result without extra allocation/parent mutation;
differing contents produce outcome 6. Business conflicts include uninitialized 65538,
missing origin 65539, missing parent 65540, nondirectory 65541, stale generation 65542,
generation exhausted 65543, subdirectory count exhausted 65544 and existing name 65545.
Existing counter conflicts 4/5 and typed absence/value conflicts 2/3 remain distinct.
They persist deterministic controls/results while discarding provisional data.

`hg_fs_create_stage` shares governance checks and allocation infrastructure.
`hg_meta_txn_fs_create_child` validates complete expected parent/child, checks exact
persisted parent bytes, stages absent inode/dentry/alias, and makes only the prescribed
parent update. Typed internal reads cover approved families; the root creator stays
restricted. Generic HGFS/NUL reads/writes/deletes remain forbidden. No generic typed
overwrite, extra raw write owner, SQL path, database or locking engine is introduced.

Five data writes (counter, child, dentry, alias, parent) plus request/result, receipt
and actual Raft term/index commit in one existing synchronous WAL-enabled WriteBatch.
No separate reservation is durable. Storage/codec/corruption errors remain failures;
uncertain writes fail-stop and keep committed commands for verified replay. Actual
libraft completion releases success only after durable application. Timeout/lost
leadership is unknown outcome, resolved by identical retry. No recovery repair,
fabricated object, counter reconstruction or automatic migration is introduced.

Successful staging makes at most 11 relevant keyed gets, plus the existing begin's
applied-control/request gets. No iterator or graph scan. Five staged key/value pairs
are <=1583 bytes; existing bounded controls add three puts. Existing engine limits
(1024 writes, 4 MiB staged bytes, 1 MiB value, 4096-byte result) are unchanged. Work/
application memory is bounded O(name+request length), plus RocksDB LSM costs, independent
of directory/namespace size. Full graph validation remains at existing startup,
checkpoint and completed recovery boundaries. See the operation doc for exact accounting.

Accepted authoritative reads immediately retrieve created objects by global composite,
parent/name, volume/root and basic ordered page. Existing read implementations are
byte-identical: leader/barrier consistency, one view, eight-entry pages and extended
refusal are unchanged. Actual concurrent supported reads/creates are exercised.

## Compatibility decision

Current peers **HGRP v7** reject v1..v6: older peers cannot apply opcode 58. Current
checkpoint export **HGRS v4** preserves the established S1-3A capability policy after
compaction removes unknown commands. Record bytes alone do not establish safe older
mutation/read capabilities or mixed membership. Current decoder retains v1/no-HGFS
and valid v2/v3/v4 graphs; snapshot layout/checksum/caps are unchanged.

Actual accepted S1-5A executable refuses retained opcode-58 history and compacted v4;
its live peer is isolated, then recovers/catches up after same-store executable upgrade.
Actual old S1-5A bootstrap state upgrades without initialization. Existing actual
accepted Stage 0/S1-2B upgrade/refusal tests also pass. Coordinated all-member upgrade
preserves stores/bindings/identities/manifest/history and omits initialize/prepare.
Rollback requires reviewed complete pre-upgrade backups. No history is discarded to
force compatibility. HGFS/HGFR, HGCT/HGTR/HGAP, old opcodes, volume/root wire identity,
CAS/placement/EC, Hi-Command and VFS formats are unchanged.

## Modified files and responsibilities

| Files under hive/guard | Actual change |
| --- | --- |
| hive_guard_fs_create.c / .h | New common deterministic ordinary command validation, staging orchestration, conflict constants and HGOR helpers |
| hive_guard_txn.c / hive_guard_fs_txn_internal.h | Existing engine's approved-family typed reads, shared private absence helper and specialized child/parent staging; generic guard unchanged |
| hive_guard_fs_volume.c / .h | Export existing initialized-governance check; volume/root semantics unchanged |
| hive_guard_metadata.c / hive_guard_mutations.def | fo idempotency scope and explicit opcode-58 enabled classification/routing |
| hive_guard_raft.h / hive_guard_raft_opcodes.def / hive_guard_raft_codec.c | Decoded RaftFsCreateTxn, unique opcode and explicit portable payload validation |
| hive_guard_control.c | Narrow fs_create fields/defaults/results; share existing volume attribute parser without changing its semantics |
| hive_guard_raft_transport.c / hive_guard_snapshot_store.c | HGRP v7/HGRS v4 capability gate; older supported snapshot decoding retained |
| tests/test_fs_create.c / tests/test_fs_create.py | New real RocksDB transaction/bounds/golden tests and nine real-process creation tests |
| tests/fs_create_inspect.c / tests/run_fs_create_unit_tests.sh / tests/run_fs_create_tests.sh / Makefile | Standalone stopped-store observer, isolated normal/sanitizer runners and test-fs-create target |
| tests/raft_command_samples.h / test_raft_codec.c / test_raft_dispatch.c / run_raft_codec_tests.sh | All 39 opcode/layout/dispatch vectors, unchanged old command bytes |
| tests/run_fs_graph_tests.sh / run_fs_volume_tests.sh / run_fs_volume_unit_tests.sh / run_snapshot_store_tests.sh | Explicit link lists include common create staging dependency |
| tests/test_fs_checkpoint.c / test_fs_recovery.py / test_metadata_routing.py / test_raft_snapshots.py | Current checkpoint/peer versions and v6 refusal while preserving old-format tests |
| tests/test_mutation_audit.py / test_mutation_fences.c / MUTATION_INVENTORY.md | Explicit new operation accounting, same SQL/KV sink owners and legacy fences |
| FILESYSTEM_CREATION.md / S1_4A_RESULTS.md | Exact implementation/byte/trust/upgrade contract and this report |
| FILESYSTEM_BOOTSTRAP.md / FILESYSTEM_CODEC_FORMAT.md / FILESYSTEM_GRAPH_VALIDATION.md / FILESYSTEM_NAMESPACE_CONTRACTS.md / FILESYSTEM_RECORD_MODEL.md / FILESYSTEM_READS.md | Current enabled subset, unchanged schemas/read contracts and superseded historical notices |
| ALLOCATION.md / CHECKPOINTS.md / CLUSTER_TEST.md / METADATA_TRANSACTIONS.md / REAL_RAFT.md | Allocation composition, staging/recovery ownership and current compatibility |
| STAGE1_PLAN.md / PRODUCTION_READINESS.md / tests/README.md | Stop boundary, required pagination/read scalability backlog and reproducible coverage |

Accepted codec/graph, KV/allocation, typed read/control, consensus and legacy Raft
implementations remain byte-identical. Only explicitly listed guard scope changes;
no original client/tools/Hi-Command working changes are incorporated.

## Executed verification

| Verification | Actual final result |
| --- | --- |
| Fresh normal guard builds, including forced header rebuild | Passed without warnings |
| New creation real RocksDB unit + process tests, normal | Unit passed; 9/9 process cases, 23.804 s, zero skips |
| Same, strict ASan/UBSan | Unit passed; 9/9 process cases, 24.670 s, zero skips/runtime diagnostics |
| Normal + strict ASan/UBSan filesystem codec | Passed native/packed golden, bounds, truncation/mutation and classifier checks |
| Normal + strict ASan/UBSan graph/checkpoint | Passed real RocksDB atomic/refusal/reopen/error, 120005-record/40000-directory scale and large Stage 0 history regression |
| Normal / strict ASan/UBSan filesystem recovery | 5/5 each; 13.152 / 15.249 s; zero failures/skips |
| Normal / strict ASan/UBSan volume/bootstrap | Units passed, 12/12 each; 28.574 / 33.720 s; zero failures/skips |
| Normal / strict ASan/UBSan typed reads | Units passed, 9/9 each; 21.112 / 25.023 s; zero failures/skips |
| Complete normal Stage 0 acceptance | 11/11 suites, 83/83 Python cases plus C/static checks, zero failures/skips; 210.203 s |
| Complete ASan/UBSan Stage 0 acceptance | 11/11 suites, 83/83 Python cases plus C/static checks, zero failures/skips/runtime diagnostics; 263.907 s |
| Mutation audit, whitespace, scope/protected-reference checks | Passed; all 39 opcodes classified and raw SQL/KV write owners unchanged |

Nine process tests create actual governance/additional volumes and ordinary objects,
including nested directories and unattached roots, through real libraft/RocksDB. They
verify complete identities, empty state, attrs/defaults/max UID/GID and signed time,
parent preservation/counts/times, same number/different origins, no physical allocation,
raw/max names and multipage order, stale/valid cursors after successful/failed creates,
conflicts/retries, legitimate allocation gaps, UINT64_MAX allocation/exhaustion, 12
same-name contenders with one winner, 20 concurrent distinct creates with concurrent
authoritative reads, follower refusal, majority/minority partition safety and retries.

Recovery tests kill processes at eight boundaries (before proposal, before log write,
after log write before commit, after commit before apply, before RocksDB, after RocksDB,
before response, after response), inject real RocksDB failures before/after persistence,
recover original committed results and validate no orphaned relationships. Four real
members (three voters plus learner, quorum two voters) exercise committed-unapplied
leader death, ordinary graph checkpoint/compaction, lagging voter/learner transfer,
restart and independent physical fragments/counters. Full-history replay restores an
explicit earlier private test DB to prove reconstruction from retained commands.
Actual older executables prove compatibility; no consensus mock is used.

Units deliberately use explicit test positions, not live consensus. Structurally valid
maximum-generation/count fixtures and an orphan-alias fixture force otherwise
unreachable guards and a conflict after provisional counter/inode/dentry staging.
They are restored/removed before graph verification. A generation MAX-1 create reaches
MAX once, retries safely and refuses another change without wrap. These fixtures do
not substitute for authoritative creation. A separately linked allocation-only bridge
uses the unchanged real reservation path for gaps/exhaustion; the plain guard verifies
normal unsupported endpoints. The observer opens only stopped isolated test stores.

Initial harness failures were corrected: two strict compiler misleading-indentation
warnings in new test code; and an allocation-fixture fence expectation accidentally
using the test bridge rather than the plain guard. No product validation was weakened.
Earlier logs remain in evidence; only the final completed runs support passing claims.
One large documentation command's automatic permission review timed out; the smaller
scoped retry completed. No permission issue or verification gate remains unresolved.

Installed libraft 0.22.1, libuv 1.48.0 and RocksDB 8.9.1 are real prebuilt libraries;
sanitizers instrument repository code. Full sanitizer EC builds retain existing shared
logger/FORTIFY null-format compiler warnings. There are no runtime sanitizer findings.
Tests qualify process-crash/injected uncertain outcomes, not arbitrary power cuts/media
failure, hostile-peer hardening, native ISA-L, production security or unbounded scale.
No test was skipped in final runs. Repeated focused runs are not added to case counts.

Evidence: `/tmp/hivefs-s1-4a-1zhcvuq9/`, including fs_create-boundaries-normal/asan.log,
focused normal/sanitizer logs, stage0-normal/ and stage0-asan/ reports, earlier harness
failures, exact older source/binary digests, mutation audit and preservation snapshots.
A checksummed durable copy is retained outside Git under
`hiveFS-development-archive/stage1/s1-4a-<commit>-<UTC>/`. Generated binaries, databases
and old source archives are excluded from that copy and Git.

## Remaining decisions and stop boundary

S1-4B must settle symlink/special types/targets/attributes and permission semantics.
S1-6A must separately approve atomic rename/link/count/generation/cycle/overwrite and
root-protection cases. No content publication, CAS/physical allocation, symlink/special
file, general attrs, rename/link/unlink/rmdir, foreign origin/junction/export/view/path,
quota/capacity/ownership/lifecycle, filesystem snapshot/GC, SQL adoption, client or
production operation is enabled. Read pagination/barrier scalability, checkpoint
32 MiB/131072-record caps, synchronous export and indefinite history retention remain
backlog; no cap or consistency validation was relaxed.

All original 22 status entries (16 existing-file hashes and six absent paths) and
protected main/history/tags/remotes remain unchanged. Only the authorized local branch
advances; no upstream/publication. Production stays disabled. **Stop after S1-4A for
review; do not begin S1-4B or S1-6A.**
