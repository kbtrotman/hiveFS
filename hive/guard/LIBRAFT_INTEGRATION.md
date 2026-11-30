# HiveFS integration with libraft 0.22.1

Acceptance reviews the existing adapter, not a new consensus implementation. Current
repository runtime bytes are identical to accepted S1-7A `2edaf112`. Installed
libraft 0.22.1, libuv 1.48.0 and RocksDB 8.9.1 are prebuilt shared libraries; evidence
records their resolved paths and SHA-256 hashes. Sanitizers cover repository code,
not those installed libraries. Future libraft, libuv or storage-backend upgrades
require explicit requalification of every safeguard below, including real persistence,
network, shutdown, restart, snapshot-transfer and error tests. Version strings alone
do not establish equivalence of behavior.

## Local durable-prefix obligation

HiveFS requires `actual application index <= committed index` and
`actual application index <= backend-confirmed last_stored`, with a nonzero actual term.
The existing FSM check in hive_guard_consensus.c independently fail-stops with exit74
before success if either condition fails. Metadata is applied with those actual Raft
positions, never an invented counter or a barrier substituted for a metadata command.
RocksDB uncertainty also fail-stops; command history remains for verified recovery.

The official [v0.22.1 replication implementation](https://github.com/cowsql/raft/blob/9edb176a7924ce2b943cb56552366dc4b5a1a6b7/src/replication.c)
schedules local persistence and follower replication concurrently. Local completion
updates `last_stored` and the leader's own match index. Two other voters can nevertheless
form a valid majority before that callback. This is a real Raft majority; it does not
satisfy HiveFS's additional local recoverability precondition yet. Applying immediately
then correctly trips the independent FSM check. Delaying the installed libuv worker's
real completion delivery reproduces this with actual accepted S1-6A executables.
No synthetic acknowledgments or replacement consensus model are used.

## Receive safeguards and ownership

| Guard / actual adapter condition | Rationale and native continuation |
| --- | --- |
| Leader acknowledgment deferral: AppendEntriesResult while currently leader, term exactly current term, `rejected==0`, hint `last_log_index > last_stored` | Return without forwarding this scalar hint. No queued request or payload ownership. Native heartbeat/replication retry supplies a fresh acknowledgment after local completion. Local completion still goes through libraft. No ack, term, match index, vote, quorum or committed position is fabricated. |
| Follower AppendEntries commit hint limited to local `last_stored` | Prevent the library from applying above the backend-confirmed local prefix. Entries/persistence still flow normally; later native traffic carries the commit hint again. This earlier guard remains independent of the leader-result guard. |
| Snapshot receive overlap with capture/install: release and drop | Version-pinned protection for pending-capture/install buffer lifecycle in this library; real leader retries. No application snapshot transport, membership decision or synthetic installation is substituted. |
| Independent FSM actual-position check and persistent local HGAF diagnostics | Failure remains observable even if a receive guard is ineffective. Invalid position is never acknowledged as a successful mutation. Reads do not write position-zero mutation diagnostics. |
| Snapshot decode/configuration/graph/prefix/receipt/counter/retained-record checks; durable callback ownership | Native libraft persists complete configuration/checkpoint before acknowledged install/compaction. Atomic sync-WAL application and startup final-graph checks prevent incomplete authoritative state. Unknown/corrupt/missing required history refuses recovery. |

Only successful **current-term** acknowledgment hints are deferred. Higher-term results
are forwarded to native term handling and can force leadership loss; rejection results
are forwarded for native backtracking. Lower-term results are also left to libraft.
The [native receive handler](https://github.com/cowsql/raft/blob/9edb176a7924ce2b943cb56552366dc4b5a1a6b7/src/recv_append_entries_result.c)
performs matching-term checks before replication update. Native
[progress handling](https://github.com/cowsql/raft/blob/9edb176a7924ce2b943cb56552366dc4b5a1a6b7/src/progress.c)
and heartbeats retry; rejection backtracking remains intact. Follower completion replies
report the durable matched prefix. Local completion and any subsequent acknowledgments
therefore permit progress when storage, network and a quorum are available.

Dropping a hint also drops that contact/progress observation. Repeated storage stalls
can delay commits, trigger elections or cause client deadlines. The guard supplies no
bounded-latency or unconditional liveness promise under indefinitely stalled storage.
There is no retry queue that grows with delay. With eventual local completion and
continued native traffic, the tests demonstrate repeated-delay progress, a held completion
across leader change, same-request retry, quorum loss, healing and restart. No stable
leader is promised while storage remains slower than election/deadline expectations.
Production tail-latency and overload qualification remains outstanding.

The installed backend's worker-completion path is correlated with
[uv_writer.c](https://github.com/cowsql/raft/blob/9edb176a7924ce2b943cb56552366dc4b5a1a6b7/src/uv_writer.c)
and [legacy.c](https://github.com/cowsql/raft/blob/9edb176a7924ce2b943cb56552366dc4b5a1a6b7/src/legacy.c).
Evidence contains the immutable upstream revision, installed artifact hashes/symbols
and actual fault observations. This is not a claim of reproducibly rebuilding the
installed distribution byte-for-byte from that tag.

## Reproducible qualification

`test-stage1` includes `consensus-ordering`. Its comparison builds exact accepted
`fc47dd5cf3bb535d0ebab0f549354bde68c9b7be` runtime objects, linking only current test
observability/I/O wrappers. All comparison peers run that older version. A350ms real
worker-completion delay must produce exit74 with committed index above stored and no
successful apply. The current test repeats eight 175 ms delays, then holds a 1000 ms local
completion while isolating the leader, electing another, retrying the same request,
refusing minority writes, healing and restarting from the same stores. Actual event
positions must retain `stored >= applying index` and acknowledgment deferral is observed.
Numeric delays are test-wrapper inputs (10..2000ms); existing plain delay retains150ms.
No production fault switch or runtime guard is added by acceptance.

The complete Stage 0/Stage 1 runs also exercise native replication rejections, follower
commit hints, snapshot overlap, real network cuts, uncertain writes, process kills,
shutdown, full-history replay, learner/voter checkpoint installation and recovery.
Higher-term/rejection exclusion is verified from the exact receive predicate in context;
tests do not claim exhaustive model checking of libraft or every possible schedule.

Raft checkpoints do not implement user filesystem snapshots or retention. Native Raft
artifacts belong to raft_dir; SQL artifact helpers and physical byte transfer remain
separate, fenced responsibilities. No redundant checkpoint mirror or second persistence
owner is introduced. See [PROTOCOL_FORMAT_REGISTRY.md](PROTOCOL_FORMAT_REGISTRY.md),
[CHECKPOINTS.md](CHECKPOINTS.md) and [PRODUCTION_READINESS.md](PRODUCTION_READINESS.md).
