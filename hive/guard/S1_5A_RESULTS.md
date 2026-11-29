# S1-5A results: authoritative typed metadata reads

Accepted base: `c60d2d851f8487937613cb2bf9f5cfedbb7ddae5`. Worktree
`/home/ktrotman/Documents/source/hiveFS-stage1`, local stage1-development, no upstream.
The single local commit hash is in the completion response/git log; a commit cannot
include its own hash. Stop boundary: S1-5A only; S1-4A is not authorized.

## Implemented responsibilities and interface

[FILESYSTEM_READS.md](FILESYSTEM_READS.md) gives exact inputs, outputs, cursor bytes,
limits, errors, consistency and future writer obligations. New private administrative
operations are fs_object_get, fs_volume_get, fs_anchor_get, fs_child_get and fs_dir_list.
They use the existing uid-owned mode-0600 Unix socket and bounded JSON framing,
only in development/cluster-test. No general external filesystem RPC is introduced.

`hive_guard_fs_read.c/.h` implements typed validation and one consistent RocksDB view:

- Global lookup directly reads INODE `(origin_volume_id,inode_id)` with one point get;
  no anchor/root/path/name/attachment/volume/placement traversal or redundant registry.
- Volume lookup reads its logical record and validates the referenced root directory.
- Anchor lookup uses the configured cluster and verifies governance volume/root. One
  bounded HGFS-prefix seek on absent anchor distinguishes uninitialized from corrupt
  incomplete namespace; no bootstrap/repair occurs.
- Child lookup validates directory parent, exact raw name/dentry and full child identity,
  type and directory canonical-parent agreement, using three point reads in one view.
- Basic enumeration reads only its parent inode then the exact DENTRY parent prefix.
  Return name, complete child OID and type; no per-entry inode get, sort, full scan or
  physical/content read. Extended enumeration explicitly returns EOPNOTSUPP.

`hive_guard_fs_read_control.c/.h` provides exact field whitelists, integer/hex parsing
and bounded JSON formatting. Names are raw bytes represented as hex; no normalization
or UTF-8 assumption. Responses preserve unsigned u64 identities, u32 attributes, i64
seconds and internal metadata counts. Backing-root canonical self-parent is returned
as metadata, not as view-relative '..'. No dot entries/path/junction/export traversal
or POSIX directory nlink convention is synthesized. Same-origin ordinary relationship
restrictions remain; independent-origin schema/global object addressing is unchanged.

## Consistency, failure and resource boundaries

`hg_consensus_read_fs` reuses real Raft leader/barrier submission and heap/refcounted
request ownership. Followers/unready/candidates return not-leader; no stale/SQL fallback.
After the barrier commits/applies, the callback verifies leadership/term/actual positions,
then captures one RocksDB sequence snapshot. All related records share that view.
The applied committed barrier is the linearization boundary; no other metadata mutation
can interleave on the loop before capture. Snapshot/pins/options/iterator are released
within the operation. No client session or snapshot persists across page requests.
A timed-out caller cannot free the still-active callback job; late completion is tested.

Expected invalid/absent/uninitialized/not-directory/unsupported/cursor/stale/resource/
nonleader/timeout outcomes are distinct documented errors. Stored codec/relationship
failures are EUCLEAN, storage failures EIO; the adapter fail-stops with exit 74 before
success. Missing referenced roots/children are not ordinary absence. No invented
metadata index/receipt/failure position is written for a read; the fatal path skips
position-zero mutation diagnostics. Existing committed-write failure behavior remains.

Reads do not update atime, namespace data, counters, results, receipts or durable
metadata applied position. Tests compare authoritative digest/position before/after,
while confirming actual Raft applied positions advance through real read barriers.
Existing local-diagnostic interfaces remain labelled and separate.

Initial bounds:

- Entries/page: 1..8, default 8.
- Exact entries JSON array: 640..2048 bytes including brackets/commas, default 2048.
- Valid worst basic entry: 616 bytes with 255 raw name bytes and maximum u64 IDs;
  the minimum budget always fits it. Byte-limited pages resume before the next entry.
- Cursor: 107..361 binary bytes / 214..722 hex characters. No snapshot/session handle.
- Full JSON response: bounded 4096-byte C storage, at most 4095 transmitted bytes plus
  existing 4-byte frame. Requests retain the existing 4096-byte JSON frame limit.
- Parent-prefix iteration: at most P+1 entry inspections, <=9 iterator advances including
  resume skip. Fixed request/result/entry/cursor arrays; one active consensus job under
  existing lifecycle rules. Library internal cache/pinned memory is not claimed bounded
  by those application buffer numbers.

Access counts: object 1 point get, volume 2, initialized anchor 3, child 3, basic page
1 parent get + one prefix seek and <=P+1 inspections. Application page work O(P + encoded
bytes), cursor work O(name length), memory O(P_max); point/seek costs follow RocksDB's
LSM/index implementation. No whole-graph validation is added per read. Existing startup,
restore/checkpoint validation remains the integrity foundation.

## Cursor and compatibility decisions

HGFC v1 is explicit BE: magic, u16 schema=1/reserved=0, cluster u64, directory composite
(16), directory inode generation u64, name length u16, existing-context digest (32), raw
last name, SHA-256 checksum (32). Exactly 106+name_length bytes. Resume seeks the exact
parent/name key and skips it if present; final pages return has_more=false/cursor="".
Generation mismatch is ESTALE and requires restart. Invalid/unsupported/checksum/
context/directory/cluster mismatches refuse. The checksum is not authentication; an
administrator can construct a continuation position, and a cursor grants no access.

The server derives incarnation context from literal HGFS.read.context.v1 plus the
existing shared group manifest digest, or existing validated persistent store-pair
token for single-node development, hashed with SHA-256. It is not a new persistent
identifier/token, inode identity, CAS ID or binding schema. Context survives restart
and same-group eligible leader changes; a fresh group with identical numeric IDs and
endpoints rejects old cursors. Existing binding validation supplies the token to
hg_consensus_start; token bytes are never returned verbatim.

No HGRP/HGRS/HGRC version or opcode change is needed or made: private read requests
use the existing real barrier and unchanged records. HGRP v6/HGRS v3, all 38 opcodes,
S1-3A old-binary safeguards, allocation and transaction/control formats remain unchanged.
HGFC v1 and read_version=1 are ephemeral administrative encodings only. Old guards may
return unsupported for new private op strings; no metadata migration/legacy adoption
or protocol compatibility weakening occurs. Existing S1-3A coordinated upgrade and
rollback restrictions remain in force.

## Changed files

| Files | Actual change |
| --- | --- |
| hive_guard_fs_read.c / .h | Typed request/result, consistent point/prefix reads, cursor validation/encoding and exact basic-entry byte formatter |
| hive_guard_fs_read_control.c / .h | Private typed JSON interface and bounded responses |
| hive_guard_consensus.c / .h | Existing barrier job integration, term/leadership checks, read failure handling and RAM-only incarnation context |
| hive_guard_development.c | Pass already-validated store token into consensus startup; no binding rewrite |
| hive_guard_control.c | Delegate only five recognized read operations; existing write routes unchanged |
| tests/test_fs_read.c | Real RocksDB unit/fixture, pinned-get/iterator/snapshot instrumentation and read consistency/error/scale coverage |
| tests/test_fs_read.py | Nine real-process read tests distinguishing authoritative roots from nonempty fixtures |
| tests/fs_read_fixture.c | Standalone offline nonempty/generation fixture helper, never linked into a guard |
| tests/run_fs_read_unit_tests.sh / run_fs_read_tests.sh / Makefile | Isolated normal/sanitizer read entry points; test-fs-read target |
| tests/raft_integration_faults.c / run_raft_integration_tests.sh | Test-only pinned-read I/O/corrupt-value/delay injection and wrappers; no daemon fault option |
| FILESYSTEM_READS.md / S1_5A_RESULTS.md | Exact contracts and this report |
| FILESYSTEM_BOOTSTRAP.md / FILESYSTEM_GRAPH_VALIDATION.md / FILESYSTEM_NAMESPACE_CONTRACTS.md / FILESYSTEM_RECORD_MODEL.md / REAL_RAFT.md / STAGE1_PLAN.md / MUTATION_INVENTORY.md / tests/README.md | Read boundary, consistency, generation obligations, unchanged writes and stop gate |

All accepted filesystem codec/graph, KV, transaction/allocation, volume creation,
mutation classification/codec/opcode, transport and snapshot-store implementations
remain byte-identical. No raw write sink, SQL/client/kernel/CAS/EC/placement change.

## Executed verification

| Suite/check | Actual final result |
| --- | --- |
| Fresh normal guard build | Succeeded, no warnings |
| New normal read unit + process suite | Unit passed; 9/9 process tests passed, 22.327 s, zero skips |
| New strict ASan/UBSan read unit + process suite | Unit passed; 9/9 process tests passed, 27.308 s, zero skips/runtime sanitizer diagnostics |
| Normal / strict ASan/UBSan filesystem codec tests | Both passed native/packed golden/bounds/truncation/mutation checks |
| Normal / strict ASan/UBSan graph/checkpoint tests | Both passed real RocksDB atomic/error/recovery and scale/history-limit regressions |
| Normal existing filesystem recovery tests | 5/5 passed, 12.546 s, zero skips |
| Strict ASan/UBSan existing filesystem recovery tests | 5/5 passed, 13.774 s, zero skips/runtime diagnostics |
| Normal existing volume/bootstrap tests | Unit passed; 12/12 process tests passed, 34.950 s, zero skips |
| Strict ASan/UBSan volume/bootstrap tests | Unit passed; 12/12 process tests passed, 33.738 s, zero skips/runtime diagnostics |
| Full normal Stage 0 acceptance | 11/11 suites, 83/83 Python cases plus C/static checks, zero failures/skips; 213.448 s |
| Full ASan/UBSan Stage 0 acceptance | 11/11 suites, 83/83 Python cases plus C/static checks, zero failures/skips/runtime diagnostics; 277.841 s |
| Mutation-path audit and source/ref preservation | Passed; all 38 opcode dispositions/write owners and protected working files/refs unchanged |

Actual authoritative tests create governance and unattached additional roots through
real HGRC/Raft/RocksDB operations, then read them directly by composite, volume and
anchor. They prove empty pages, same inode 11 in different origins, absent/invalid
inputs, real applied read barriers without metadata changes, restart/checkpoint reads,
follower refusal, quorum loss, leadership replacement, concurrent supported creates,
voter/learner snapshot catch-up and subsequent eligible voter leadership/restart.
Learners remain non-voting and refuse authoritative reads; no promotion is invented.

Nonempty enumeration/aliases/raw/max names and generation changes are explicit isolated
fixtures, not authoritative ordinary creation. Real-process tests prove raw ordering,
no omissions/duplicates, exact/byte-limited pages, old cursor after restart, stale
cursor after fixture generation change, same-group cursor after leader replacement
and fresh same-numeric-group refusal. No fixture writer or general raw store API is
available in the normal daemon.

Unit counters prove one direct object get, related child/anchor/volume gets in one
view, no point-lookup iterator scans, and exactly one inode get per basic page with
<=9 iterator advances. A 10000-name fixture completes in exactly 1250 pages; snapshots
are released after all successes/errors. An update interleaved between related reads
proves dentry/child attributes stay in the original consistent view. Actual malformed
records/missing referenced records and injected storage errors remain distinguishable.
Read deadlines and delayed callbacks, fail-stop I/O/corrupt values and subsequent
healthy recovery are tested in real fault processes. The real libraries/consensus
are never replaced by mocks.

No test failed or was skipped in the final implementation runs. Earlier successful
runs with fewer cases are retained but not added to final case counts. Existing EC
sanitizer builds retain the shared-logger/FORTIFY null-format compiler warnings;
there are no runtime sanitizer diagnostics. Prebuilt shared libraries are real and
not sanitizer-instrumented; tests do not qualify hostile peer transport, arbitrary
power cuts/media failures, native ISA-L or production security/scalability.

Evidence is in `/tmp/hivefs-s1-5a-k_otv8b8/`: final read/regression logs, full Stage 0
normal/sanitizer reports, mutation audit, preserved-component hashes and original
status/ref snapshots. A checksummed durable archive is retained outside Git under
hiveFS-development-archive/stage1/s1-5a-<commit>-<UTC>/. No binaries, databases or
baseline source archives are committed or included in that evidence copy.

## Remaining blockers and stop boundary

Extended enumeration is deferred. No external principal, volume, export or view
permissions are implemented; global addressability remains distinct from authority.
No general path/junction traversal, dot/dot-dot presentation, POSIX directory nlink,
nonempty content/CAS read, client integration, lifecycle/retention/GC or production.

S1-4A must atomically update parent directory inode generation on every name/membership/
child-identity/type-hint change, with dentries/aliases/counts/allocation/result. Reject
overflow before writing; never wrap/reuse generations. It must settle ordinary create
permissions, mode/UID/GID/time rules, checked counts/client limits, root protection,
empty-object state and operation preconditions. The existing inode generation is the
cursor enumeration generation; conservative staleness after attribute changes is valid.
Do not weaken this contract by adding ordinary mutations without those atomic updates.

No new namespace mutation capability was activated; S1-3A creation is unchanged.
Production remains disabled. Only local stage1-development advances, no upstream or
remote publication; original working files/main/history/tags/remotes remain unchanged.
**Stop after S1-5A for review. Do not begin S1-4A without explicit authorization.**
