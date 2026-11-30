## Portable filesystem identity/record codecs (S1-2A)

Run `make -C hive/guard test-fs-codec` and
`SANITIZE=1 make -C hive/guard test-fs-codec`. The suite checks seven independent
golden key/value vectors, identity/attribute/name bounds, signed timestamp encoding,
raw-byte ordering and prefix isolation, alias/origin independence, malformed inputs
and unchanged decode outputs. Native and packed/short-enum layouts run identical
775-prefix/5000-arbitrary-frame/7000-mutation cases and compare wire bytes. A linked
actual snapshot-classifier test checks supported families and rejects anchor cluster
mismatch. S1-2B adds separate graph/checkpoint/recovery tests below. No namespace
writer or RPC is enabled. See
[FILESYSTEM_CODEC_FORMAT.md](../FILESYSTEM_CODEC_FORMAT.md) for exact layouts and scope.

## Complete Stage 0 acceptance (Commit 9)

Run `make -C hive/guard test-stage0`, then
`SANITIZE=1 make -C hive/guard test-stage0`. This delegates once to the existing
runners below, adds narrow production/socket/response safeguards, and retains JSON,
summary, per-suite logs, pass/fail/skip accounting and total duration. Required skips
or sanitizer diagnostics prevent acceptance. Run one acceptance job per checkout.
See [STAGE0_VERIFICATION.md](../STAGE0_VERIFICATION.md) for dependencies, permissions,
coverage limits and targeted reruns, and [STAGE0_ARCHITECTURE.md](../STAGE0_ARCHITECTURE.md)
for the delivered baseline. No production or Stage 1 activation is implied.

## Typed metadata routing and mutation fences (Stage 0 Commit 6)

```sh
make -C hive/guard test-metadata-routing
SANITIZE=1 bash hive/guard/tests/run_metadata_routing_tests.sh
```

Ten routing tests use real libraft and RocksDB for supported guard-admin settings
batches: atomic put/delete/conditions, concurrent conflicts, retries/restart,
leader/follower storage failures, quorum loss, committed-unapplied recovery, retained
physical data and protocol-v1 peer rejection. Namespace/rename/publication and SQL
projection/reconciliation remain unsupported and are tested for rejection, not
simulated success. A real-RocksDB C harness tests direct-write/side-effect fences;
SQL sentinels prove blocked calls never reach the client library/server. Static
checks account for every raw SQL/KV sink, opcode disposition and declared SQL table.
See [MUTATION_INVENTORY.md](../MUTATION_INVENTORY.md) and
[METADATA_ROUTING.md](../METADATA_ROUTING.md) for the scope and remaining blockers.

## Real multi-node cluster tests (Stage 0 Commit 5)

```sh
make -C hive/guard test-cluster
SANITIZE=1 bash hive/guard/tests/run_cluster_tests.sh
```

Runs eleven real-process cluster tests: normal replication/digest agreement,
linearizable versus local reads, concurrency, failover and restart/catch-up,
partitions/quorum loss, idempotency across leaders, follower and leader storage
failures before/after persistence (including repeated failed recovery), committed
unapplied recovery, independent fragments/allocation counters, malformed genesis
and missing-history refusal, peer identity/membership mismatch, and four storage
processes with three voters plus one learner (quorum two). Real TCP proxies cut
bidirectional connections; Raft messages/votes and RocksDB are never mocked.
See [CLUSTER_TEST.md](../CLUSTER_TEST.md) for initialization and compatibility.

## Real single-node Raft integration (Stage 0 Commit 4)

```sh
make -C hive/guard test-raft-integration
SANITIZE=1 bash hive/guard/tests/run_raft_integration_tests.sh
```

Uses installed C libraft 0.22.1 and RocksDB, private temporary directories,
loopback ports and a uid-only Unix socket. Seven integration tests cover durable
initialize/elect/commit/restart, request replay and conflicting reuse, 24 concurrent
requests, missing-history and identity protection, SIGKILL at eight boundaries,
uncertain RocksDB failures before/after actual persistence, and local fragment
transport recovery. The separately linked fault binary wraps production events
and real RocksDB writes; the daemon has no test fault environment or fake Raft.
See [REAL_RAFT.md](../REAL_RAFT.md) for architecture and limitations. A sandbox
that forbids sockets or runs under ptrace cannot execute networking/LeakSanitizer
checks; run these tests with those facilities available.

# Atomic metadata transaction tests (Stage 0, Commit 3)

```sh
make -C hive/guard test-metadata-txn
SANITIZE=1 bash hive/guard/tests/run_metadata_txn_tests.sh
```

Tests compile the production transaction engine and existing KV implementation,
using real RocksDB databases in isolated `/tmp` directories. Coverage includes
multi-key put/delete/mixed batches, read-your-writes, existence/absence/value/
generation checks, failed inode/dentry pairs, ordered preconditions, concurrent
applications, reference/counter replay safety, u64 reservation overflow, immutable
counter policies, idempotent results across reopen, request-ID reuse conflicts,
duplicate/stale/invalid positions and non-consecutive log indices.

Write fault injection wraps only the C write boundary: one case returns an error
before invoking real RocksDB, another returns an error after actual synchronous
persistence. Both require database reopen and durable-result verification before
retry. Separate fork/exec children receive SIGKILL immediately before the write or
after persistence, before acknowledgment. Database recovery verifies namespace
pairs, counters, request results and applied position survive together. Concurrent
RocksDB snapshot readers assert that metadata pairs never appear half-applied.

Additional tests cover populated legacy-store refusal without migration, legacy
record-byte preservation, blocked legacy metadata writers on managed stores,
unchanged local fragment storage, nested/wrong-thread calls, binary identity-key
boundaries, maximum result sizes, abort/error paths, malformed/truncated/future
control records, missing/orphan receipts and head-position mismatches. Faulted
recovery must not write or reset existing records. The runner has a 120-second
execution timeout and removes all temporary data. GNU timeout is required.
Three additional fixtures apply the same command/retry under each HIVEFS_MODE
value and compare every resulting metadata/control key and value byte-for-byte.
This verifies the mode-independent engine, not daemon startup or consensus.

ASan/UBSan builds use `-O0` with strict warnings; LeakSanitizer requires a host
without ptrace restrictions. No Raft cluster or simulated consensus is used.
These tests prove local persistence behavior only. Daemon startup remains blocked.
See [METADATA_TRANSACTIONS.md](../METADATA_TRANSACTIONS.md) for the API, wire
layouts, concurrency contract and recovery requirements.

# Raft command tests (Stage 0, Commit 2)

```sh
make -C hive/guard test-raft-codec
SANITIZE=1 bash hive/guard/tests/run_raft_codec_tests.sh
```

The suite compiles the production codec and production dispatch with strict
warnings, exercises all 33 opcodes, every truncated prefix, an independent golden
vector, integer boundaries, malformed text/name lengths, algorithm/enum rejection,
unknown versions/opcodes, unversioned opcode 9, deterministic re-encoding and
11,600 deterministic fuzz/mutation cases. A callback counter proves decode
failures never dispatch or publish output. Reintroducing the duplicate opcode in
isolated copies of the actual production header/codec must fail compilation.

Production-switch tests use backend sentinels to count routing and inject errors;
they test 14 existing handlers, rejection of 19 unfinished operations, explicit
directory-field conversion, and propagation of KV/SQL errors. They do not start
Raft or mock a successful consensus commit. A separate real RocksDB fixture uses
the unchanged KV API and verifies a legacy inode key and native record (including
reserved bytes) remain unchanged after all codec operations and close/reopen.

All 33 message vectors must also match with normal and packed native layouts.
The sanitizer runner instruments codec, dispatch, compatibility and alternate
layout checks with ASan/UBSan. It requires a host where LeakSanitizer can run;
tracing/ptrace sandboxes may prevent its exit-time inspection. All binaries,
negative-compile copies and test databases live in isolated temporary directories.
No existing database or multi-node cluster is required.

Sanitizer builds use `-O0`: GCC 13's optimized FORTIFY=3 sanitizer combination
reports a spurious null-format diagnostic in the existing shared variadic logger.
The ordinary suite uses `-O1`; both retain `-Werror` and strict fallthrough checks.

See [RAFT_COMMAND_FORMAT.md](../RAFT_COMMAND_FORMAT.md) for exact schemas and
compatibility restrictions. Daemon startup remains blocked.

# Configuration tests (Stage 0, Commit 1)

```sh
make -C hive/guard test-config
SANITIZE=1 bash hive/guard/tests/run_config_tests.sh
```

The normal suite builds the full guard binary, runs C tests for the shared JSON
and bootstrap reader and immutable configuration interface, then runs 18 Python
CLI integration tests against the actual guard entry point. It checks mode
selection, precedence, production defaults, invalid membership and endpoints,
independent node paths, malformed input and startup refusal. One test creates a
real populated RocksDB under `/tmp` and verifies every database file remains
byte-for-byte unchanged after configuration checks and refused startup, including
`--initialize`. Test configuration/data directories are isolated and removed.

The sanitizer run instruments the shared reader, resolver and actual entry point
with ASan/UBSan. It links only the configuration entry-point paths using dead
section removal; unused backend services are not exercised. No Raft commits or
daemon recovery are claimed by this configuration suite. Python 3 and RocksDB's
shared library are required in addition to the build dependencies.

See [CONFIGURATION.md](../CONFIGURATION.md) for the runtime interface, safety gate
and work reserved for later commits.

# Erasure-code regression tests

From the repository root:

```sh
bash hive/guard/tests/run_erasure_code_tests.sh
SANITIZE=1 bash hive/guard/tests/run_erasure_code_tests.sh
```

Requires GCC, mysql_config, OpenSSL, RocksDB, pthreads and liberasurecode with
its built-in Reed-Solomon backend. The tests compile the production codec,
allocator, placement, endpoint parser and TCP sender. Linker wrappers substitute
the built-in Reed-Solomon backend for ISA-L and inject application allocation
failures; no production backend selection is changed. Tests run with both
values of HIFS_DEBUG_DISABLE_EC. Temporary databases and binaries are removed
when the runner exits. TCP tests use loopback listeners on ephemeral ports.

Coverage includes all recoverable fragment subsets, duplicate and corrupt
fragments, capacity errors, EC-disable transitions, missing backends, legacy
raw data, encoder allocation failures, ID allocation after reopen and abrupt
process exit, concurrent allocation, existing-data preservation, eligible-node
placement and delivery to distinct selected endpoints. ISA-L itself is not
validated by this portable suite.

# Storage compatibility

The existing SHA-256 content hash and deterministic placement ID calculation
are unchanged. Numeric estripe_id values are separate persistent fragment
handles used by RocksDB and the stripe transport. New handles combine the
stable storage-node ID in the upper 32 bits with a durably reserved counter in
the lower 32 bits. Counter allocation is serialized, synchronously written,
and checked against existing local fragment data and location keys. The node
ID must be nonzero and unique in the cluster; the allocator fails on missing
storage or counter exhaustion rather than reusing an ID. Preserve the allocator
metadata with the database and do not reuse a node identity with an empty or
rolled-back allocator database while its old fragments remain live.

Native liberasurecode fragments retain their existing format. New fallback
replicas use this header, followed by the original block bytes:

| Offset | Bytes | Field |
| --- | --- | --- |
| 0 | 8 | ASCII HIFSREP followed by version byte 1 |
| 8 | 8 | Original block length, little endian |
| 16 | 32 | SHA-256 of the original block |
| 48 | variable | Original block bytes |

The stored format selects decoding regardless of the current writer setting.
Reading EC requires its backend even if new writes use replicas. Legacy raw
replicas remain readable through hifs_volume_block_ec_decode only when their
bytes match the persisted content hash. All volume reads verify that hash.
One verified replica suffices; native EC still requires four distinct valid
fragments.

Upgrade all guard readers before enabling writes with this version: older
readers do not understand the new replica header. Existing data is not rewritten.

## Raft metadata checkpoints (Stage 0 Commit 7)

Run `make -C hive/guard test-snapshots` or
`SANITIZE=1 bash hive/guard/tests/run_snapshot_tests.sh`. The C suite uses real
RocksDB for deterministic encoding, malformed/integrity/control validation, uncertain
write/reopen, transactional counters, concurrent exports and physical isolation.
The Python suite uses real independent libraft/RocksDB guards: single-node restart
and retained replay, empty metadata checkpoints, corrupted artifacts, native segment
unlink crash points, lagging learner installation, leader replacement, physical bytes/
counters, partial transfers, install crashes and writes failing before/after persistence.
Three voters plus one learner still need two voters for commitment. The fault executable
interposes libuv segment unlink to kill during actual native compaction; no consensus
algorithm or disk persistence is mocked. Old peer prefaces v1/v2 are explicitly rejected.
See [CHECKPOINTS.md](../CHECKPOINTS.md) for format/ownership and supported recovery.

## Persistent logical allocation (Stage 0 Commit 8)

Run `make -C hive/guard test-allocation` or
`SANITIZE=1 bash hive/guard/tests/run_allocation_tests.sh`. Real RocksDB unit tests
cover typed BE u64 representation/scopes, reserved IDs, atomic representative pairs,
failed preconditions/abort, overflow, counter rollback refusal, strict scope validation,
reopen, legacy preservation and identical record bytes across three mode fixtures.
Eleven independent-process integration cases exercise real production Raft/FSM
allocation, concurrency, failover/retry, quorum loss, uncertain writes, process kills,
voter/learner checkpoint catch-up and physical counter isolation. The separately linked
RPC bridge changes only test exposure; no production FSM or consensus is mocked.
Normal guard allocation RPC names explicitly reject. See [ALLOCATION.md](../ALLOCATION.md).

## S1-2B graph, checkpoint and recovery tests

```sh
make -C hive/guard test-fs-codec test-fs-graph test-fs-recovery
SANITIZE=1 make -C hive/guard test-fs-codec test-fs-graph test-fs-recovery
```

`test_fs_graph.c` is pure fixture/unit validation, including a 120005-record graph
and iterative 40000-directory chain. `test_fs_checkpoint.c` uses real private RocksDB
stores for graph-aware export/atomic install, invalid graph refusal, injected uncertain
write outcomes, corruption checks and local ed/ea isolation. The generic transaction
NUL-key guard stays intact: HGFS data is explicitly fixture-constructed offline.

`test_fs_recovery.py` uses independent real guard/libraft/RocksDB processes. Its
separately compiled offline editor is never linked into any guard. Fixture namespace
bytes test native checkpoint/equal/ahead/behind recovery; they are not Raft namespace
commands and do not qualify creation semantics. The runner also builds exact accepted
Stage 0 source `939e965b` using git archive in /tmp (or uses `HG_STAGE0_BINARY` when
explicitly supplied), creates genuine v1 checkpoints/retained logs, and verifies new
recovery without initialization, old-binary refusal after v2, real old/new peer isolation followed by upgraded catch-up, and
four-process graph-bearing snapshot transfer to a lagging learner with local fragment
preservation. A separate >32 MiB valid Stage 0 receipt-history fixture reopens while
unchanged checkpoint export limits still refuse. Old shared libraries/binary are not made
sanitized by testing a sanitized current executable. No user store is opened.

All tests need installed dependencies; recovery tests need local sockets/processes.
No unavailable prerequisite is silently treated as passing. Run full Stage 0 normal
and ASan/UBSan acceptance and mutation audit as separate regression gates. New focused
tests are not silently counted as Stage 0 suites. Current results and limitations are
in [../S1_2B_RESULTS.md](../S1_2B_RESULTS.md).

## S1-3A authoritative volume and bootstrap tests

```sh
make -C hive/guard test-fs-volume
SANITIZE=1 make -C hive/guard test-fs-volume
```

The unit executable uses real RocksDB transactions for attributes/roots, typed absence
conflict rollback, allocation gaps/exhaustion, codec golden bytes, results and retry
behavior. The process suite creates all tested namespaces through actual authoritative
HGRC 56/57 commands, real libraft commitment and durable application; offline insertion
is not used as a creation substitute. The standalone test observer reads stopped
private stores; it is never linked into the guard. Test-only allocation transport is
used only to establish legitimate consumed ranges/exhaustion with the existing real
reservation command. A plain normal daemon also proves public allocation/fixture
endpoints remain disabled.

Processes cover single-node and three-voter-plus-learner groups, concurrent creates,
committed-but-unapplied leader death, quorum partition/conflicting requests, all eight
existing durability kill boundaries, uncertain RocksDB write errors, full-history
reconstruction from a captured earlier empty DB, native checkpoint transfer/restart,
root attributes/counters and independent physical data. Actual accepted Stage 0 and
S1-2B source builds prove local full-history/checkpoint refusal; a real S1-2B peer is
isolated, then upgraded/catches up. `HG_STAGE0_BINARY` / `HG_S12B_BINARY` can supply
known older builds; otherwise the runner git-archives the exact accepted commits in
/tmp. Libraries/consensus are real; no production fixture mutation interface is added.
See [../S1_3A_RESULTS.md](../S1_3A_RESULTS.md) for actual final counts/limitations.

## S1-5A authoritative typed read tests

```sh
make -C hive/guard test-fs-read
SANITIZE=1 make -C hive/guard test-fs-read
```

The unit suite uses real RocksDB fixtures, pinned-get/snapshot/iterator counters,
consistent multi-record reads across a deliberately interleaved fixture update,
raw/max names, exact-page and byte limits, generation/context cursors and malformed
record/storage distinctions. A 10000-entry directory yields 1250 pages with exactly
one inode get and <=9 iterator advances per page; no long-lived snapshot remains.

Process tests distinguish real authoritative volume/root creation from explicitly
seeded nonempty fixtures. They cover leader/follower/quorum behavior, read deadlines
and late callback cleanup, fail-stop I/O/corrupt-value injection, restart/checkpoint,
learner/voter catch-up and eligible leader transition, concurrent supported creates,
raw fixture pages, same-group cross-leader cursors and fresh-group refusal despite
reused numeric IDs. Standalone offline fixture editing is never linked into a guard;
normal binaries have no fixture writer or ordinary namespace mutation endpoint.
Existing full normal/sanitizer regressions remain separate required gates. See
[../S1_5A_RESULTS.md](../S1_5A_RESULTS.md) for actual counts and limitations.

## S1-4A ordinary creation

`make -C hive/guard test-fs-create` and
`SANITIZE=1 bash hive/guard/tests/run_fs_create_tests.sh` run real RocksDB units plus
nine real-process tests (single member, three voters plus learner). Coverage includes
actual ordinary creation/attrs/relationships/parent accounting, raw pages/staleness,
origins, concurrency/reads, failover/quorum, crashes/write errors, replay, checkpoint
catch-up and actual accepted S1-5A compatibility. Runner builds that exact source unless
HG_S15A_BINARY names a prebuilt accepted binary. Fixture/bridge limitations are in
[../FILESYSTEM_CREATION.md](../FILESYSTEM_CREATION.md); no fixture is linked into the normal guard.

## S1-4B additional types and attrs

`make -C hive/guard test-fs-special` / `SANITIZE=1 bash hive/guard/tests/run_fs_special_tests.sh`
run native real RocksDB transaction tests, pure native/packed goldens and eleven real-
process tests (single member and three voters plus learner). They cover actual types,
full-length targets/framing, attrs/noops/cursors, atomicity, both new operation crash/
write boundaries, follower/leader failure, replay/compaction/lagging recovery, local
physical isolation and actual accepted S1-4A compatibility. HG_S14A_BINARY optionally
supplies an exact accepted executable; otherwise archived source is built. Native unit
positions/overflow/orphan fixtures are explicitly separate from authoritative process
operations. No fixture or fault switch is linked into normal guard.

## S1-6A hard link and rename

`make -C hive/guard test-fs-namespace` and strict sanitizer equivalent run real RocksDB
atomicity/boundary/deep-ancestry units, pure packed/native independent golden codecs
and twelve real-process cases. They cover all nondirectory types/aliases/payloads,
directory/subtree moves, no-ops/conflicts/conditions/cursors, concurrent competing
operations and cycle prevention, durability/error boundaries, failover/quorum, full
replay/compaction/voter+learner recovery, physical/counter isolation and actual accepted
S1-4B old-binary/peer refusal. HG_S14B_BINARY can supply that exact accepted executable.
Progress-abort/40000-depth/corruption/max-count fixtures are isolated native unit tests,
not backend fixture writers or simulated consensus in the normal guard.

## S1-7A retained lifecycle

`make -C hive/guard test-fs-lifecycle` (from repository root) and
`SANITIZE=1 bash hive/guard/tests/run_fs_lifecycle_tests.sh` exercise independent command
and lifecycle/result goldens, native/packed builds, real RocksDB rollback/graph/install
fixtures and actual unlink/rmdir/replacement through independent real Raft processes.
`HG_S16A_BINARY` may point to an exact accepted fc47dd5c executable; otherwise the runner
archives/builds that accepted source privately. No fixture writer is linked into a guard.
The existing stopped-store namespace observer is shared. Reports distinguish fixture
boundary/corruption cases from actual authoritative operation coverage. Full existing
Stage1 and normal/strict-sanitizer Stage0 regressions remain required.

The lifecycle suite also delays real libuv worker completion while peers acknowledge
replication, proving leader-local confirmed-prefix ordering. The installed backend executes
real I/O; no consensus responses or stored log bytes are mocked. Higher-term/rejected results
are not deferred. Comparison/failure evidence is retained with S1-7A verification.

## Consolidated Stage 1 acceptance

```sh
make -C hive/guard test-stage1
SANITIZE=1 make -C hive/guard test-stage1
```

Optional `STAGE1_ARGS='--output-dir /tmp/new-stage1-evidence'` preserves results.json,
SUMMARY.txt, build/per-suite logs and sanitizer artifacts without overwriting existing
evidence. `--list` reads the authoritative inventory; `--suite NAME` is a targeted run
and cannot declare complete acceptance. Stage1 imports the Stage0 inventory and adds
existing Stage1 codec/graph/recovery/volume/read/create/special/namespace/lifecycle
runners plus source/reporting audits, integrated-namespace and consensus-ordering.
There are24 runner suites, not24 process tests. Native/packed C checks report PASS
summaries, never invented assertion totals. CLI/network unittest cases are counted
separately from reporter unit cases; process cases mean test cases, not daemon spawns.

Both modes force a fresh normal daemon build; sanitizer mode additionally instruments
repository fault guards/C harnesses with strict ASan leak/halt/abort and UBSan halt/stack
options. Installed shared libraries and actual older baseline executables are prebuilt
or normally built, not retroactively sanitizer-instrumented. Captured sanitizer artifact
files cause failure even when an expected-error command swallows stderr. Skips are
reported and disqualify complete acceptance. Build warning lines remain visible.

Accepted older sources are built once per evidence directory by accepted_baseline.sh
from their exact pinned commits, archiving at repository top level. The working checkout
needs Git history containing those accepted objects; no network fetch/publish occurs.
Each built binary records source commit and SHA-256. Standalone operation runners retain
explicit binary overrides; unified acceptance clears inherited overrides and uses its own
private cache. Preserve failed logs; do not reuse a partially built evidence directory.

The integrated four-process workload has an independent expected-state model. It compares
all portable records, reverse aliases, counters and actual applied position after mixed
operations/recovery, plus raw immutable retained-record hashes and node-local byte hashes.
Offline inspection is a standalone stopped-private-store observer, never a daemon fixture
interface. One explicitly captured earlier private RocksDB prefix tests real retained-log
replay with original Raft artifacts/bindings unchanged. This is a controlled recovery
fixture, not a supported operator rollback. Invalid snapshot installation is tested for
refusal and unchanged authoritative digest. Operation suites retain finer fault/negative
and actual older-binary coverage; the integrated case does not replace those inventories.

Consensus ordering compares actual accepted S1-6A runtime objects against current runtime
with the same test-only real libuv completion wrapper. Expected older fail-stop is asserted;
current repeated delays/leadership/quorum/restart must progress without invalid application.
See [LIBRAFT_INTEGRATION.md](../LIBRAFT_INTEGRATION.md). No production consensus code is
changed by acceptance. Source audit verifies90 reviewed runtime files against accepted
S1-7A, reuses the raw sink/opcode audit and hashes installed libraries.

Final acceptance must run both complete modes on an isolated clean checkout of the exact
local acceptance commit, excluding owner edits and generated files. Archive the tested
commit/tree, command/results/warnings and preservation evidence outside Git. No binaries,
databases or large raw logs belong in the commit. See
[STAGE1_ACCEPTANCE.md](../STAGE1_ACCEPTANCE.md) and
[PROTOCOL_FORMAT_REGISTRY.md](../PROTOCOL_FORMAT_REGISTRY.md).
