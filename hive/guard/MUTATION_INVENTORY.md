# Commit 6 mutation inventory and routing decisions

Audit base: `ced9c9d4`. This classification was recorded **before converting any
mutation handler**. Authoritative (A), derived/reconstructable (D), ephemeral (E),
and node-local physical/operational (L) describe ownership, not storage technology.
SQL data is not assumed to be a cache. Decisions apply to the active managed guard;
separate provisioning and API-control-plane SQL ownership is explicitly listed below.

## Pre-conversion classification

| Path / entry point and caller | Records and current persistence | Class | Required atomic boundary / external effects | Existing command | Commit 6 decision |
| --- | --- | --- | --- | --- | --- |
| Guard control `setting_put` -> consensus | `gs` + cluster + key; HGSV values, transaction request/results/receipts/applied controls in RocksDB | A, guard-admin namespace only | Settings and controls together; no SQL/network/clock in apply | 53 | Keep and route through one typed handler; add bounded conditional multi-key put/delete using the same records |
| Legacy `hive_guard_apply_setting_update` / bootstrap update_setting / old setting TCP message | `hive_api.settings`; synchronous SQL update and optional guard broadcast | A control-plane policy plus L network/node settings | Typed ownership, cluster scope, all requested fields, policy activation and durable SQL reconciliation need agreement | 4; legacy API has no persistent request ID | Disabled. Do not reinterpret gs as this SQL table or silently drop SQL side effects |
| `handle_volume_inode_store` -> `hifs_volume_inode_store` -> meta/KV | `iw` native inode bytes plus separate `if` fingerprint rows; object path also defines `in`/`ip` | A | Inode, fingerprints, identity/object pointer, generation/content refs together | 2,7 | Disabled: no complete atomic contract or agreed relationship between numeric/native and object representations |
| `handle_volume_dentry_store` -> meta -> KV | `di(volume,inode)` and `dp(volume,parent,name_hash)` native dentry rows; separate `de` objects/pointers | A | Parent/child validation, name uniqueness, link count and both indexes together | 3 | Disabled: di permits only one dentry per inode; dp is also used for a different pointer value type |
| Namespace create/mkdir/root/symlink/hard-link | No complete authoritative backend operation; client LKM builds local inode/dentry/cache state | Client dirty cache L; committed namespace A | Inode + parent dentry + parents/counts + allocation + open/snapshot reachability | Partial 2/3/7; none for complete create | Disabled; do not invent an inode allocation/identity model or expose a raw KV batch |
| Rename/move/unlink/rmdir/inode deletion | Legacy proposed command structures, no complete enabled backend implementation | A | All parent/name aliases, inode link counts, generation and retained/open/snapshot references | 9 and 52 are distinct; 8 deletes block | Disabled; codec support is not implementation |
| `volume_super_set` / `root_dentry_put` -> meta/KV | `su`/`rd` native structs; `sb`/`vr`/`vp` object/pointer API exists separately | A | Super/root/inode/export/junction identity plus counts and root references | No complete existing volume/root transaction | Disabled: independent raw setters cannot establish valid root/namespace relationships |
| Immutable metadata objects and pointers | `sb`, `vr`, `de`, `in`, `vp`, `ip`, `dp`; raw native object structs | A | Object, lookup pointer, owning inode/volume root and reference lifetime | Partial 1/2/3 only | Disabled: raw ABI layouts and pointer/value aliasing require an agreed schema contract |
| `hifs_meta_map_begin/apply_delta/commit` | In-memory map-root table plus native MCL deltas; uses current time | A intent, incomplete persistence | Manifest/map publication + inode version/root + CAS refs + durable physical evidence | None for complete publication | Disabled; map_commit is not authoritative durable commit |
| `hive_mcl_segment_persist_metadata` | `mb`, `vb`, `ms`; local KV batch, stubbed cluster dispatch returning 0, audit submission | A publication mixed with L journal | Entire manifest/version/CAS/placement publication after durable fragments | 6 is audit, not content publication | Disabled at entry. Never treat its stubbed dispatch or audit as a successful metadata commit |
| `volume_block_put[_contig]` -> segmentation -> Raft put block | Landing/outbound files + `vb`,`h2s`,`el`,`if`, SQL stripe rows | A refs / L bytes | Physical success receipts precede atomic inode/manifest/version/dedupe refs and controls; retain orphan candidates on failure | 1 | Disabled: no end-to-end durable fragment acknowledgment or complete reference transaction |
| `hg_kv_apply_put_block` / fp_sync/replace / h2s | Native H2S refcount+IDs, VB mapping, stripe location and fingerprint records | A | Full dedupe/index/fingerprint update, not independent writes or blind reference increments | 1,7,8 | Managed direct writes remain fenced; standalone legacy format tests remain offline only |
| `hifs_store_block_to_stripe_locations` | SQL `block_stripe_locations`, per-stripe upsert/ref_count increment | A currently; not a proven projection | Must publish with content refs and prove physical persistence | 1 only partial | Disabled in guard. SQL declares BINARY(16), C supplies 32-byte hashes: separate hash/schema migration needed, no truncation fix here |
| Volume/inode allocation | `next_id_counter` legacy generic helper; future transactional counters; client local allocation | A allocation / client L IDs | Reservation + created object + result + idempotency/position | Counter support in transaction API, no complete allocation command | Disabled for authoritative inode/volume allocation; Commit 8 owns conversion |
| `fragment_allocate`, data-only stripe receive/fetch | Existing `ea(node)` counter and `ed(fragment_id)` bytes in each node's RocksDB | L physical | Counter reservation synchronous locally; current TCP sender has no durable receiver ACK; no metadata publication | Not replicated, intentionally | Retain local testing; never infer publication success. Keep orphan candidate bytes, do not reclaim on failed metadata |
| WBL write-intent/prepared/placement/fragment/commit/persist/reclaim marks | Native local append logs with segment and retry/cache state | L recovery intent; authoritative-looking commit marks not consensus | Local write/fsync ordering cannot replace Raft+KV publication | Indirect 1 and audit 6 calls | Keep journal primitives offline; disable legacy segmentation service/publish entry points in managed runtime |
| MCL append/replay/coalescer/map index | Native local append records, inode/dentry/volume/map deltas and memory indexes (some keys omit volume) | L journal/D cache, A intent until published | Replay must not publish local metadata or reclaim before authoritative commit | No complete command | Disable publish/coalescer as an authoritative route; retain records, no automatic replay migration |
| Lease make/renew/release and listener | In-memory lease table; wall-clock fallback and generated fencing token | Correctness-critical distributed ownership A, not a harmless E cache | Ownership/fencing/expiration across failover, deterministic times, durable generations | 31..33 | Disabled at public entry points and listener; codec validation does not make lease semantics safe |
| Session put/cleanup and old TCP hello/goodbye | Session IDs/table tied to a connection/process, historical fields carry timestamps | E until durable auth/revocation semantics are specified | Separate connection liveness from persistent authorization | 10,11 | Disabled old service; do not replicate connection state or claim persistent sessions |
| Tokens, host approval, node certificates | SQL host_tokens/host_auth and PKI paths, random/time inputs, certificate copy/network exchange | A security control plane; private keys L secrets | Issuance/use/revocation + proof/approval + durable audit; external delivery/certs not in FSM | 5,14,50,51 | Disabled guard mutation endpoints/helpers; no weakened authorization, no implicit optional SQL cache |
| Cluster/bootstrap join/node status/fence | SQL cluster/storage_nodes, node.json status, token/cert distribution, in-memory topology | A topology/security plus L setup progress | Real membership protocol plus persisted config/security identity; broadcasts/PKI separate | 12..22 | Dynamic changes disabled; current immutable shared manifest remains owner of live Raft membership |
| Rebalance add/remove/hotspot/stripe moves | Physical transfers plus direct SQL stripe-location UPDATE | A placement refs; L transfer bytes | Destination durability + atomic authoritative location switch + recovery/orphan record | Not a complete reconfiguration/move command | Disabled before transfer side effects in managed runtime; placement algorithm unchanged |
| Quota refresh/set/remove | SQL quota_settings read into mutable memory limits; no guarded durable usage reservation | SQL policy A; memory D | Agreed quota policy owner + counters/reservations tied to namespace writes | No complete command | Not activated as authoritative enforcement; no claim that volatile setters provide durable quotas |
| Stats/disk/hardware/volume usage | SQL samples, rollups, local counters/sysfs/proc reads | L observations/D summaries | No inode namespace transaction; no clocks or SQL in FSM | None necessary | Do not replicate; legacy guard SQL workers remain disabled while ordinary physical stats counters are local |
| Snapshot mark/take/create/restore, retention | SQL meta_snapshots, mysqldump/mysql subprocesses, native Raft snapshots | A retention/recovery manifest + L artifact bytes | Consistent KV/Raft checkpoint, reachability, restore validation | 30 only a mark | Disabled at API/command; Commit 7 owns checkpoints, no compaction/reclamation |
| Generic SQL sync/async helpers | Arbitrary SQL strings, async queue reports enqueue success before execution | Depends on caller; cannot safely infer A/D from SQL text | Typed ownership and durable outbox required before any derived projection can be enabled | No generic SQL command | Fence the entire managed guard SQL boundary, including independent connections; no generic query or raw KV RPC |

## SQL ownership inventory

All tables declared in `sql/make_hive.sql` are accounted for. Views inherit the
owner/classification of their base tables; being a view is not a write barrier.

| Tables / models | Current owner/class | Commit 6 handling and remaining work |
| --- | --- | --- |
| volume_superblocks, volume_root_dentries, volume_inodes, volume_dentries, volume_xattrs | Legacy filesystem SQL representation A; KV is also used by newer C reads/writes | No automatic adoption or optional-cache claim. Filesystem mutations remain disabled until schema/identity/atomicity and ownership are agreed |
| block_stripe_locations, shard_map | Existing content/placement A | No projection designation without complete RocksDB manifest/placement owner and durable physical receipts; 16-byte SQL hash mismatch is a separate blocker |
| cluster, storage_nodes, clients, host (referenced, no matching CREATE in this script) | Provisioning/topology/security A; some status columns L | Guard dynamic writes disabled. Explicit cluster manifest, not these SQL rows, defines live Raft membership |
| host_auth, host_tokens | Security A | Guard issuance/approval/revocation disabled; do not copy secrets to arbitrary replicated settings |
| quota_settings | Durable SQL policy A | Remains unadopted; cache load is D and cannot enforce transactional usage |
| meta_snapshots | Recovery/retention A | Disabled; no shell dump/restore or automatic adoption |
| volume_stats | D only if derived from a complete authoritative namespace; legacy input may be sole summary | Preserve rows; no claim of a currently implemented reconciliation worker |
| storage_node_stats, storage_node_fs_stats, storage_node_disk_stats, disk_status, hardware_status | L observations/D rollups | No replication requirement. Old sampling SQL paths not activated in managed guard |
| notifications, alerts, audit_entries | Operational workflow/audit A in their own SQL domain; generated telemetry payloads may be D | Not deleted or demoted to a cache; no supported filesystem audit projection is introduced |
| settings | Mixed authoritative security/filesystem/control policy, node-local network settings and UI choices | Existing SQL/API domain remains owner. Guard gs is a separate administrative KV domain and does not activate these settings. Ownership transfer/projection is disabled |
| ui_virtual_node, ui_host_map | UI organization/export mapping A control plane; unified-tree views derived from mixed sources | Preserve SQL records. GUI tree views are read-only endpoints, but admin/ORM access can still change tables outside guard; no cross-domain adoption |
| schedules, email_targets | Independent notification/control-plane A | Remain SQL; no reason to put delivery/email workflows inside the metadata FSM |
| Django accounts/roles/groups/membership/LDAP/SAML/MFA and tenant models | Independent SQL authentication/control plane A | Outside guard metadata transaction ownership. Do not silently replicate identities, change passwords/permissions or treat them as cache data |

`hive/gui/backend/settings/views.py` currently calls a bootstrap helper **per field**
and then independently `serializer.save()`; `_fetch_settings()` can create a SQL row
on read. This is not a durable Raft projection or an atomic batch. Do not route that
GUI to gs and pretend it is reconciled. It stays outside the enabled guard interface.
The database router allows writes to meta/default and Django admin may mutate SQL
models. Guard process fencing is not a database ACL or a claim to intercept a DBA,
standalone ORM process, or explicit installer. They cannot mutate the managed guard
KV and are not consulted as authority by its enabled operations.

`hive/bootstrap` creates/seeds SQL and writes node setup configuration via the shared
SQL helpers and its own mysql script runner. This is separate explicit provisioning,
not a runtime Raft writer or a migration into managed metadata. Its guard join/token/
setting forwarding targets remain unsupported. No provisioning path is re-enabled
as a way around the guard's immutable membership or authoritative write boundary.
`hicomm/hi_command_tcp.c` already rejects its legacy SQL insert stub; Linux cache,
local VFS inode allocation and tools are client-local staging, not backend authority.
Their formats and behavior are out of scope and untouched.

## Concrete blockers and deferred contracts

- `hg_kv_put_volume_dentry()` writes di then dp separately. The same dp prefix is
  used both for a native dentry and an object-ID pointer. The di key collapses all
  hard links of an inode. Hash collision checks cannot repair that representation.
- Inode store publishes iw before fingerprint synchronization; native ABI/padding,
  object-pointer relationships, volume scoping and reference lifetimes are not a
  complete create/update/delete protocol. Do not add a temporary inode-ID scheme.
- Map roots currently change in memory and append timestamped MCL records. MCL
  dispatch is a stub returning success; block metadata is written before that stub.
- TCP fragment send means bytes were sent, not that the receiver's WAL is synced.
  Keep all ed records/IDs for future candidate-orphan scanning; no failed namespace
  or publication request is permission to delete data. Safe publication needs
  versioned durable receipts/placement evidence and an agreed reachability model.
- SQL block hashes are BINARY(16) while C hashes are 32 bytes. No hash/placement
  format is changed here. SQL settings are not automatically cluster-scoped gs rows.
- Lease grants lack a durable fencing/expiration contract; sessions/security tokens
  need a distinct failover/revocation model. Snapshot/open-handle/version reachability
  is incomplete; last-link deletion and GC cannot be safely enabled.

## Chosen conversion boundary

The existing guard-owned gs/HGSV setting records are the only complete, standalone
record model currently enabled. Commit 6 centralizes their typed routing and adds
atomic conditional multi-key edits/deletes, so conflicting requests cannot race
precondition checks. Command 53 and its persisted data stay compatible; new bounded
versioned command 54 carries complete request identity and conditions explicitly.
No arbitrary-key transaction API is exposed. All filesystem namespace/content,
legacy SQL-policy, projection/reconciliation, session/lease/token, rebalance and
snapshot operations above remain explicitly disabled rather than gaining partial
or simulated success. Unsupported-operation tests apply to these deferred cases.

This is deliberately **not a functional namespace rollout**. The remaining work is
an explicit contract/schema/physical-ordering backlog, not a list of handlers merely
waiting to be switched on. A successful supported operation means actual Raft commit
and atomic durable application, never SQL queueing, native struct copying or an
unverified physical transfer.

## Implemented safeguards after classification

[METADATA_ROUTING.md](METADATA_ROUTING.md) documents the implemented boundary.
Opcode 54 is enabled only for typed guard-admin settings. All 35 opcodes have
explicit dispositions. SQL connection/execution and legacy side-effect entry points
are fenced in the managed guard; the MCL dispatch stub now explicitly returns
EOPNOTSUPP rather than its pre-audit zero. The original table records the paths as
found before these changes, not a claim that the old scaffold is now functional.

## Commit 8 preparation delta

[ALLOCATION.md](ALLOCATION.md) inventories existing allocators and adds typed HGAC
counter names in existing control records, with internal reservation opcode 55.
It enables no namespace/object creation or public allocation endpoint. The old
next_id_counter and all physical/VFS allocation remain unchanged. Every one of
the current 36 codec opcodes remains explicitly classified.

## Commit 9 integrated boundary audit

Rechecked against Commit 8 (`c06869b2`) and the consolidated acceptance suites.
The original tables above retain their before-conversion findings. Current sinks
and their reachable owners are summarized below; no namespace handler is activated.

| Persistence surface | Reachable owner / gate | Integrated verification |
| --- | --- | --- |
| Authoritative settings writes/deletes | Control -> typed metadata routing -> HGRC 53/54 -> real Raft -> transaction batch; no arbitrary-key RPC | Routing tests: conditional multi-key conflicts, failover and retry; Stage 0 response-order trace |
| Internal logical reservations | HGRC 55 -> same FSM -> typed staging + transaction controls; no normal allocation RPC | Allocation scope/exhaustion/replay/failover tests; normal endpoint refusal, including sanitizer-linked unwrapped guard |
| RocksDB managed transactions | Metadata mutex and sync WAL batch; request/result/receipt/applied-position together | Real DB transaction suite: preconditions, atomic representative inode+dentry, process interruption, uncertain writes |
| Snapshot replacement | Validated HGRS/outer Raft membership and receipt/counter-prefix checks -> single sync batch | Snapshot transfer/install/crash tests; allocation high-water rollback rejection and local physical preservation |
| Recovery/replay | Bound existing stores and native Raft history/checkpoints; no initialization on restart | Single-node/cluster/checkpoint recovery and missing/corrupt history refusal |
| Legacy KV setters and raw RocksDB sinks | Managed-store ownership fences; legacy helper use remains offline/unmanaged only | Mutation audit and linked direct-write fence tests; unchanged legacy record preservation |
| SQL connect/query/transaction and legacy helper effects | Guard installs SQL runtime fence before legacy services; typed authoritative FSM never consults SQL | Linked wrappers observe no SQL queries/connect/commit; external SQL tools are outside this fence |
| Old guard TCP, Unix legacy handlers and join/snapshot control | Old metadata server refuses startup; unsupported typed dispositions and data-only TCP control rejection | Routing/dispatch tests, unchanged digest for unsupported requests, historical transfer paths remain disabled |
| MCL/WBL/map/segmentation publication and reclamation | Legacy authoritative-looking publication/coalescer paths fenced; journal primitives remain local/offline | Mutation source audit and side-effect fence tests; no log marker is accepted as a Raft commit |
| Leases/sessions/tokens/certificates/rebalance | Unsupported public paths; no legacy worker activation | Explicit unsupported dispatch and direct helper fences; no simulated success |
| Physical fragment bytes and allocator | Node-local ed/ea writes only; data listener/fragment_allocate; no namespace/CAS publication | EC/placement/transport and cluster independence tests; diagnostic metadata digest unchanged by local allocation |
| Local bindings/manifest/failure diagnostic/socket ownership | Initialization/operations only, outside replicated KV; exclusive fresh creation and lifetime locks | Identity/topology/rebootstrap refusal; socket collision/alias/concurrent-claim tests; production populated-path sentinel |
| Test-only injection/allocation bridge | Separate linked binaries, not normal daemon switches/endpoints; real codec/FSM/Raft/KV unchanged | Normal endpoint rejection; real process fault and recovery tests, sanitizer variants |
| GUI/backend ORM, bootstrap installer, DBA SQL tools | Independent SQL/control-plane writers; not intercepted by guard policy and not authoritative for enabled gs/control records | Source ownership review only; no live external SQL migration/ACL qualification claimed |
| Hi-Command, Linux cache, tools | Client-local staging/cache interfaces; no backend authority conversion | Reviewed as external boundaries; untouched in Commit 9, outside this infrastructure acceptance run |

The socket audit found a real operational ownership bug: a second guard could unlink
the first guard's live same-UID Unix socket. Commit 9 adds an owner-only persistent
empty sidecar flock, canonical parent resolution, live-listener probing and inode-
checked cleanup. It is a local endpoint lock, not a new distributed metadata lock.
It never truncates/adopts nonempty or symlink/hard-linked lock files. Other mutation
classifications and persisted formats are unchanged. The tests establish managed
guard boundaries, not enforcement against arbitrary independent processes with DB
credentials or filesystem access.

See [STAGE0_ARCHITECTURE.md](STAGE0_ARCHITECTURE.md) for source responsibilities,
[STAGE0_VERIFICATION.md](STAGE0_VERIFICATION.md) for acceptance coverage and limits,
and [PRODUCTION_READINESS.md](PRODUCTION_READINESS.md) for remaining contracts.

## S1-3A authorized additions (earlier legacy classifications remain fenced)

| Command | Owner and route | Atomic boundary | Restrictions |
| --- | --- | --- | --- |
| FS_BOOTSTRAP (56) | Authoritative HGFS; uid-only administrative control -> real Raft -> hg_fs_volume_stage -> typed hg_meta_txn_fs_create | Typed volume reservation + governance VOLUME/root INODE/ANCHOR + HGVR result + request/receipt/actual applied position | Explicit uninitialized bootstrap only; no physical assignment or ordinary inode allocation |
| FS_CREATE_VOLUME (57) | Same authoritative typed route | Typed volume reservation + independent VOLUME/root INODE + result/controls | Requires anchor; leaves anchor unchanged and creates no attachment |

No arbitrary-key transaction API is exposed. Generic NUL/HGFS puts/gets/deletes
remain denied; the narrow internal typed API accepts only volume, reserved-root
inode and anchor records with absence checks. No additional raw RocksDB write owner
is introduced. No SQL/legacy inode, namespace/content publication or reclamation route
is enabled. Administrative permission is the existing private uid-owned Unix socket,
not production authorization. No caller supplies a volume identity or placement.

## S1-5A reads (no mutation reclassification)

Private fs_object_get/fs_volume_get/fs_anchor_get/fs_child_get/fs_dir_list dispatch
only typed metadata requests through hg_consensus_read_fs and the existing real
barrier, then one existing-store snapshot. No raw key/SQL/physical lookup or new
mutation opcode/write sink is introduced. All 38 HGRC dispositions and legacy fences
remain unchanged; reads do not advance durable metadata application or namespace state.

## S1-4A ordinary creation (FS_CREATE_OBJECT, 58)

Private fs_create -> real Raft -> hg_fs_create_stage -> hg_meta_txn_fs_create_child
owns empty regular/directory creation only. One sync transaction reserves the typed
origin-volume inode, creates inode/dentry/reverse alias and conditionally updates the
parent generation/count/times with result/request/receipt/actual applied position.
No generic typed overwrite, arbitrary NUL-key access, SQL or new raw write owner is
introduced. All legacy write, content, rename/link/unlink/attribute and physical
publication routes remain fenced. No caller selects a child ID or foreign origin.

## S1-4B special objects and attributes

FS_CREATE_SPECIAL (59) extends the existing shared create orchestration, preserving
FS_CREATE_OBJECT (58) bytes/replay. FS_SETATTR (60) changes only the selected permitted
attributes and checked inode generation/ctime through hg_meta_txn_fs_setattr. Neither
adds a raw write owner, SQL path or generic typed overwrite. Symlink readlink is a
leader/barrier typed read, not a mutation; extended control frames admit only special
create/readlink. Runtime devices/FIFO/socket use, traversal/content and all later
namespace mutation routes remain disabled.

## S1-6A complete ordinary namespace commands

FS_LINK (61) and FS_RENAME (62) enter the real consensus path, common fn request domain,
namespace planner and one hg_meta_txn_fs_namespace transaction. The engine itself
obtains the complete bounded plan, verifies every exact before/absence and stages
all relationships/inodes/parents together. No caller-supplied plan, generic typed
overwrite/delete or independent unlink operation exists. No new raw SQL/KV owner,
allocation, content, physical routing or later mutation endpoint is enabled.

S1-7A adds FS_UNLINK (63), FS_RMDIR (64) and FS_RENAME_REPLACE (65), classified as complete typed namespace transactions. They retain final-unlinked inodes, never reclaim records or physical data. Existing raw sinks and generic NUL-key fences are unchanged.
