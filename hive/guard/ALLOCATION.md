# Persistent allocation preparation (Stage 0 Commit 8)

S1-7A current lifecycle/removal/replacement contract is in
[FILESYSTEM_LIFECYCLE.md](FILESYSTEM_LIFECYCLE.md): active HGFR v1 bytes are preserved,
retained INODE values use explicit v2, peers HGRP v10 and exported checkpoints HGRS v7.
Private unlink/rmdir and explicit replacement retain objects forever; no resurrection,
reclamation or production activation. Historical stage/version descriptions below
remain their original context.

Current S1-6A private link/non-overwriting rename is documented in
[FILESYSTEM_NAMESPACE_MUTATIONS.md](FILESYSTEM_NAMESPACE_MUTATIONS.md). HGRP v9/HGRS v6
are current; prior version/scope descriptions below refer to their original stage.
Existing command/record bytes stay unchanged. Replacement, unlink/lifecycle and production remain disabled.


Current S1-4B adds private symlink/FIFO/device metadata and permitted attribute updates:
[FILESYSTEM_SPECIAL_OBJECTS.md](FILESYSTEM_SPECIAL_OBJECTS.md) and
[FILESYSTEM_ATTRIBUTES.md](FILESYSTEM_ATTRIBUTES.md). HGRP v8/HGRS v5 are current;
earlier version/scope statements below describe their original stage. Ordinary
record/opcode-58 bytes stay unchanged. Production and later namespace mutations remain disabled.


Current S1-4A: [FILESYSTEM_CREATION.md](FILESYSTEM_CREATION.md) enables private empty-file
and ordinary-directory creation. HGRP v7 / HGRS v4 are current; supported old checkpoint
reads remain. Historical versions below describe their stage. Production, unsupported
mutations, client integration and migration remain disabled.


Current S1-3A compatibility is **HGRP v6 / HGRS v3**. Explicit administrative
bootstrap and independent volume/root creation use new HGRC opcodes 56/57; old
v1/v2 checkpoint reads are supported under the contracts below. Earlier stage
version numbers describe their original implementation. See
[FILESYSTEM_BOOTSTRAP.md](FILESYSTEM_BOOTSTRAP.md) for the current authoritative
creation, retained/compacted-history protection and coordinated upgrade procedure.

Current S1-2B compatibility is **HGRP v5 / HGRS v2**; old HGRS v1 is read-only
compatible without HGFS. Earlier version numbers below describe the original Stage 0
implementation. See [FILESYSTEM_GRAPH_VALIDATION.md](FILESYSTEM_GRAPH_VALIDATION.md)
for the coordinated upgrade, graph validation and downgrade boundary. No namespace
writer or production mode is enabled.

## Before-change inventory and reuse decisions

| Mechanism/source and callers | Owner, width and scope | Persistence/concurrency/recovery | Decision |
| --- | --- | --- | --- |
| hg_meta_txn_reserve_counter in hive_guard_txn.c; transaction/snapshot tests | Authoritative generic unsigned u64 named high-water reservation | Existing NUL HGTX v1 COUNTER/HGCT records; transaction mutex; atomic sync WAL batch, results/receipts, full-chain reopen and HGRS export/restore | Reuse; add typed names/policy validation, no replacement format |
| get_next_auto_increment_id in hive_guard_kv.c; no repository call sites found | Legacy database-global signed long long, effectively 63 positive bits; not volume scoped | next_id_counter decimal text; metadata mutex, caller durability options; only legacy/unmanaged database, refused in managed stores | Leave unchanged; no adoption/reset; migration needs ownership/high-water proof |
| Volume selection: hifs_superblock.c parse options; Hi-Command forwards supplied IDs; SQL volume_superblocks and metadata helpers consume them | Existing u64 supplied logical ID; volume 0 explicitly HIFS_VOLUME_CACHE_ID | Mount/cache and legacy backend records; no authoritative volume-creation allocator found | Prepare new cluster scope only; never infer that old external IDs are unused |
| hifs_alloc_disk_inode / hifs_new_inode; hifs_inode.c, hifs_superblock.c, mkcache.hifs.c | Client-local cache/VFS allocation, u32 persisted high-water in reserved superblock slot; cache capacity 65536 | Increment s_inode_cnt, cache inode bitmap/index and superblock writeback/reopen; no explicit global allocation lock in this function or backend/Raft serialization guarantee | Untouched; cannot serve as global or authoritative inode allocator |
| Legacy inode/dentry/object APIs in meta/KV, SQL and Hi-Command | Supplied volume/inode values and native/object references, not a complete allocator | Multiple legacy representations; managed direct-write fences | Leave disabled; no inode conversion or reinterpretation |
| hg_kv_alloc_estripe_id; fragment_allocate and EC/physical callers | Node-local u64 handle: stable node u32 plus monotonic local u32 | ea LE u32 record, allocation mutex, synchronous local reservation, ed/es collision checks, recovery from existing handle records | Preserve exactly; exclude from metadata snapshots/consensus |
| hifs_cache bitmap/FIFO/block allocations and tools cache initialization | Local cache blocks/inode slots; bounded image resource counters | Cache-local locking/bitmaps/superblock; no replicated logical identity | Untouched |
| hifs_meta_make_* identity helpers, hifs_dedupe/EC hashes and placement | Metadata object/content/placement hashes, not monotonic allocation | Existing hash/object rules | Not allocation counters; unchanged |

Reserved inode definitions are in linux_lkm/hifs_shared_defs.h: 1..9 name special
inodes, root is 11, 10 is not an available allocated value. Reserve 0..11 in the new
inode allocation policy. Preserve root 11 for a future explicit root-creation contract.
Volume 0 denotes the client cache; reserve it. No other reserved volume constant or
backend allocation owner was found. Existing supplied volume IDs are not automatically
adopted, checked off, or migrated by these new namespaces.

## Ownership, interfaces and persistent representation

`hive_guard_allocation.c/.h` owns typed logical scope/name policy, transactional
reservation staging and result encoding. It calls the existing generic counter API;
it has no commit, database, locking, clock, randomness or consensus implementation.
`hg_allocation_reserve(tx, scope, count, range)` stages a reservation in the caller's
transaction. `range` is provisional until that complete transaction commits. A future
create operation must stage inode, dentry, parents/references, result and allocation
in that same transaction, never reserve through a separate public allocation RPC.
Negative errors require abort/fail-stop; positive counter conflicts are deterministic
transaction outcomes. The existing engine serializes checks/writes and discards every
staged write if a later business precondition fails.

Typed counter names are exactly 24 bytes:

| Offset | Bytes | Field |
| --- | --- | --- |
| 0 | 4 | HGAC |
| 4 | 2 | BE schema u16=1 |
| 6 | 1 | Type: 1 volume, 2 inode |
| 7 | 1 | Reserved, zero |
| 8 | 8 | BE cluster ID, nonzero |
| 16 | 8 | BE originating volume: zero for volume allocator, nonzero for inode allocator |

Existing key: `NUL HGTX + version:u8=1 + type:u8=4 + name_length:u16 BE + name`.
Thus new typed counter keys are 33 bytes. Existing HGCT v1 values remain exactly
32 bytes: `HGCT + version:u16 BE=1 + reserved:u16 BE=0 + minimum:u64 BE +
maximum:u64 BE + last_reserved:u64 BE`. No new counter value format or database is
introduced. Generic pre-existing non-HGAC counter names stay opaque/compatible.
HGAC is reserved: malformed shape/version/kind/cluster/origin or incorrect bounds
reject rather than being interpreted as an unrelated generic counter.

The volume counter is scoped to the configured cluster, not a storage node. The inode
counter is scoped to `(cluster_id, origin_volume_id)`. Different originating volumes
have independent counters and may allocate the same numeric inode ID. The future
logical identity is `(origin_volume_id, inode_id)`, independently of local VFS IDs
and 256-bit CAS IDs. No additional inode UUID layer is introduced.

A scope does **not** establish that a volume exists, import a legacy volume, or grant
access to it. No existing inode/volume records are created or converted. Future
namespace integration must validate the volume's authoritative existence, ownership
and state in the same metadata transaction. Existing external/SQL/cache IDs cannot
be assumed unused merely because a new counter record is absent.

Cluster-scoped volume allocation guarantees uniqueness only within its governed
allocation domain. Independent clusters can allocate the same numeric volume ID.
Federation/global-tree import/export needs an explicit volume-ownership/migration
contract before treating those composites as globally unique across independent
clusters. This commit does not change cluster or volume identity allocation domains.

## Initial, reserved and exhaustion semantics

- Volume IDs: reserve 0 (local cache); allocate from 1 through UINT64_MAX.
- Inode IDs: reserve 0..11, including root 11; allocate from 12 through UINT64_MAX.
  This reserves room for existing special inode conventions without creating them.
- An absent counter has conceptual high-water `minimum - 1`. No initialized-zero
  HGCT record is written; the first successful reservation creates the counter.
- A range requests an explicit positive u64 count. It consumes one contiguous inclusive
  interval `[first, first + (count - 1)]`, bounded by remaining namespace capacity.
  It does not allocate a metadata object or one record per identifier. Even very large
  numeric reservations require one counter update and a bounded result.
- The counter stores the last reserved ID, never the next ID. No wraparound, decrement,
  deletion-driven reuse, free list, partial range grant or automatic reset is allowed.
- Exhaustion is durable outcome HG_META_COUNTER_EXHAUSTED=4; it advances no counter.
  Policy mismatch is outcome 5. Conflicting reuse of an allocation request is outcome 6.
- Staged reservations are discarded with all related writes on abort, failed
  preconditions or business conflict. Successfully reserved ranges are never reclaimed.

## Real Raft command, replay and testing boundary

New internal HGRC v1 opcode **55 RESERVE_IDS_INTERNAL** has explicit payload:

```text
request_length: u16 BE (1..128), request bytes
cluster_id: u64 BE
kind: u8 (1 volume, 2 inode)
origin_volume_id: u64 BE (0 only for volume allocation)
count: u64 BE (nonzero)
```

Request scope is `ac + cluster_id:u64 BE`, shared across allocation types and volumes.
Reusing an ID with different kind/origin/count therefore conflicts. It is distinct
from the existing gs settings request domain. The canonical complete command is the
fingerprint source; no native C structure serialization is used. Integer values are
not narrowed to signed IDs or existing legacy inode fields.

Committed success result **HGAR v1**, 24 bytes: magic HGAR, BE version u16=1, reserved
u16=0, first:u64 BE, count:u64 BE. Results, idempotency, receipts, the actual Raft
position and the counter update persist together in the existing sync-WAL WriteBatch.
Only successful real Raft application releases success. Retries and replay return the
original range without incrementing again; timeouts/leadership loss mean unknown
outcome. Persistence errors retain the existing uncertain-engine/fail-stop/recovery
rules and cannot be reported as successful allocations.

Normal guard control endpoints expose **no logical allocation operation**. In
particular `allocation_fixture`, `allocate_inode`, `allocate_volume` and `reserve_ids`
return EOPNOTSUPP. Opcode 55 is an internal reservation substrate, not future inode
creation. Future namespace code must call the staging helper inside its complete
create command, not chain a public reservation and a separate create.

The separately linked allocation test guard wraps only administrative dispatch to
submit opcode 55 through `hg_consensus_submit`. It uses the identical production
codec, FSM, allocator, Raft library and RocksDB application. No staging logic, quorum
or replay is replaced. Representative inode/dentry-labelled opaque records are tested
directly against the real RocksDB transaction API to prove atomic composition and
failure rollback; they are not a new inode schema or a filesystem create RPC.

Administrative JSON dispatch is now in `hive_guard_control.c`, with its bounded
internal interface in `hive_guard_control_internal.h`. Unix framing/socket ownership,
node initialization and service lifecycle stay in `hive_guard_development.c`. This
small functional extraction supplies the test-only link boundary without embedding
allocation endpoints or mode-specific semantics in the normal daemon.

## Checkpoints, recovery and compatibility

Typed allocation counters use the existing replicated COUNTER control records, so
Commit 7's HGRS snapshot/store implementation exports and restores them. Shared
transaction validation checks HGCT schema and typed name/policy; checkpoint validation
also checks the name's cluster against the snapshot. Startup validates typed counter
scopes against the configured cluster before starting Raft. Snapshot installation
requires every existing counter to be present with identical bounds and an equal or
higher high-water mark, in addition to committed receipt-prefix checks. No counter
rollback is permitted by a resealed snapshot or history compaction. Recovery that
keeps a RocksDB state ahead of its checkpoint also requires every checkpoint counter
to have equal policy and an equal or greater local high-water; receipt-prefix matching
alone cannot certify a counter value.

Idempotency/results/receipts remain in checkpoints indefinitely. A lagging follower
receives the same counter and original results, replays retained commands safely,
and continues above the reserved high-water. Physical ea/ed counters/bytes stay local,
excluded and untouched; no separate allocation checkpoint or physical protocol is added.

Peers now require **HGRP v4**: earlier peers cannot apply opcode 55 or enforce its
scope policy. Upgrade all members together using the same stores, bindings and group
manifest; restart without initialization/preparation. Existing HGCT, HGTR, HGAP, HGRC
and HGRS schemas/old opcode layouts are unchanged. Once new commands are committed,
old executables are unsupported. Incompatible v1/v2/v3 peers are explicitly tested.

`next_id_counter` and legacy inode/SQL/native records remain unchanged/unadopted.
Migration must inventory all occupied/reserved IDs, prove a safe high-water above
existing identities and outstanding reservations, preserve aliases/origin relationships
and prevent mixed-format writes. It needs separate approval. This preparation is not
permission to reset or adopt a populated store, discover IDs by scanning guesses,
truncate them, or convert existing client-local allocations.

## Verification and production-readiness backlog

```sh
make -C hive/guard test-allocation
SANITIZE=1 bash hive/guard/tests/run_allocation_tests.sh
make -C hive/guard test-config test-raft-codec test-metadata-txn
make -C hive/guard test-raft-integration test-cluster test-metadata-routing test-snapshots
bash hive/guard/tests/run_erasure_code_tests.sh
```

Use isolated databases and real independent Raft processes. The test-only interface
is never linked into the normal guard. Production startup, namespaces, content
publication, SQL ownership adoption, dynamic membership, filesystem snapshots and
physical/version reclamation remain disabled.

Outstanding checkpoint production-readiness requirements (unchanged from Commit 7):

- 32 MiB snapshot limit.
- 131072-record snapshot limit.
- Indefinite receipt and idempotency history retention.
- Synchronous export on the Raft event loop.
- Installed libraft's complete-buffer snapshot interface.
- Bounded-memory snapshot transfer and installation design/scalability work.

No validation is weakened or limit raised for this commit. Namespace/object ownership,
atomic root/volume creation, legacy ID adoption, cross-cluster volume uniqueness and
allocator authorization remain future contracts. Existing VFS/Hi-Command and inode/
directory formats, CAS, EC, placement and physical allocation are unchanged.

## S1-4A atomic consumption

Ordinary creation reserves one existing inode-scope ID within its complete namespace
transaction. No public reservation RPC/separate commit exists. Consumed gaps/u64 bounds
and root/volume policy remain unchanged. See [FILESYSTEM_CREATION.md](FILESYSTEM_CREATION.md).
