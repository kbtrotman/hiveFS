# S1-3A results: atomic logical volume and namespace bootstrap

Accepted base: `c95fd6289564bb9b55d92625f3eadb51d78ffa06`. Worktree
`/home/ktrotman/Documents/source/hiveFS-stage1`, local stage1-development, no upstream.
The single local commit hash is reported in the completion response and git log; it
cannot be embedded in its own commit. Stop after S1-3A; S1-5A/S1-4A are not authorized.

## Implemented creation contract

Only explicit administrative `fs_bootstrap` and `fs_volume_create` are enabled.
[FILESYSTEM_BOOTSTRAP.md](FILESYSTEM_BOOTSTRAP.md) gives exact inputs, bytes, outcomes,
trust boundary and upgrade procedure. No legacy writer or general filesystem API is
activated. Governance is identified solely by the existing namespace anchor.

Bootstrap requires an uninitialized, validated managed namespace. In one existing
sync-WAL transaction it reserves one HGAC cluster volume ID and creates the VOLUME,
reserved self-parent directory INODE `(allocated,11)` and configured-cluster ANCHOR,
with HGVR result and all existing request/receipt/applied-position controls. Existing
consumed ranges are respected; tested governance IDs include 1, 10 and UINT64_MAX.
A different bootstrap request after initialization commits outcome 65537 without
creating/changing governance records. An identical retry returns the original result.

Additional creation requires the existing anchor/governance volume/root. It atomically
reserves/creates only a new logical volume and its independent root, plus result/controls.
It never changes the anchor or creates an ordinary dentry/alias/junction/export/attachment.
Before bootstrap it commits deterministic outcome 65538; retrying that failed request
later still returns its original outcome. No volume name/type, capacity, placement,
physical assignment, quota, administrative ownership or lifecycle schema is introduced.

Roots have directory/NONE/size-zero state, canonical self-parent, zero ordinary incoming
links and immediate subdirectories, metadata generation 1 and explicit mode/UID/GID/
timestamps. Volume/anchor generation is 1. No ordinary inode reservation/counter is
created for root 11. Internal counts are not a POSIX directory nlink commitment.
Creation time must be supplied by the administrator as i64 seconds and nanoseconds
<1000000000; command construction defaults missing mode/UID/GID to 0755/0/0. Root
atime/mtime/ctime all use that encoded input; no replica clock/random identity exists.
UID/GID remain accepted u32 inode attributes, not inferred administrative policy.

## Command, transaction and durability boundaries

New HGRC v1 opcodes are **56 FS_BOOTSTRAP** and **57 FS_CREATE_VOLUME**. Their payload
is explicitly BE, schema u16=1/reserved u16=0/request_length u16/request bytes/cluster
u64/mode,uid,gid u32/creation seconds i64/nanoseconds u32; exactly 38+R bytes. Old
opcodes/layouts are unchanged. Golden, native/packed, boundary/truncation and invalid
schema/reserved/input tests execute. The persistent request domain is `fv + cluster:u64
BE`, common to both operations; the canonical full command is fingerprinted. Reuse
with different contents/opcode is outcome 6. Successful HGVR v1 results are exactly
32 bytes: magic/schema/reserved, allocated u64 volume and complete 16-byte root OID.
All old record/control encodings and allocator policies remain unchanged.

`hive_guard_fs_volume.c/.h` shares command validation, relevant governance checks,
root construction, allocation/staging and result decoding between both operations.
`hg_mutation_begin/stage` route fv requests through the existing engine. Typed
`hg_meta_txn_fs_get/create` live inside the existing transaction implementation,
using its get/stage/absence conflict, mutex, resource accounting and sync batch.
Only volume, reserved-root inode and anchor keys/records are accepted; typed create
requires generation-1 bounded codec-valid records and absence. Generic HGFS/NUL
get/put/delete permissions are unchanged. No arbitrary-key administrative API, extra
database, locking/consensus system or raw write owner is added.

The existing ready startup/restore graph check establishes the valid starting graph;
serialized typed creations preserve it. Operations check only relevant anchor/volume/
root/absence/allocator records, not the whole graph per create. Existing checkpoint/
recovery graph, counter, prefix, receipt and resource checks remain. Business conflicts
skip all staged data/counter changes while persisting deterministic controls/results.
A real staged counter and HGFS volume followed by a root-absence conflict prove rollback before a subsequent
successful reservation. Exhaustion remains outcome 4, policy conflict 5.

Raft supplies the actual entry term/index and commit. One synchronous WAL-enabled
WriteBatch persists all records, allocation, result/idempotency/receipt and applied
position before the apply callback can return success. Storage/decoding/corruption
errors remain failures; uncertain writes fail-stop and retain committed commands for
verified replay. Timeout/leadership loss is unknown outcome; retry the same canonical
request. No startup, mount, restore or volume-create fallback bootstraps/repairs a
namespace, resets counters or reinitializes missing history.

## Old-binary safeguards and supported upgrades

Current peers require **HGRP v6**, explicitly rejecting v1..v5. Current exported
checkpoints are **HGRS v3**, with unchanged layout/checksum/caps. Decoder reads valid
old v1/no-HGFS and v2 graphs. HGFS/HGFR, counter/control/settings, native membership,
manifest, local binding, CAS, EC and client formats are unchanged.

Unknown opcodes 56/57 make actual accepted older loaders refuse full retained history,
even if RocksDB already applied it: they validate all retained entries. When creation
history is compacted it is replaced only by a current v3 checkpoint, which older
S1-2B v1/v2 and Stage 0 v1 decoders refuse. This resolves the old full-history startup
limitation for authoritative creations; HGRP alone and old HGRS v2 alone are not relied on.
No retained entry/checkpoint is discarded to force an older executable to start.

Actual accepted Stage 0 `939e965b` and S1-2B `c95fd628` sources were git-archived and
built in isolated /tmp directories. Each was tested for local full-history refusal
after real creation and checkpoint refusal after v3. Actual old S1-2B peer processes
cannot participate with current voters; replacing the executable without initialization
recovers/catches up. Separate actual Stage 0/v1 and S1-2B/v2 persisted stores were
upgraded, original committed settings recovered, then real namespace bootstrap committed.
No fixture insertion substitutes for successful namespace creation in these tests.

Coordinated stop/upgrade/restart of all members is required, preserving bound stores,
identities and group manifest, without --initialize/--prepare-cluster. New commands
and v3 preclude source-only rollback; use reviewed complete pre-upgrade backups.
No automatic existing namespace/legacy migration, allocation reset or adoption occurs.

## Changed files and functions

| Files | Actual change |
| --- | --- |
| hive_guard_fs_volume.c / .h | Shared deterministic command/root/governance/reservation staging and HGVR result helpers |
| hive_guard_fs_txn_internal.h / hive_guard_txn.c | Narrow typed get/create inside existing transaction engine, codec generation/type/absence/resource checks; generic key guard unchanged |
| hive_guard_metadata.c / hive_guard_mutations.def | fv idempotency domain and explicit classification/routing for 56/57 only |
| hive_guard_raft.h / hive_guard_raft_opcodes.def / hive_guard_raft_codec.c | RaftFsVolumeTxn, unique opcodes, versioned explicit BE payload with signed-time handling |
| hive_guard_control.c | Exact bounded administrative input parsing and successful-result formatting; leader-only real consensus submission |
| hive_guard_raft_transport.c / hive_guard_snapshot_store.c | HGRP v6 / HGRS v3 safeguards; old supported checkpoint reads retained |
| tests/test_fs_volume.c | Real RocksDB typed transaction/counter/result/codec unit tests |
| tests/fs_volume_inspect.c | Read-only test observer for actual stopped process stores; no daemon link or mutation |
| tests/test_fs_volume.py | Twelve independent real-process creation, fault, replication, upgrade and compatibility tests |
| tests/run_fs_volume_unit_tests.sh / tests/run_fs_volume_tests.sh / Makefile | Isolated normal/sanitizer runners; exact accepted older source-build support and test-fs-volume target |
| tests/raft_command_samples.h / test_raft_codec.c / test_raft_dispatch.c / run_raft_codec_tests.sh | All 38 opcode vectors and direct-apply rejection coverage, unchanged legacy layouts |
| tests/run_fs_graph_tests.sh / run_snapshot_store_tests.sh | Link new staging helpers in existing complete metadata harnesses |
| tests/test_fs_checkpoint.c / test_fs_recovery.py / test_metadata_routing.py / test_raft_snapshots.py | Current checkpoint/peer expectations, continued old-format and peer-version rejection |
| tests/test_mutation_audit.py / test_mutation_fences.c / MUTATION_INVENTORY.md | Explicit new operation accounting; same raw sink owners, generic guard and all legacy fences |
| FILESYSTEM_BOOTSTRAP.md / S1_3A_RESULTS.md | Exact operation/byte/trust/upgrade contract and this evidence report |
| CHECKPOINTS.md / REAL_RAFT.md / CLUSTER_TEST.md / ALLOCATION.md / METADATA_TRANSACTIONS.md | Current create/staging/recovery/compatibility responsibility and unchanged resource/policy boundaries |
| FILESYSTEM_CODEC_FORMAT.md / FILESYSTEM_GRAPH_VALIDATION.md / FILESYSTEM_RECORD_MODEL.md / FILESYSTEM_NAMESPACE_CONTRACTS.md / STAGE1_PLAN.md / tests/README.md | Accepted invariants, enabled narrow subset, test descriptions and deferred gates |

Accepted filesystem codec/graph, KV and allocation implementations remain byte-identical.
No new raw RocksDB/SQL write sink exists. No Linux/Hi-Command/legacy inode/client/CAS/EC/
placement or volume wire identity format is modified.

## Executed verification

| Check | Actual result |
| --- | --- |
| Fresh normal guard build | Succeeded, no warnings |
| Normal / strict ASan/UBSan filesystem codec suite | Passed native/packed golden/boundary/truncation/mutation and actual-classifier tests |
| Normal / strict ASan/UBSan graph/checkpoint suite | Passed real RocksDB atomic/refusal/reopen tests, 120005-record/40000-directory scale and large Stage 0 history recovery regression |
| Normal filesystem recovery suite | 5/5 passed, 12.828 s, zero skips |
| Strict ASan/UBSan filesystem recovery suite | 5/5 passed, 15.817 s, zero skips/runtime diagnostics |
| Normal new volume/bootstrap unit + process suite | Unit passed; 12/12 process tests passed, 33.473 s, zero skips |
| Strict ASan/UBSan new unit + process suite | Unit passed; 12/12 process tests passed, 34.176 s, zero skips/runtime diagnostics |
| Complete normal Stage 0 acceptance | 11/11 suites, 83/83 Python cases plus C/static checks; zero failures/skips; 227.541 s |
| Complete Stage 0 ASan/UBSan acceptance | 11/11 suites, 83/83 Python cases plus C/static checks; zero failures/skips/runtime diagnostics; 270.923 s |
| Updated mutation audit and scope/preservation checks | Passed as recorded in outside-Git evidence |

Creation tests use actual libraft 0.22.1 and RocksDB, not a simulated apply or fixture
namespace writer. A plain normal guard exercises the real private administrative API;
a separately linked existing test-only reservation transport creates legitimate gaps/
exhaustion via the real allocation opcode, without introducing a public reserve RPC.
The test observer reads only stopped private stores. Existing filesystem recovery
fixtures remain clearly separate; they do not qualify authoritative creation.

Coverage includes competing bootstrap requests with exactly one winner; 20 concurrent
additional volumes; distinct roots and unchanged anchor; inode attributes and no ordinary
inode counter; governance after consumed IDs and at UINT64_MAX; failed-precondition /
exhaustion/reused-ID results; follower refusal; majority partition versus former leader;
leader death after commitment before FSM application; all eight durability process-kill
boundaries; real RocksDB errors before/after actual persistence; original-result recovery;
full-history reconstruction using an explicitly captured earlier empty private database;
141-volume graph-bearing checkpoint transfer to a lagging learner; same-state restart;
physical fragments/counters unchanged; actual older binaries and peers; upgrade without
reinitialization; malformed inputs and continued unsupported-operation/generic-key fences.

Initial process harness runs failed Python octal literal syntax; those were corrected
and syntax-checked before final successful runs. The durability kill test uses the actual
repository event log_persisted_before_commit. No product validation was weakened and
no accepted HGFS bytes changed. Earlier failed/partial harness logs remain in evidence;
only final completed suites above support passing claims.

Installed libraries are real/prebuilt and are not themselves sanitizer-instrumented.
The full sanitizer EC build retains the existing logger/FORTIFY null-format compiler
warnings; no unrelated logger/EC changes were made. No runtime sanitizer diagnostics occurred. Tests qualify process
crash and injected uncertain outcomes, not arbitrary power cuts/media corruption or
native ISA-L. No production authentication/authorization or scalability qualification
is claimed. Checkpoint 32 MiB/131072-record/value/key bounds, synchronous export and
indefinite receipt/result retention remain future capacity/backlog work.

Evidence is retained in `/tmp/hivefs-s1-3a-3p1fkqfo/`: final normal/sanitizer
volume/unit/codec/graph/recovery logs, `stage0-normal/`, `stage0-asan/`, exact older
binary digests and source/ref/status preservation snapshots. A checksummed durable
copy is archived outside Git under `hiveFS-development-archive/stage1/s1-3a-<commit>-<UTC>/`.
The final standalone unit logs include the strengthened partial-volume rollback case.
Generated binaries, databases and archived old source trees are excluded from Git
and the durable evidence copy.

## Review boundary and remaining decisions

S1-5A must define bounded typed global lookup and directory paging/cursors, consistency
and authorization without exposing a raw store API. S1-4A must define atomic ordinary
object creation, expected parent/name/generation checks, permission and checked count/
allocation updates, and empty-content rules. Root mutation protection/client nlink,
open pins/retention, foreign origins/junctions/export views and content publication
remain their separately approved contracts. No ordinary file/directory creation,
lookup RPC, rename/link/unlink, volume names/types/quotas/policies/retirement, physical
pool/tier/capacity assignment, snapshots/GC, SQL adoption, client integration or
production activation is implemented.

Original working files and protected references remain unchanged; only local
stage1-development advances, with no upstream or remote publication. A checksummed
verification archive is retained outside Git. **Stop for review after S1-3A; do not
begin S1-5A or S1-4A.**
