# Guard configuration — Stage 0

Development is a permanent supported operating mode. All modes will share the
same durable Raft state machine, RocksDB transactions and recovery. Their primary
difference is permitted topology.

Configuration resolution and validation are shared across all modes.
`--check-config` validates without opening, initializing or modifying storage.
Explicit development mode now supports real durable single-member Raft startup
and recovery; `--initialize` creates only fresh isolated stores. See
[REAL_RAFT.md](REAL_RAFT.md) for the enabled interfaces and recovery requirements.
Cluster-test runtime is enabled by Stage 0 Commit 5 with an explicit shared genesis
manifest; production remains gated. See [CLUSTER_TEST.md](CLUSTER_TEST.md).

## Selection and precedence

```sh
make -C hive/guard
hive/guard/hive_guard --help
hive/guard/hive_guard --config=/absolute/path/node.json.conf --check-config
```

Settings resolve from CLI, then environment, then the existing JSON configuration,
then compiled defaults. Higher-priority selected values override lower-priority
values; an invalid selected value is an error, not a reason to fall back. JSON
syntax errors and duplicate JSON keys are always errors. Duplicate CLI settings
and contradictory `node_id`/`storage_node_id` aliases are errors.

The default file is `/etc/hivefs/node.json.conf`. `HIVEFS_CONFIG` selects another
file, and `--config=/absolute/path` overrides that selection. An explicitly selected
missing file is an error. A missing default file permits complete environment/CLI
configuration; it never supplies identities or switches to development.

The file remains JSON: use `"mode": "development"`, not INI syntax. Existing
bootstrap fields and file updates remain supported. Guard and bootstrap use the
same bounded JSON reader, which preserves exact unsigned 64-bit integers, checks
field widths, decodes escaped strings, and rejects duplicate keys and malformed
UTF-8. Limits are 64 KiB, 4,096 JSON values, and 16 nested levels.

| JSON field | Environment | CLI option |
| --- | --- | --- |
| `cluster_manifest` | `HIVEFS_CLUSTER_MANIFEST` | `--cluster-manifest` |
| `raft_bind_address` | `HIVEFS_RAFT_BIND_ADDRESS` | `--raft-bind-address` |
| `raft_request_timeout_ms` | `HIVEFS_RAFT_REQUEST_TIMEOUT_MS` | `--raft-request-timeout-ms` |
| `mode` | `HIVEFS_MODE` | `--mode` |
| `cluster_id` | `HIVEFS_CLUSTER_ID` | `--cluster-id` |
| `storage_node_id` (`node_id` alias) | `HIVEFS_NODE_ID` | `--node-id` |
| `min_nodes_req` | `HIVEFS_MIN_NODES` | `--min-nodes` |
| `storage_nodes` | `HIVEFS_STORAGE_NODES` | `--storage-nodes` |
| `raft_members` | `HIVEFS_RAFT_MEMBERS` | `--raft-members` |
| `data_dir` | `HIVEFS_DATA_DIR` | `--data-dir` |
| `kv_dir` | `HIVEFS_KV_DIR` | `--kv-dir` |
| `raft_dir` | `HIVEFS_RAFT_DIR` | `--raft-dir` |
| `wbl_dir` | `HIVEFS_WBL_DIR` | `--wbl-dir` |
| `mcl_dir` | `HIVEFS_MCL_DIR` | `--mcl-dir` |
| `snapshot_dir` | `HIVEFS_SNAPSHOT_DIR` | `--snapshot-dir` |
| `log_dir` | `HIVEFS_LOG_DIR` | `--log-dir` |
| `guard_socket` | `HIVEFS_GUARD_SOCKET` | `--guard-socket` |
| `listen_address` | `WRAP_LISTEN_ADDR` | `--listen-address` |
| `listen_port` | `WRAP_LISTEN_PORT` | `--listen-port` |
| `storage_node_client_connect_timeout_ms` | `WRAP_IDLE_TIMEOUT_MS` | `--idle-timeout-ms` |

CLI values use `--option=value`. Membership overrides are entire JSON arrays,
not merges. Partial member objects are rejected. Use files for readable membership
lists. Each list currently supports up to 64 members. Existing SQL authentication
configuration is unchanged; this commit does not remove MariaDB dependencies.

## Modes and membership

* `development`: exactly one storage member and one voting Raft member. Explicit
  selection and an isolated data directory outside `/hive` are required. The
  four-node production minimum does not apply.
* `cluster-test`: explicit membership with at least one voter; fewer than four
  storage nodes and multiple processes on one machine are permitted. Use distinct
  node IDs, data directories, Unix sockets, and guard/stripe/Raft ports. Three
  voters allow quorum testing with one unavailable voter; two voters require both.
* `production`: the compiled default. At least four storage members are required;
  `min_nodes_req` defaults to four, cannot be lowered below four, and may increase
  that requirement. Membership must include the local node and valid explicit
  Raft roles. No automatic single-member fallback is permitted.

Raft IDs identify configured storage members. Storage IDs remain nonzero 32-bit
IDs; cluster IDs remain nonzero 64-bit IDs. No identity is generated or truncated.
Raft member roles are `voter` (default) or `learner`. At least one voter is required;
the local member may be a learner outside development. Quorum is a majority of
voters, not a majority of all storage nodes. A configured quorum is not evidence
of running replication or achieved durability; validation output states this.

The current transports use numeric IPv4 addresses. Guard may bind `0.0.0.0`;
advertised addresses must be concrete. Each Raft endpoint must use its storage
member's address with a distinct port. Conflicting identities and endpoints,
zero capacities, out-of-range values and unknown member fields are rejected.

State directories must be absolute, normalized, mutually nonoverlapping paths.
The data root supplies defaults for `hive_kv`, `hive_guard_raft`, `hive_wbl`,
`hive_mcl`, `snapshots`, and `logs`. `/hive` retains the production defaults,
including `/run/hive_guard.sock`. Other roots derive `hive_guard.sock` below the
root. Non-production state directories must be outside `/hive`. These are lexical
checks: filesystem alias detection, exclusive ownership and persisted identity
validation belong to the storage-opening stage. Configuration checks do not probe
or create state directories, and do not certify physical failure domains.

Example single-node configuration:

```json
{
  "mode": "development",
  "cluster_id": 1001,
  "storage_node_id": 1,
  "data_dir": "/tmp/hivefs-dev-node1",
  "storage_nodes": [
    {
      "id": 1, "address": "127.0.0.1",
      "guard_port": 17070, "stripe_port": 17071,
      "capacity_bytes": 1099511627776
    }
  ],
  "raft_members": [
    {"id": 1, "address": "127.0.0.1:17072", "role": "voter"}
  ]
}
```

The installed template remains deliberately unconfigured: its empty membership
lists are rejected until actual membership and identities have been provisioned.

## Storage behavior and remaining gates

No EC algorithm, placement identifier or placement algorithm changes here. The
existing placer emits six fragments and reuses eligible nodes after assigning
distinct nodes first. One node can hold all six distinct fragment handles; there
is currently one shard per node. Existing fallback encoding uses six tagged full
replicas when EC is disabled or its backend is unavailable. Stored formats govern
decoding. This preserves a path for subsequent single-node storage integration.

Co-located fragments provide no protection from losing their shared node. Six
4+2 fragments across four nodes do not guarantee survival of any two node losses.
The production minimum remains four; six independent fragment locations give the
conventional two-location-loss tolerance. Neither mode selection nor successful
configuration validation claims production-equivalent data redundancy.

Configuration is copied into a read-only startup interface once; installation a
second time is rejected. Development startup now binds durable mode/cluster/node
identity to the store pair and verifies matching Raft history before readiness.
Legacy populated stores and mismatched/incomplete state are refused. No migration,
automatic reinitialization or membership reconfiguration has been added.

## Stage 0 Commit 4 runtime

Explicit development mode now starts real single-member libraft with durable
RocksDB transactions. See [REAL_RAFT.md](REAL_RAFT.md) for initialization,
identity binding, recovery, the limited control socket and blocked legacy
endpoints. Cluster-test runtime is now supported with Commit 5
[shared preparation and recovery](CLUSTER_TEST.md); production remains unavailable;
`--check-config` remains read-only in every mode.

## Stage 0 acceptance boundary

Production remains the safe default and requires at least four configured storage
members. Storage and Raft membership are separate lists: four storage members may
use three voters and one learner (quorum two voters), or another explicitly validated
Raft configuration. Each running guard currently needs a Raft role; this does not
introduce a pure storage-only daemon. No mode/array size implies physical 4+2 failure
tolerance. Production normal startup and --initialize still refuse before touching
configured stores or starting listeners.

`--check-config` validates structure, identities, roles, endpoint conflicts and path
relationships. Actual store bindings, permissions, immutable manifest contents and
recoverable histories are checked by the enabled development/cluster-test runtime;
a successful structural check is not a production deployment certificate.

The local control socket now has a lifetime owner-only empty `.owner.lock` sidecar
in its canonical parent directory. Keep this file in place; never unlink a lock file
of a running guard. It is not authoritative metadata and carries no protocol/schema
version. A live listener, conflicting owner, nonempty/untrusted lock file or invalid
socket endpoint is refused rather than replaced. Ordinary restart can reuse its empty
unlocked sidecar and remove a confirmed stale socket.

The consolidated entry point is `make -C hive/guard test-stage0`, with
`SANITIZE=1` for ASan/UBSan. See [STAGE0_ARCHITECTURE.md](STAGE0_ARCHITECTURE.md),
[STAGE0_VERIFICATION.md](STAGE0_VERIFICATION.md) and
[PRODUCTION_READINESS.md](PRODUCTION_READINESS.md) for the current boundary.
