# Stage 0 Commit 5 results

Base: accepted Commit 4 `0305cda9`. Stop boundary: Commit 5 only; Commit 6 is not started.

## Implemented architecture

Multi-process cluster-test and single-node development use the same installed
C libraft 0.22.1, HGRC codec, deterministic state machine, RocksDB metadata
transaction engine and idempotency rules. Production remains disabled. No
simulated quorum/leader/log implementation or fallback was introduced.

Each process has its own node identity, RocksDB database, Raft history, local
fragment data/counters, Unix socket, network endpoints and owned state/checkpoint
directories. Shared membership is explicitly provisioned, not discovered from SQL.
The tests run independent OS processes with real libraft/libuv TCP connections
and real RocksDB databases on loopback on one development machine.

### Initialization and membership

`--prepare-cluster` creates one immutable, versioned manifest from a validated
cluster-test configuration. It invokes real libraft bootstrap once in an isolated
preparation directory, archives its actual pristine metadata/index-1 configuration
log bytes, and removes that temporary preparation directory. The artifact also
contains canonical sorted storage/Raft membership, roles, cluster identity and a
random group-incarnation token. The nonce/digest are consensus provisioning data,
not inode or CAS identifiers. There is no extra metadata database.

Distribute this exact artifact to every configured member. Each fresh process
uses explicit `--initialize` to install the identical native genesis bytes, with
exclusive file creation and fsync, before running elections. Each then has the
same initial voting configuration; no runtime node independently bootstraps an
unrelated group or assigns leadership. Ordinary restart never installs genesis,
bootstraps, changes voting membership or recreates a missing database/history.

Versioned cluster store bindings include the complete manifest digest, local
identity/endpoints and independent state paths. Development v1 bindings remain
compatible. Missing/corrupt history, incompatible configuration/group bindings,
truncated/malformed manifests and populated reinitialization are refused. A new
artifact with the same visible IDs/endpoints is a different incarnation and cannot
silently replace an existing node's binding. Dynamic membership/role/join changes
are explicitly unsupported; changing JSON is not Raft reconfiguration.

The cluster-test transport wraps libraft's TCP streams with a bounded, versioned
40-byte group preface after the native handshake. Only configured peer IDs/addresses
with the identical manifest digest can exchange actual Raft messages. The installed
library continues to own elections, votes, log replication and majority decisions.
The optional node-local bind address supports libraft's existing proxy/container
binding facility with the same advertised port.

Full initialization commands, binary formats, read contracts, and operator recovery
requirements are in [CLUSTER_TEST.md](CLUSTER_TEST.md).

### Consensus, durability and recovery

Three voters require a quorum of two. Learners replicate but do not vote. Each new
leader commits a real current-term barrier before admitting authoritative requests.
Followers recover without needing to become leader. Recovery verifies the durable
applied prefix and exact command receipts; an uncommitted suffix may be replaced
by the actual elected leader, while committed/applied metadata cannot be discarded
or fast-forwarded from another store. Original command indexes/terms are used.

The libraft 0.22.1 legacy receive bridge can invoke a follower FSM before a pending
local append finishes. The shared I/O adapter conservatively delays incoming
AppendEntries commit hints to the backend-confirmed last_stored prefix. The next
real heartbeat delivers the remaining commit after persistence. Entries, votes,
terms and acknowledgments are unchanged; no commitment is synthesized. The FSM
retains an independent actual-index <= durable-local-log check. This prevents
RocksDB applied state from outrunning recoverable local Raft history during catch-up.

Every authoritative mutation uses real Raft and one synchronous WAL-backed RocksDB
batch for metadata, deterministic result, idempotency and applied term/index.
Only libraft's successful apply callback releases success. A storage failure exits
74 inside the FSM before successful application/index advancement/response and
retains the committed command for replay. SIGPIPE is ignored so broken peer
connections instead reach libuv error/reconnect callbacks.

A versioned local failure diagnostic persists the failure count and failed committed
term/index with atomic rename and fsync. The failed position must be recovered
before readiness. Counts survive successful recovery and appear in status; startup
reports them prominently. Repeated persistent errors repeatedly fail-stop without
healthy recovery. No supervisor policy is installed or silently reset: external
supervisors must monitor exit status, readiness and the persistent failure count.
If the diagnostic itself cannot persist, stderr and exit 74 still expose failure.

Requests now have a bounded deadline with separate caller/loop references. Timeout
or leadership loss is an error/unknown outcome, not rollback or mutation success.
The original request remains alive until its actual callback; retry the same ID
and contents. This protects callback ownership during partitions and elections.

### Read consistency and physical storage

`setting_get` uses a real leader barrier and reports linearizable consistency.
There is no forwarding: followers/unready nodes return EAGAIN with the known leader
ID/address. `setting_get_local`, `metadata_digest` and `raft_status` are explicitly
diagnostic/cached/potentially stale. Follower readiness means verified local recovery,
not an assertion that local diagnostics are current. Every authoritative operation
still requires actual Raft commitment even after a recent ready/leader status sample.

The read-only metadata digest compares ordered authoritative records and controls
under the metadata lock, excluding node-local ed/ea records. `fragment_allocate`
exposes the existing physical allocator as explicitly node-local, without changing
its encoding or algorithm. Fragment bytes and allocation counters remain independent
and are never replicated in the metadata log. Existing CAS, placement, 4+2 EC,
volume/inode identity, Hi-Command and Linux VFS formats/behavior are unchanged.

## Modified files

- `hive/guard/CLUSTER_TEST.md`
- `hive/guard/COMMIT5_RESULTS.md`
- `hive/guard/CONFIGURATION.md`
- `hive/guard/Makefile`
- `hive/guard/REAL_RAFT.md`
- `hive/guard/hive_guard.c`
- `hive/guard/hive_guard_cluster.c`
- `hive/guard/hive_guard_cluster.h`
- `hive/guard/hive_guard_config.c`
- `hive/guard/hive_guard_config.h`
- `hive/guard/hive_guard_consensus.c`
- `hive/guard/hive_guard_consensus.h`
- `hive/guard/hive_guard_development.c`
- `hive/guard/hive_guard_raft_transport.c`
- `hive/guard/hive_guard_raft_transport.h`
- `hive/guard/hive_guard_txn.c`
- `hive/guard/hive_guard_txn.h`
- `hive/guard/tests/README.md`
- `hive/guard/tests/raft_integration_faults.c`
- `hive/guard/tests/run_cluster_tests.sh`
- `hive/guard/tests/run_raft_integration_tests.sh`
- `hive/guard/tests/test_cluster_integration.py`
- `hive/guard/tests/test_config_cli.py`

## API and structure changes

- `hg_runtime_config`: cluster manifest path, optional Raft bind address, validated
  request deadline and explicit preparation action, with existing precedence rules.
- `hg_cluster_bootstrap`, `hg_cluster_prepare/load/install_genesis`, local-member
  selectors: bounded canonical manifest/native-genesis preparation and installation.
- `hg_raft_transport_install`: configured-peer/group preface validation, bounded
  handshake lifecycle and correct stream/timer/write cancellation ownership.
- `hg_consensus_start`: shared development/cluster startup, full membership, learner
  roles, normal election, follower recovery and current-term leader barriers.
- `hg_consensus_status`: term/leader redirect details, configured voters/quorum and
  persistent application failure count in addition to stored/commit/applied positions.
- Heap request objects and `hg_consensus_submit/read_setting`: deadline-safe actual
  callbacks, leadership-loss errors and persistent idempotency across leader changes.
- `hg_consensus_read_local_setting` and `hg_meta_store_digest`: read-only diagnostics;
  no alternative authoritative mutation route or synthetic applied index.
- Shared runtime bindings, reserved state-directory ownership, local failure
  diagnostics and SIGPIPE handling; all old unsafe mutation endpoints remain blocked.
- Test-only fault wrappers can target a running elected leader or follower using
  test-owned files, including persistent failure during recovery. Daemon objects
  contain no fault-switch environment handling.

## Actual verification

| Executed command/check | Result |
| --- | --- |
| Clean `make -C hive/guard -j4` | Passed; no compiler warnings in the final normal build |
| `bash hive/guard/tests/run_cluster_tests.sh` | All 11 cluster integration tests passed |
| `SANITIZE=1 bash hive/guard/tests/run_cluster_tests.sh` | All 11 passed with ASan/UBSan |
| `bash hive/guard/tests/run_raft_integration_tests.sh` | All 7 accepted single-node integration tests passed |
| `SANITIZE=1 bash hive/guard/tests/run_raft_integration_tests.sh` | All 7 passed with ASan/UBSan |
| `make -C hive/guard test-config test-raft-codec test-metadata-txn` | Passed |
| `SANITIZE=1 bash hive/guard/tests/run_config_tests.sh` | Parser/configuration C checks and 20 executable CLI tests passed |
| `SANITIZE=1 bash hive/guard/tests/run_raft_codec_tests.sh` | All 34 opcode vectors, malformed/truncated/fuzz, direct-mutation gating and persisted-format checks passed |
| `SANITIZE=1 bash hive/guard/tests/run_metadata_txn_tests.sh` | Real RocksDB atomicity, idempotency, error, replay, concurrent and interrupted-recovery checks passed |
| `bash hive/guard/tests/run_erasure_code_tests.sh` | Existing EC/placement/physical allocation/transport tests passed with EC enabled and disabled |
| `git diff --check` | Passed |
| Original uncommitted-file SHA-256 audit | All 28 unchanged |

Network tests ran with real local sockets permitted; the sandbox's initial socket
restriction was not treated as a test pass. Sanitizers instrument repository code;
the installed real libraft, RocksDB and libuv shared libraries are prebuilt.
The normal and sanitizer final cluster runs took approximately 63 and 64 seconds.

### Required coverage mapping

| Requirement | Executed evidence |
| --- | --- |
| Three-member initialization and normal election | One prepared native genesis, three independent processes, unique elected ready leader |
| Leader submission / follower durable application | Real setting command, follower stored/commit/applied positions and exact authoritative metadata digests |
| Equivalent authoritative state | Same digest of all metadata/control records after commits, retries, failover, restart and catch-up |
| Leader termination/replacement and surviving quorum | SIGKILL elected leader, replacement election and successful new operations with two voters |
| No successful write without quorum | Bidirectional minority isolation and all-node partition; conflicting requests receive no successful mutation acknowledgment |
| Follower and leader restart | Follower offline through six commands, durable catch-up; original leader returns; all members restart without bootstrap |
| Partition/reconnection | Real byte-preserving TCP proxies close/block actual libraft connections, then heal and verify convergence |
| Concurrent requests | 24 client requests with distinct actual indexes; conflicting same-ID requests to all nodes admit only one successful value |
| Cross-leader idempotency | Original result/index returned after replacement election; different body with the same ID returns durable outcome 6 |
| Follower RocksDB failures | Before/after real persistence, exit 74, no incorrect applied-index advance, durable recovery and resumed operation |
| Leader RocksDB failures | Before/after real persistence, no success response, replacement leader recovers original committed result |
| Persistent error/recovery visibility | Failed node restarted with the same error fails again before healthy recovery; failure count persists and is exposed after verified recovery |
| Committed but unapplied command | SIGKILL leader/follower immediately before FSM work; original committed command survives and replays idempotently |
| Independent physical data/counters | Same fragment ID holds different per-node bytes; different local counter progress persists through restart; authoritative digest unchanged |
| Cluster/membership mismatch | Manifest configuration mismatch and existing-binding refusal; fresh unrelated incarnation at the same peer identity rejected on real transport |
| Malformed manifest/missing history | Truncation, unknown version, trailing bytes and unsafe archive names rejected; lost log is refused on restart and cannot be repaired via --initialize |
| Single-node preservation | All 7 normal and sanitizer development lifecycle/crash tests passed |
| ASan/UBSan | Full 11-test cluster and 7-test development suites, plus codec/configuration/transaction regressions |

The dedicated four-process test runs **four storage members, three Raft voters,
one learner**. Actual quorum is **two voters**. It stops the learner, confirms
continued writes, stops the elected voter/leader, confirms continued writes with
two surviving voters, then restarts/catches up both stopped processes. There is
no claim that four storage nodes require four voters or alter 4+2 EC guarantees.

## Limits and stop boundary

Production remains blocked. Dynamic membership, forwarding, full legacy namespace/
SQL/session/token/lease routing, snapshots/checkpoints, log compaction, migration
and version reclamation remain unsupported/deferred. Retain all Raft history and
transaction receipts. Cluster-test's new preface requires matching peers; no
mixed-version multi-node deployment is provided. The preface binds compatibility;
it is not TLS authentication or production network hardening.

Every current storage process has an explicit Raft role; pure storage-only processes
outside the Raft member list are not introduced. The tested deployment is multiple
independent processes on one physical loopback host. Deadlines report unknown
outcome and an outstanding native request may retain capacity until callback or
shutdown. Incomplete initialization/corrupt stores need operator review, never
automatic deletion, migration or genesis reinstallation. No external service
supervisor policy or destructive media/power-failure guarantee is claimed.

Single-node development remains supported with its accepted v1 stores and the same
transaction/recovery implementation. No simulated path is accessible. All 28
pre-existing uncommitted files remain byte-for-byte intact; no unrelated source
was changed. Stop after Commit 5 for review before Commit 6.
