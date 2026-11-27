# Stage 0 metadata infrastructure baseline

This document describes implemented infrastructure through Commit 9. It is **not
production filesystem activation**. Production runtime and incomplete filesystem
operations remain blocked. Historical COMMITn_RESULTS files record their stage's
boundary; this document and the linked subsystem documents describe the current one.

## Operating modes and configuration

| Mode | Topology/configuration | Runtime status |
| --- | --- | --- |
| development | Exactly one storage member and one voting Raft member; explicit isolated stores | Supported permanent mode: real libraft, sync RocksDB, checkpoints and restart |
| cluster-test | Explicit shared genesis/manifest, independent node state/endpoints; loopback permitted | Supported real multi-process consensus, including three voters plus one learner |
| production | Safe default; at least four configured storage members and min_nodes_req satisfied; explicit valid identities/membership/paths | Configuration validation only; runtime refuses before store creation/open or listeners |

Precedence is CLI > environment > JSON file > safe defaults. Invalid selected
values, duplicate CLI/JSON keys, numeric overflows, missing identities, contradictory
aliases, conflicting endpoints and overlapping state paths reject. See
[CONFIGURATION.md](CONFIGURATION.md). `--check-config` validates configuration
structure/topology/path syntax without opening stores. It does not certify hardware,
existing file ownership, store contents or deployment readiness. Enabled runtime
separately validates actual directories, bindings, cluster manifest and recovery.
The same underlying codec, transaction engine, allocator, Raft adapter and recovery
code serves both enabled modes; production adds a gate, not a weaker metadata engine.

## Authoritative ownership and command lifecycle

Authoritative enabled metadata lives in each member's existing RocksDB database and
is changed through the real replicated Raft FSM. Currently this consists of guard-admin
gs/HGSV settings and internal typed reservation counters with request/result/receipt
controls. This is separate from SQL settings or legacy filesystem ownership.

```mermaid
flowchart LR
  A[Validated supported request] --> B[Canonical HGRC command]
  B --> C[Real Raft majority commit]
  C --> D[Deterministic FSM: actual term/index]
  D --> E[One synchronous WAL-backed RocksDB batch]
  E --> F[Successful Raft apply callback]
  F --> G[Durable result response]
  H[Internal reservation caller] --> B
  P[Node-local fragment service] --> Q[Local ed bytes and ea counter]
```

The normal admin control socket supports setting_put and settings_txn. The latter
stages up to four conditional put/delete edits atomically. Allocation command 55 has
no normal daemon RPC; the separately linked test bridge exposes it only for tests.
Future inode creation must compose counter reservation with all namespace writes in
one transaction, rather than calling a public reserve-then-create sequence.

HGRC decoding is bounded, explicit and independent of C layout; decoding never
mutates metadata. Supported commands carry all deterministic inputs. There is no
clock/random/SQL/network work inside metadata staging. Unsupported committed commands
fail closed. No simulated leader, quorum, in-memory commit fallback or alternate
mode-specific state machine is reachable. See [RAFT_COMMAND_FORMAT.md](RAFT_COMMAND_FORMAT.md),
[METADATA_ROUTING.md](METADATA_ROUTING.md) and [ALLOCATION.md](ALLOCATION.md).

## Atomic transactions and idempotency

Transaction application holds the existing metadata mutex across reads, preconditions
and staging. One synchronous, WAL-enabled WriteBatch includes related edits, counters,
canonical-operation fingerprint, deterministic result, request identity, entry receipt
and the actual applied Raft position. Configuration/barrier gaps are allowed; no
synthetic mutation index is generated. A provisional staged allocation is not a
successful reservation until that complete transaction is durable.

Persistent request identities return original results on retry. Different contents
with the same identity conflict. Business conflicts are committed deterministic
outcomes with no staged metadata/counter changes; status=0 alone does not indicate
business success, so inspect outcome too. Original request, result and every receipt
remain indefinitely. See [METADATA_TRANSACTIONS.md](METADATA_TRANSACTIONS.md).

## Consensus, reads, failure and recovery

Single-member development elects normally. Cluster initialization prepares one actual
libraft genesis, distributes one immutable manifest and explicitly initializes empty
members. Ordinary restart never bootstraps, adopts a lost identity, changes membership
or recreates a missing database. Readiness requires verified durable recovery; leader
readiness also requires its current-term committed barrier. A cached ready/leader
sample does not prove a current quorum. Each authoritative read uses a real barrier;
follower requests return not-leader/EAGAIN with the known leader when available.
Local reads/digests are expressly diagnostic and potentially stale.

Only libraft's actual committed application can acknowledge metadata mutation. A
storage error is not converted to business success or assumed rollback. An uncertain
RocksDB outcome quarantines the handle and fail-stops before a success callback;
restart verifies receipts and retained history/checkpoint before replay. Committed
commands remain recoverable even if initial application failed. Local HGAF diagnostics
and exit 74 make repeated failures visible; no supervisor policy or automatic store
repair is installed. See [REAL_RAFT.md](REAL_RAFT.md) and [CLUSTER_TEST.md](CLUSTER_TEST.md).

## Checkpoints and allocation

Raft checkpoints pin a consistent RocksDB sequence, include only classified replicated
records, validate term/index/group/membership and persist through libraft's native
snapshot lifecycle before eligible history is reclaimed. Installation replaces only
replicated records in one sync-WAL batch. Existing committed receipt prefixes and
monotonic counter policies/high-water marks must be preserved. An ahead-of-checkpoint
local state is verified, not rolled back. Missing/corrupt/irreconcilable recovery
artifacts refuse startup. Node-specific files, fragments, ea counters and journals
are excluded. Checkpoints are not user-visible filesystem snapshots or old SQL dumps.
See [CHECKPOINTS.md](CHECKPOINTS.md).

Typed counters are cluster-volume and originating-volume-inode scopes. Volume 0 and
inodes 0..11 remain reserved; first reservations are 1 and 12 respectively, with
unsigned 64-bit high-water and exhaustion checks. The future inode identity is
(origin_volume_id:u64, inode_id:u64), independent of local VFS u64 IDs and 256-bit
CAS IDs. No independent persistent inode UUID layer is added. Existing inode structures
are unconverted. Cluster-local volume uniqueness is not cross-cluster uniqueness;
imports/exports need an explicit ownership contract. See [ALLOCATION.md](ALLOCATION.md).

## Physical storage, SQL and endpoint ownership

Physical fragment bytes (ed) and local allocation counters (ea) use the existing
node-local path, not metadata consensus. A physical send is not a durable receiver
acknowledgment or permission to publish a CAS reference. The metadata/namespace
publication paths remain fenced, and retained physical bytes are not automatically
reclaimed after failed/unknown outcomes. Local fragments are not copied through
checkpoint transfer.

The managed guard disables legacy C SQL connections/execution and side-effect helpers
before starting services. Managed direct legacy RocksDB writes reject. MCL/WBL
publication is not an authoritative commit mechanism. Independent provisioning,
Django/ORM/admin and DBA SQL operations remain outside this process fence and retain
unadopted ownership; SQL is not silently treated as an optional cache. The old SQL
snapshot transfer/restore mechanism remains disabled. The full ownership/write-path
accounting is [MUTATION_INVENTORY.md](MUTATION_INVENTORY.md).

The Unix control listener is uid-restricted. Commit 9 adds a lifetime owner-only
sidecar flock for its canonical pathname, probes older live filesystem sockets before stale
cleanup, and unlinks only its own bound inode during shutdown. Concurrent guards or
symlinked-parent aliases cannot replace another current guard's live endpoint. The
empty sidecar is local operational state, not a persistent identity, metadata record,
distributed lock or protocol change. It remains in place so the locked inode cannot
be replaced by a second managed guard.
Native Raft/data transports are still unauthenticated test-network interfaces.

## Enabled and disabled interfaces

| Interface | Current contract |
| --- | --- |
| --help / --check-config | Read-only command/configuration inspection |
| --prepare-cluster | Cluster-test only; create one new manifest from real pristine bootstrap, refuses an existing destination |
| --initialize | Explicit fresh-store initialization only; no adoption/migration |
| raft_status | Cached observational leader/positions/quorum/failure/checkpoint diagnostics |
| setting_put / settings_txn | Leader-only guard-admin settings; quorum commit and durable application; inspect outcome |
| setting_get | Leader/barrier-backed authoritative settings read |
| setting_get_local / metadata_digest | Explicit potentially stale local diagnostics |
| raft_checkpoint | Leader barrier and checkpoint request; poll snapshot_index for durable completion |
| fragment_allocate / data-only stripe TCP | Node-local physical testing/storage, no logical inode allocation or metadata publication |
| RESERVE_IDS_INTERNAL (55) | Internal real-FSM reservation substrate; no normal control allocation endpoint |

Namespace/root/volume creation, inode/dentry mutation, rename/move/unlink/deletion,
content/manifests/CAS-reference publication, SQL adoption/projection/reconciliation,
distributed leases, sessions/tokens/cert issuance, dynamic membership, node adoption,
filesystem snapshots, version/physical reclamation and production runtime remain
explicitly unsupported. Legacy guard TCP metadata service is not started; the configured
guard client port is reserved. Unsupported control operations return EOPNOTSUPP;
legacy managed direct writes return their explicit read-only/unsupported errors.

## Source responsibility map

| Responsibility | Source / detailed documentation |
| --- | --- |
| Shared JSON and startup config | common/hive_common_config.c; hive_guard_config.c/.h; CONFIGURATION.md |
| Real consensus, proposals/reads, apply success and retained-log verification | hive_guard_consensus.c/.h; REAL_RAFT.md |
| Peer compatibility binding | hive_guard_raft_transport.c/.h; CLUSTER_TEST.md |
| Command wire format and stable opcodes | hive_guard_raft_codec.c/.h, hive_guard_raft_opcodes.def; RAFT_COMMAND_FORMAT.md |
| Transactions, controls, counters and managed RocksDB ownership | hive_guard_txn.c/.h, txn_internal.h, hive_guard_kv.c/internal.h; METADATA_TRANSACTIONS.md |
| Typed routing/dispositions | hive_guard_metadata.c/.h, hive_guard_mutations.def; MUTATION_INVENTORY.md |
| Administrative JSON / local control transport | hive_guard_control.c/internal.h; hive_guard_development.c |
| Snapshot record store / Raft lifecycle | hive_guard_snapshot_store.c/.h; hive_guard_raft_snapshot.c/.h; CHECKPOINTS.md |
| Logical allocation policy/staging | hive_guard_allocation.c/.h; ALLOCATION.md |
| Local fragment service/allocation/codec/placement | hive_guard_sn_tcp.c, hive_guard_kv.c, hive_guard_erasure_code.c, hive_guard_placement.c |
| SQL compatibility / fences | common/hive_common_sql_policy.c/.h, common_sql.c, guard_sql.c plus fenced legacy helper entry points |
| Initialization, stable bindings, membership and node recovery | hive_guard_development.c, hive_guard_cluster.c/.h; consensus load and snapshot modules |
| Disabled legacy filesystem/join/SQL snapshot scaffolding | hive_guard_meta.c, guard_mcl.c/wbl.c, guard_sock.c, guard_sql.c/sn_tcp.c; inventory/checkpoint audit |
| Consolidated acceptance | tests/run_stage0_tests.py, existing runners, new safeguards/reporting tests; STAGE0_VERIFICATION.md |

## Topology, compatibility and review boundary

Tested four-process topology is three voters plus one learner: quorum two voters,
so one voter may be lost; two lost voters stop commitment. Learner loss changes no
quorum. Storage membership is not voting membership, but each running guard currently
needs an explicit Raft role; a pure storage-only daemon is not introduced. Four storage
nodes do not imply four voters or guaranteed survival of two physical-node failures
under 4+2 EC. Portable codec regression is not production ISA-L or failure-domain
qualification.

Current peer compatibility is HGRP v4. New Stage 0 command/checkpoint support requires
all members upgraded together from older incompatible peers, retaining stores,
bindings and the same manifest. Restart without prepare/initialize. Commit 9 adds no
protocol or persisted-format version. [STAGE0_VERIFICATION.md](STAGE0_VERIFICATION.md)
lists formats and compatibility evidence. No existing production/legacy metadata is
automatically migrated. Production blockers are catalogued in
[PRODUCTION_READINESS.md](PRODUCTION_READINESS.md); the proposed next work is
[STAGE1_PLAN.md](STAGE1_PLAN.md). Neither document authorizes activation or Stage 1 work.
