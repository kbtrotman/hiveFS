# S1-1: committed metadata and identity inventory

Audit base: `939e965b44161e39c212c173a165f8f4d7d5353e`, in the clean
`stage1-development` worktree. These are **confirmed source findings**, not a
claim that historical handlers or intended README features are operational.
No deployed metadata store, SQL server, cache image or user dataset was inspected.
The original working directory and its uncommitted client changes are excluded.
See [S1_1_REVIEW.md](S1_1_REVIEW.md) for decisions and the documentation-only boundary.

## F01 — implemented authority and reusable infrastructure

The enabled owner is the real libraft FSM in
[hive_guard_consensus.c](hive_guard_consensus.c#L131), using actual committed
term/index and [hive_guard_txn.c](hive_guard_txn.c). Its synchronous WAL WriteBatch
persists edits, request fingerprint/result/receipt, counter changes and applied
position atomically. Expected conflicts are durable results; storage errors fail-stop.
Persistent restart, retained-history/checkpoint verification and fail-stop recovery
are implemented. Readiness is not proof of current quorum; authoritative reads use
leader barriers. Reuse these mechanisms, not the client or SQL as a second authority.

[hive_guard_metadata.c](hive_guard_metadata.c) and
[hive_guard_mutations.def](hive_guard_mutations.def) enable only setting put (53),
settings batch (54) and internal reservation (55). Normal control exposes only the
first two mutations. No authoritative volume/inode/directory create/rename/delete
operation is enabled. Codec definitions for those operations do not activate them.

Current replicated keys are versioned NUL-HGTX controls and gs settings. Exact ed/ea
physical keys are excluded from snapshots; all unadopted legacy families below are
refused by [hg_snapshot_record_class](hive_guard_snapshot_store.c#L18). Adding a
namespace writer without checkpoint classification and validation would be unsafe.
Reusable interfaces: `hg_meta_txn_begin/get/expect/expect_generation/put/delete`,
`hg_meta_txn_set_result/commit`, `hg_allocation_reserve`, consensus proposals/barriers,
and snapshot export/install. There is no need for another KV engine or consensus.
See [STAGE0_ARCHITECTURE.md](STAGE0_ARCHITECTURE.md),
[METADATA_TRANSACTIONS.md](METADATA_TRANSACTIONS.md),
[METADATA_ROUTING.md](METADATA_ROUTING.md), [CHECKPOINTS.md](CHECKPOINTS.md) and
[ALLOCATION.md](ALLOCATION.md) for implemented durability and compatibility contracts.

## F02 — identifier and width catalog

| Representation | Width and interpretation | Evidence / limits |
| --- | --- | --- |
| Logical numeric volume | u64 in mount/Hi-Command/meta helpers; SQL volume tables use BIGINT UNSIGNED | Shared message wrappers and `volume_numeric_id`; origin vs access volume is not separately represented in old messages |
| Numeric inode | `hifs_inode.i_ino` and wire i_ino u64; enclosing volume is supplied separately | Existing `(volume,inode)` lookup is useful evidence, not proof the supplied volume is the original allocation domain |
| Client directory references | `hifs_dir_entry.parent_inode` and `inode_nr` u32 | Cannot carry every future u64 ID; local directory record is 272 bytes on measured ABI |
| Remote directory references | `hifs_volume_dentry.de_parent/de_inode` u64, wrapper volume u64; root rd_inode u64 | Parent and child share a single enclosing volume; no child-origin field |
| Object/version IDs | `hifs_object_id_t.bytes[32]` | Tagged SHA-256 metadata object identity, may change with epoch/content; not stable inode identity |
| CAS content hash | 32 bytes + algorithm code | Guard content hashing is SHA-256; distinguish kernel fallback and SQL width mismatch (F12) |
| Placement stripe ID | 32 bytes + algorithm; numeric physical handle u64 is different | Context-dependent placement hash is not the CAS content hash |
| Local VFS inode | `struct inode.i_ino` assigned from local numeric inode; target is 64-bit Linux | No composite-to-local mapping implemented; local directory/index constraints are narrower |
| SQL dentry surrogate | dentry_id BIGINT UNSIGNED AUTO_INCREMENT | Identifies a SQL row/GUI reference, not an independent directory inode identity |
| Existing s_uuid | 16 bytes in cache and volume superblocks | Filesystem/volume descriptive legacy metadata, not a persistent inode UUID layer |
| WBL/segmentation UUID text | 33-byte text containing 32 hex digits of 16 random bytes | Operation/stripe correlation, not inode identity; generator does not set UUIDv4 bits |
| SipHash keys | Two 128-bit keys in kernel dedupe context | Cryptographic/cache input, not logical object identifiers |

The composite `(origin_volume_id:u64, inode_id:u64)` occupies 16 bytes conceptually
but is **two unsigned integers**, not a UUID or a promise of one native C layout.
No independent persistent 128-bit inode UUID definition was found in the inspected
committed client/guard representations. Do not remove unrelated 16-byte fields.

A temporary GNU11 userspace width probe against the committed shared header on this
x86-64 host measured: hifs_inode=5496, hifs_inode_wire=5488, hifs_inode_msg=5496,
frame payload=5120, volume_dentry=296, volume_superblock=120, root_dentry=320 bytes.
These are native ABI measurements, **not portable serialization sizes**, and do not
measure the __KERNEL__ variant. Definitions:
[shared header](../../linux_lkm/hifs_shared_defs.h#L421).

## F03 — volume, superblock and root paths

`hifs_disk_superblock` is cache-level metadata, with capacity/cursors, ext-style
reserved fields, s_uuid[16] and block/inode size/revision fields. `hifs_volume_superblock`
is a separate remote-facing logical summary: u32 mode/features/epochs/times, u64
capacities, 16-byte UUID and 16-byte label. Neither is a volume-creation transaction.
`hifs_volume_root_dentry` repeats root attributes: rd_inode/size/blocks u64, mode,
uid/gid, epochs, link count and name length u32, name[256].

Callers: [hifs_superblock.c](../../linux_lkm/hifs_superblock.c) parses a supplied u64
mount volume (`hifs_parse_param`), prepares super/root summaries and calls
`hifs_volume_load/save` in [hifs_cache.c](../../linux_lkm/hifs_cache.c#L1274).
Those helpers use a local native volume table and reconciliation, not replicated
volume allocation. Volume zero is HIFS_VOLUME_CACHE_ID; new logical counters reserve
it. HIFS_ROOT_INODE is 11, ordinary allocation policy reserves 0..11. No backend
contract yet atomically establishes a volume, `(V,11)`, and a namespace root.

Hi-Command `hifs_volume_super_get/set` and `hifs_root_dentry_load/store` forward
volume + native blobs. Despite its filename,
[hive_guard_sql.c](hive_guard_sql.c#L714) delegates these to `hifs_meta_*`, then KV
su/rd. The old TCP server is blocked. Legacy values may recover as bytes from their
own stores; managed startup/checkpoints do not adopt them. Reuse validated numeric
volume values only after proving ownership; do not replace roots from cache summaries.

## F04 — legacy persistent KV keys and native values

Key builders are in [hive_guard_kv.c](hive_guard_kv.c#L73). LE64 below means explicit
little-endian integers; native means host-order memcpy. Values passed using sizeof
are compiler-layout dependent even if selected fields are endian annotated.

| Family / key | Value and structures | Read/write functions and recovery limits |
| --- | --- | --- |
| sb + object32; vr + object32 | Native hg_meta_superblock_obj / volume_root_obj | hg_kv_put/get_superblock, put/get_volume_root; separate mutable pointer publication |
| de + object32; in + object32 | Native hg_meta_dentry_obj / inode_obj | hg_kv_put/get_dentry, put/get_inode_obj; definitions do not prove reachable complete namespace |
| vp + LE64(volume) | 32-byte root object pointer | hg_kv_put/get_volume_root_ptr; not atomic with root objects |
| ip + LE64(volume) + LE64(inode) | 32-byte inode object pointer | hg_kv_put/get_inode_ptr; lookup composite is implicit, no origin distinction |
| dp + LE64(volume,parent,name_hash) | Either 32-byte dentry object pointer OR native hifs_volume_dentry | hg_kv_put_dentry_ptr vs hg_kv_put_volume_dentry; same key family/shape with incompatible values |
| su + LE64(volume,0); rd + LE64(volume,0) | Native hifs_volume_superblock / root_dentry | hg_kv_put/get_volume_super; put/get_root_dentry |
| di + LE64(volume,inode) | Native hifs_volume_dentry | hg_kv_get_volume_dentry_by_inode; one slot per inode, later alias overwrites previous alias |
| iw + LE64(volume,inode) | Native hifs_inode_wire | hg_kv_put/get_volume_inode; key uses le64toh(i_ino) but full value is raw layout |
| mb + LE64(volume,inode,block) | Native hifs_meta_block_record | hg_kv_put_block_metadata_batch; block identity, hash, generation and placement together, not namespace/head publication |
| h2 + algo:u8 + hash32 | Native H2SEntry, u64 ref_count, six u64 fragment handles, backup hash fields | hg_kv_get/put_h2s; dedupe lookup, no proven reachability ownership |
| vb + native-u64(volume,block) | Native VbEntry: algorithm + primary/backup 32-byte hashes | hg_kv_get_vb_entry / apply_put_block; no inode in key; do not assume block is a per-file logical offset |
| es + native-u64(handle) | Native EstripeLoc: shard/node u32, offset u64 | Placement lookup; not physical bytes or CAS identity |
| vif + native-u64(volume,inode) + native-u16(index) | Native hifs_block_fingerprint_wire | hg_kv_get_vif_entry, fp_sync/replace; ring/index semantics, not a full immutable manifest |
| ed + native-u64(handle) | Opaque fragment bytes | Enabled node-local physical store; never replicated in metadata snapshots |
| ea + LE32(node) | LE32 last reserved local fragment number | Enabled node-local synchronous allocator; stable node:u32 + local:u32 combined into u64 |
| next_id_counter | Decimal text signed-long-long high-water | get_next_auto_increment_id, unmanaged only; no originating-volume scope or safe legacy adoption |

All legacy authoritative-looking puts/deletes flow through `hg_kv_legacy_commit`,
which refuses managed metadata ownership. Raw physical writes have their reviewed
local owners. See [MUTATION_INVENTORY.md](MUTATION_INVENTORY.md) for full sink accounting.
No store was opened to infer that any particular family contains real data.

## F05 — inode representations, callers and alias loss

`hifs_inode` mixes logical-looking metadata, one i_name, local extents, fingerprints
and kernel runtime fields. Userspace/wire modes are u32, i_ino and size u64, uid/gid
and i_hrd_lnk u16, i_links u8, epochs/timestamps/block accounting u32. Two link counters
exist without one authoritative hard-link invariant. One name in an inode cannot
represent multiple directory aliases; do not use it as the authoritative filename.

Legacy path: kernel `hifs_publish_inode` -> Hi-Command command handler ->
[hi_command_tcp.c](../../hicomm/hi_command_tcp.c#L1403) `hifs_volume_inode_store` ->
blocked old guard TCP `handle_volume_inode_store` ->
[hifs_volume_inode_store](hive_guard_sql.c#L792). That helper writes iw first, then
fingerprint synchronization separately. A failure cannot be treated as a complete
atomic inode/content update. Legacy inode-get overlays fingerprints from vif.

The separate object path defines `hg_meta_inode_obj` (volume_numeric_id:u64,
inode_key:u64, file_map_root_id:32, embedded wire inode) and `ip -> in`. Its
`hifs_meta_make_inode_id` hashes volume/inode/epoch/meta-hash/map-root under an INODE
tag; that ID is a versioned object, not a new stable inode key. Dedicated KV APIs
exist but repository search found no enabled creator publishing the whole graph.
Reusable evidence: composite numeric key inputs and typed metadata fields, not raw
object serialization or legacy link accounting.

## F06 — directory names, parents and enumeration

The kernel uses `hifs_dir_entry` (parent u32, child u32, generation/name_length u32,
name[256]) in local directory blocks. `hifs_lookup` in
[hifs_inode.c](../../linux_lkm/hifs_inode.c#L770) scans those records and calls
`hifs_iget`; [hifs_readdir](../../linux_lkm/hifs_dir.c#L11) walks extents with byte
positions and emits the stored numeric inode. Cache mount traversal itself is denied
by [hifs.c](../../linux_lkm/hifs.c). These are client representations, not backend
leader/barrier enumeration or a global namespace tree.

Remote `hifs_volume_dentry` widens parent/child to u64 but supplies just one volume.
`hifs_meta_volume_dentry_store` clamps its hashing length to 256 and writes di then dp
in separate calls. `hifs_meta_volume_dentry_load_by_name` hashes raw name bytes with
an FNV-style u64 hash and verifies the returned full name. That check detects a
mismatched result but does not store both colliding names; dp has no collision bucket.
No delete of a prior alias is coupled to its replacement. Surviving dp rows could
retain aliases lost from di, but this must be established per dataset (migration doc).

`hg_meta_directory_node_obj` contains numeric volume/inode, child_epoch:u64,
child_count:u32 and entries_hash:32. `hg_meta_dentry_obj` has parent/target inode u64,
epoch/name_hash u64, length/type u16, flags u32 and name[256]. No separate directory
UUID is needed. Definition of root_export/policy/directory/map/stripe/shard objects
in [hive_guard_kv.h](hive_guard_kv.h#L66) is scaffolding: only sb/vr/de/in have the
object put/get wrappers shown above; other structures do not establish persisted
root links, traversal, permissions or recovery.

## F07 — supported-looking filesystem hooks vs backend behavior

The inode_operations table registers create, lookup, mkdir and rmdir only.
`hifs_create_inode/hifs_new_inode/hifs_alloc_disk_inode` allocate client-local IDs,
append local directory data and attempt publication; rmdir explicitly returns
EOPNOTSUPP. No registered link, symlink, unlink or rename hook implements the backend
contracts. A mode bit or SQL type='l' is not a persisted symlink-target mechanism.
No complete authoritative hard-link, rename/move, symlink or deletion operation was
found. New backend records cannot simply be fed into these old interfaces.

## F08 — global tree, junctions, shares and exports

[README.md](../../README.md#L81) describes a single global tree, private/shared
branches, exports and alternate subtree locations. Treat these as requirements.
The deployed Stage 0 metadata FSM has no such records or operational junction path.
`hg_meta_root_export_obj` holds object32 references and export_flags:u32 but has no
enabled export-management operation. No accepted share/junction traversal or
cross-volume move implementation was found in the C backend.

SQL `ui_virtual_node` uses signed BIGINT id/parent and target_dentry; `ui_host_map`
uses a host string and SQL dentry surrogate. `v_mounts` and `v_unified_tree` compose
a GUI view. [tree/models.py](../gui/backend/tree/models.py) models them with managed=False;
[tree/views.py](../gui/backend/tree/views.py) exposes read-only viewsets/listing.
This UI composition is not a globally consistent mount/export graph or authorization
implementation. In particular the SQL physical inode join omits volume in one join;
parent-by-inode joins can multiply results when aliases exist. GUI output is not
sufficient evidence to reconstruct a canonical parent tree.

## F09 — SQL ownership and widths

[make_hive.sql](sql/make_hive.sql#L584) declares volume_superblocks keyed by u64 volume,
volume_root_dentries keyed by u64 volume, volume_inodes keyed by `(volume,inode)` u64
and a second i_ino u64, and volume_dentries with u64 surrogate, volume/parent/child,
name VARBINARY(255), name length u16 and indexes but no unique `(volume,parent,name)`
constraint. SQL can therefore retain several aliases that di cannot, and may also
contain duplicate/conflicting names. Xattrs use `(volume,inode,namespace,name)`.
Root/SQL uid/gid/link counts are u32, wider than wire owner/link fields.

Volume ownership, host/security rows, quota_settings, snapshots, UI/tenant policy
and statistics retain unresolved SQL/control-plane ownership; they are not all caches.
Guard legacy SQL is fenced through common/hive_common_sql_policy; independent
ORM/admin/DBA/bootstrap writers are outside that fence. `hive/bootstrap` still has
explicit provisioning SQL paths. Current C volume/inode helpers mostly delegate to
KV despite their SQL filename; do not assume the DDL matches their live output.

The source DDL itself contains embedded Python text near host-token definitions
and a procedure block interrupting UNION ALL in the tree view. It was not executed
or certified as a deployable schema here. A future migration must inspect an actual
read-only schema/export, not assume this file is a deployed database inventory.

## F10 — versions, manifests and retained objects

MCL structs carry numeric inode/root/directory IDs, generation:u32, txn/segment IDs
u64 and hash/placement bytes. WBL states and generation markers express intent.
`hive_guard_meta.c` map builders collect per-inode block/generation/hash/stripe
mappings and hash a root; `hifs_meta_map_commit` logs timestamp-based MCL records
and updates an in-memory map table. It is fenced in managed runtime. Some MCL index
keys omit volume (map/inode/directory keys), so replay cannot be presumed scoped.
No complete persisted immutable manifest tree, version-head update, reachable-version
catalog, final-link lifetime or safe reclaim operation is enabled.

SQL meta_snapshots plus `hg_sql_snapshot_*` describe disabled SQL dump artifacts.
Real HGRS checkpoints capture the FSM state for Raft recovery, not user filesystem
versions/snapshots. Definition of `version_epoch`, map roots, retention fields or
`i_use_count` does not implement open/snapshot retention. Preserve this separation.

## F11 — physical storage and publication

[hive_guard_placement.c](hive_guard_placement.c) selects existing fragment locations;
EC 4+2 is unchanged. `hg_kv_alloc_estripe_id` owns local ea high-water and collision
checks; `hg_kv_put_estripe_chunk` stores ed. Data-only stripe TCP is enabled in test
modes. `hifs_sn_tcp_send` returns after sending/closing, without a durable receiver
acknowledgment. The ed helper uses RocksDB put by numeric handle and does not enforce
write-once CAS immutability: an existing handle can be overwritten. WBL ACK/PERSIST
state names do not prove end-to-end durability or immutable object ownership.
Do not publish inode/manifest/CAS references on that basis.

Native physical locations contain node/shard u32 and offset/handle u64. Segmentation
and placement journals use 16MiB segments, native headers and operation correlation
IDs. Node-local bytes/counters must stay outside replicated metadata snapshots.
Reuse placement/codec tests and local storage, but authoritative placement evidence
and fragment-before-reference publication remain prerequisites. See production backlog.

## F12 — CAS widths, algorithms and collisions

`hifs_meta_compute_content_hash` uses all SHA-256 bytes. Metadata object helpers hash
tagged, explicit little-endian u64/u32 inputs and 32-byte references. Several stripe
ID helpers hash different inputs (kernel volume/block/placement, guard counterpart,
and meta helper with inode/generation/content). Same width does not imply same
identity rule. None is permission to reinterpret placement IDs as pure content IDs.

Kernel [hifs_dedupe.c](../../linux_lkm/hifs_dedupe.c#L117) prefers SHA-256 but has
algorithm 2 SipHash fallback: two u64 outputs (128 bits) written into the first 16
bytes of a 32-byte buffer. The helper does not initialize the remaining bytes.
Context keys may be random per mount. This is a local hash-path discrepancy, not a
256-bit globally reproducible CAS identity; whether stale tail bytes escape depends
on caller initialization. No runtime exploit or deployed data was tested here.
Do not promote it to persistent SHA-256 or silently rewrite it.

SQL block_stripe_locations uses BINARY(16) while C supplies 32-byte content hashes.
SQL signed BIGINT block/volume fields also do not cover every unsigned u64. Truncation
cannot be reversed without an independent trusted full-hash/data source.
`hg_kv_apply_put_block` reuses/increments h2 entries by algorithm+hash, with backup
hash fields but no byte-comparison collision-resolution protocol. Kernel dirty-block
hash comparison is not shared-CAS collision adjudication. All these legacy publication
paths are fenced. Any CAS/SQL repair or collision policy needs separate approval.

## F13 — IPC, VFS, cache and open lifetime

Kernel FIFO/ioctl framing uses fixed native structs and a 5120-byte data payload;
`hifs_publish_inode` explicitly refuses the oversized current message.
[hicom_kern_mm.c](../../linux_lkm/hicom_kern_mm.c) queues frames and ioctl copies;
[hicom_kern_prot.c](../../linux_lkm/hicom_kern_prot.c#L748) performs epoch comparison,
field conversions and cache reconciliation. Hi-Command's `hi_command_prot.c` handlers
forward numeric volume/inode and native wire payloads through JSON hex/blob APIs
in `hi_command_tcp.c`. The old guard port is not served by Stage 0. A valid future
backend record needs a separately versioned client protocol and local mapping.

The committed [hi_command.h](../../hicomm/hi_command.h#L53) also redeclares struct
superblock and machine already included from the shared header. A syntax-only compile
of tools/host_register.c against this committed tree fails on both redefinitions.
This is a pre-existing client/tool build blocker; the original dirty directory's
header fix remains unaccepted and was not copied. Stage 0 guard independence does
not certify Hi-Command or tool builds. Resolve that separately before client integration.

Committed `hifs_store_inode/isave_intable/hifs_iget` use local native inode blocks
and a u32 block index; hifs_alloc_disk_inode increments a u32 superblock counter.
Its sizeof guard refuses an inode larger than its block. The separate compact-cache
work in the original dirty directory is not part of this baseline or this audit.
Mount volume is current access context, not proof of persistent origin.

[hifs_file.c](../../linux_lkm/hifs_file.c#L684) attaches inode private data and calls
open/close hooks. [hifs_cluster.c](../../linux_lkm/hifs_cluster.c) validation, fencing,
lease and open-state routines are placeholders returning success. No durable
cross-client open pin or failover-safe lease lifecycle follows from these hooks.
Backend Stage 0 consensus tests do not qualify mounted multi-client filesystem I/O.

## F14 — allocation and migration evidence boundaries

Stage 0 HGAC volume counters are cluster-scoped u64; inode counters are scoped by
cluster and origin volume with ordinary minimum 12. Zero volume and inode 0..11 are
reserved. `hg_allocation_reserve` stages inside an existing transaction; an absent
counter does not prove any legacy ID unused. Old get_next_auto_increment_id is not
volume-scoped, and a local cache cursor is not a backend high-water proof.

Source inspection cannot establish which legacy stores exist, whether they are
experimental or valuable, what aliases were overwritten, or what external volumes
were allocated. [FILESYSTEM_MIGRATION_ASSESSMENT.md](FILESYSTEM_MIGRATION_ASSESSMENT.md)
records what can be proven conditionally and the owner decisions required. No
legacy adoption, data discard, scanning of live stores or migration is authorized.
