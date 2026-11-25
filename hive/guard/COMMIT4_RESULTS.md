# Stage 0 Commit 4 results

Commit 3 base: `acb63ad6`. Stop boundary: Commit 4 only; Commit 5 is not started.

## Implementation

The simulated in-memory Raft log and assumed leader have been removed. Explicit
single-node development startup uses installed C libraft 0.22.1, libuv 1.48.0 and
RocksDB 8.9.1. The executable was linked against `/usr/local/lib/libraft.so.0`,
`libuv.so.1`, and `librocksdb.so.8.9` and exercised as a separate real process.

Fresh startup requires --initialize, isolated empty stores, explicit configured
cluster/node identity and one voter. Stable, versioned, fsynced binding files tie
the store pair to those identities and endpoints. A lifetime process lock prevents
concurrent initialization. Startup with existing state never bootstraps. Recovery
checks the complete RocksDB control chain, Raft history, persisted membership and
all applied command receipts, then obtains leadership and commits a startup barrier
before serving requests. Missing/incompatible history or incomplete initialization
is refused. Existing legacy databases are refused without opening or changing them.

New `RaftSettingTxn` carries a bounded persistent request identity and the existing
cluster setting fields. Opcode 53 uses the existing explicit HGRC codec, with
validated zero alignment padding for libraft UV. No old opcode/record layout was
changed. New settings records are versioned and use an independent `gs` key prefix.
The original inode, volume, CAS, fragment, placement and EC formats are unchanged.

The FSM receives the actual entry term and index (including gaps), runs Commit 3's
metadata transaction, and only returns success after its synchronous WAL-backed
WriteBatch persists metadata, deterministic result, request receipt and position.
Only libraft's successful apply callback releases the client result. Reads use a
real Raft barrier and the new read-only managed-store helper. Recovery opens the
existing database with create-if-missing disabled. See [REAL_RAFT.md](REAL_RAFT.md)
for exact envelope/record layouts and function-level architecture.

Unrecoverable application errors fail-stop with exit 74 inside the FSM before
libraft can advance last_applied or send success. The committed log remains for
restart/replay, including when RocksDB reports an error after actually persisting.
Recovery does not fast-forward libraft's FSM position from RocksDB. Legacy mutation
submissions/direct-apply gateways and the old TCP server are blocked. The normal
development runtime offers a uid-only control socket for status/settings and a
data-only version of the existing physical fragment listener. Its shutdown now
cancels outstanding reads and joins the listener before RocksDB closes.

## Files modified

- `hive/guard/COMMIT4_RESULTS.md`
- `hive/guard/CONFIGURATION.md`
- `hive/guard/METADATA_TRANSACTIONS.md`
- `hive/guard/Makefile`
- `hive/guard/REAL_RAFT.md`
- `hive/guard/hive_guard.c`
- `hive/guard/hive_guard_config.c`
- `hive/guard/hive_guard_consensus.c`
- `hive/guard/hive_guard_consensus.h`
- `hive/guard/hive_guard_consensus_event.c`
- `hive/guard/hive_guard_development.c`
- `hive/guard/hive_guard_kv.c`
- `hive/guard/hive_guard_kv.h`
- `hive/guard/hive_guard_raft.c`
- `hive/guard/hive_guard_raft.h`
- `hive/guard/hive_guard_raft_codec.c`
- `hive/guard/hive_guard_raft_opcodes.def`
- `hive/guard/hive_guard_sn_tcp.c`
- `hive/guard/hive_guard_sn_tcp.h`
- `hive/guard/hive_guard_tcp.c`
- `hive/guard/hive_guard_txn.c`
- `hive/guard/hive_guard_txn.h`
- `hive/guard/tests/README.md`
- `hive/guard/tests/raft_command_samples.h`
- `hive/guard/tests/raft_integration_faults.c`
- `hive/guard/tests/run_config_tests.sh`
- `hive/guard/tests/run_raft_codec_tests.sh`
- `hive/guard/tests/run_raft_integration_tests.sh`
- `hive/guard/tests/test_config_cli.py`
- `hive/guard/tests/test_raft_codec.c`
- `hive/guard/tests/test_raft_dispatch.c`
- `hive/guard/tests/test_raft_integration.py`

## Principal API and function changes

- `hg_consensus_start/stop/status/submit/read_setting`: real Raft lifecycle,
  proposal completion and barrier-backed reads; `hg_consensus_status` structure.
- FSM `apply`, load validation, startup/read barrier callbacks, append completion
  tracing and apply-success durability checks in `hive_guard_consensus.c`.
- `hg_development_run`: initialization/store binding/ownership checks, exclusive
  lifetime lock, safe request framing, development service lifecycle.
- `RaftSettingTxn`, `HG_OP_PUT_SETTING_TXN=53`, codec/sample extensions; unchanged
  legacy opcode layouts and rejection of ambiguous unversioned commands.
- `hg_kv_open_existing`, shared `kv_open`, `hg_meta_store_read`: existing-store
  recovery and read-only access to the same managed RocksDB database.
- Legacy `hg_raft_*`/`hifs_raft_submit_*` functions now reject unsupported paths or
  delegate supported proposals to real Raft. Direct apply cannot mutate metadata.
- `hifs_sn_tcp_start_data_only`, shared listener startup, control-message gate,
  atomic running flag and joined/cancelled listener shutdown.
- `main`/`hive_guard_server_main` start the real development runtime. Old
  `hive_guard_tcp_server_main` refuses before any legacy storage side effects.

## Executed verification

| Command / check | Actual result |
| --- | --- |
| `make -C hive/guard -j4` | Full build succeeded; no warnings in the final normal build |
| `make -C hive/guard test-config test-raft-codec test-metadata-txn` | Passed |
| `bash hive/guard/tests/run_raft_integration_tests.sh` | 7 integration tests passed |
| `SANITIZE=1 bash hive/guard/tests/run_raft_integration_tests.sh` | Same 7 tests passed with ASan/UBSan |
| `SANITIZE=1 bash hive/guard/tests/run_config_tests.sh` | Configuration C tests and 18 executable CLI tests passed |
| `SANITIZE=1 bash hive/guard/tests/run_raft_codec_tests.sh` | All 34 opcode vectors, fuzz/truncation, dispatch gating, packed-layout and legacy preservation checks passed |
| `SANITIZE=1 bash hive/guard/tests/run_metadata_txn_tests.sh` | Real RocksDB atomicity, recovery, replay, malformed-record and concurrency tests passed |
| `bash hive/guard/tests/run_erasure_code_tests.sh` | Existing EC/placement/allocation/transport tests passed for EC enabled and disabled |
| `SANITIZE=1 bash hive/guard/tests/run_erasure_code_tests.sh` | Both EC configurations passed ASan/UBSan; GCC emitted the existing shared logger/FORTIFY null-format warning |
| `git diff --check` | Passed |
| SHA-256 baseline comparison | All 28 pre-existing uncommitted files unchanged |

Network integration tests require local sockets. Initial sandbox attempts were
blocked by socket permissions or LeakSanitizer's ptrace restriction; the reported
successful networking/sanitizer runs executed with those facilities permitted.
Sanitizers instrument repository code; installed shared libraries are prebuilt.

The seven integration tests verify:

1. Initialize, normal election, actual commitment, durable metadata, clean stop,
   same-store restart without bootstrap, recovered data/positions/request results,
   a new transaction, SIGKILL restart, and another successful transaction.
2. 24 concurrent requests, distinct actual log indexes and all values after crash
   recovery.
3. Eight process-kill points: before proposal; before log write; after log write
   before commit; after commit before application; before RocksDB; after RocksDB;
   before response; after response. Previously committed commands and receipts
   recover; a command killed before persistence can safely be resubmitted.
4. Real RocksDB write errors injected before and after actual persistence. Both
   fail-stop without a success response. Recorded Raft last_applied remains below
   the failed command index while stored and committed positions include it. The
   original committed command recovers and later new commands succeed.
5. Refusal to reinitialize a populated cluster or accept mismatched store identity,
   with byte hashes unchanged.
6. Missing durable log history and incomplete-initialization refusal.
7. Unsafe Unix/control endpoints blocked; legacy stripe-control messages rejected;
   existing fragment send/fetch survives restart; shutdown cancels a partial request.

## Limitations and review boundary

Only development runtime is enabled. Cluster-test and production runtime remain
blocked; multi-node behavior is Commit 5. The configured guard TCP port is not yet
served. Namespace/SQL/session/token/lease write routing remains blocked until
Commit 6. Checkpoints/snapshots, log compaction and history reclamation are not
implemented; retain the entire Raft log and transaction receipts until Commit 7.
Initialization interrupted before its completion marker requires operator review.
No legacy migration, inode allocation conversion, inode/Hi-Command translation,
CAS/placement/EC change or version reclamation was performed.

The adapter is pinned to libraft 0.22.1 callback semantics/public trail layout.
Application failures stop the process rather than attempting in-process recovery.
Submission waits for a real callback and may wait indefinitely under persistent
Raft disk I/O stalls; no timeout converts an unknown outcome into rollback.
Crash tests establish process-crash recovery and injected uncertain write handling,
not a power-cut/media-failure guarantee for arbitrary hardware/filesystems.

No simulated commit path remains accessible. All unrelated uncommitted work,
including the Linux client, tools, and Hi-Command changes, was preserved byte for
byte against the recorded baseline. Stop after this commit for review.
