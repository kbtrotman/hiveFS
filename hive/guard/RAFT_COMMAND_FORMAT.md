# Raft command format v1 — Stage 0, Commit 2

This is a command encoding, not an inode identity conversion or a new persistent
metadata layout. The codec is independent of operating mode and storage. It does
not read clocks, generate randomness, open databases or apply mutations.

Current Stage 0 runtime supports explicit development and cluster-test through real
Raft and the atomic metadata FSM. Production and legacy filesystem operations remain
blocked. This v1 encoding remains current; enabled command/disposition and interface
boundaries are documented in [STAGE0_ARCHITECTURE.md](STAGE0_ARCHITECTURE.md).

## Envelope

Every message contains exactly one 16-byte envelope and its complete payload.
All unsigned integers are big endian; opaque byte arrays keep their byte order.
There is no native structure padding, pointer, `sizeof(struct)` serialization,
implicit terminator or trailing data.

The libraft UV adapter wraps canonical HGRC bytes in an 8-byte-aligned entry and
validates only zero transport padding outside the envelope before calling this
decoder. Padding is not part of the canonical fingerprint or payload schema;
the codec itself still requires the exact envelope length. See [REAL_RAFT.md](REAL_RAFT.md).

| Offset | Width | Meaning |
| --- | --- | --- |
| 0 | 4 bytes | ASCII `HGRC` |
| 4 | u16 | Format/schema version, exactly `1` |
| 6 | u16 | Stable opcode from `hive_guard_raft_opcodes.def` |
| 8 | u32 | Payload byte length, at most 16,384 |
| 12 | u32 | Reserved flags, exactly zero in v1 |
| 16 | payload length | Operation-specific fields below |

The entire message must be at most 16,400 bytes. Length addition is avoided when
validating untrusted counts. Unknown versions, opcodes, flags, short or oversized
messages and extra bytes are errors. There is no automatic fallback to old
structure-based decoding. An opcode number is never inferred from payload size.
Larger future compound transactions require a reviewed protocol/version change;
the v1 size limit must not be silently increased.

The native command discriminator remains u8; every registry entry must currently
fit it. The u16 envelope leaves room for future protocol work, but cannot silently
truncate an opcode into that native field. Compile-time range and duplicate-case
checks enforce the registry constraints.

## Field notation

* `u8`, `u16`, `u32`, `u64`: fixed-width unsigned integers.
* `B[n]`: exactly n opaque bytes.
* `T[n]`: u16 byte length followed by that many bytes; length must be less than n.
  No NUL is sent or permitted within the bytes. Decode appends a native NUL.
  The declared limit includes space for that native terminator. Empty text is
  structurally permitted; operation-specific business validation remains required.
* `N[n]`: u32 byte length followed by 1..n filename bytes. NUL and `/` are rejected.
  These are byte strings; no Unicode normalization occurs.
* `6*Stripe`, `4*Extent`, etc.: precisely that many records in order, without an
  additional count or native array padding.

Reserved members and compiler padding in native commands are omitted and decode
to zero. Timestamp, random-token, generation and identity fields are carried as
provided; decode never substitutes local values. Adding fields or changing their
meaning requires a reviewed opcode/version change. Widths, fixed array counts,
algorithm IDs and text bounds are pinned with compile-time assertions.

## Payload schemas

Fields are in transmission order. All fields are u64 unless annotated otherwise.
Names refer to the existing native command members, not new identity types.

| Opcode | Command | Ordered payload |
| --- | --- | --- |
| 1 | PUT_BLOCK | hash_algo:u8, volume_id, block_no, version, hash:B[32], stripe_id_algo:u8, stripe_id:B[32], placement_epoch:u32, 6*Stripe |
| 2 | PUT_INODE | volume_id, inode_id, version, Inode, fp_index:u16 |
| 3 | PUT_DIRENT | volume_id, dir_id, version, parent_inode:u32, d_generational_epoch:u32, inode_nr:u32, name:N[256] |
| 4 | PUT_SETTING | cluster_id, flags:u32, key:T[64], value:T[256] |
| 5 | PUT_CLUSTER_CERT | cluster_id, node_id, version:u32, fingerprint:B[32], label:T[64] |
| 6 | PUT_CLUSTER_AUDIT | cluster_id, node_id, timestamp_ns, severity:u32, message:T[256] |
| 7 | ATOMIC_INODE_UPDATE | volume_id, inode_id, expect_version, new_version, field_mask, fp_index:u16, Inode |
| 8 | DELETE_BLOCK | volume_id, block_no, version, hash_algo:u8, hash:B[32] |
| 9 | DELETE_INODE | volume_id, inode_id, version, flags:u32 |
| 10 | PUT_SESSION | session_id, node_id, owner_uid, created_ns, expires_ns, flags:u32, user_name:T[64], token:T[256], context:T[256] |
| 11 | SESSION_CLEANUP | session_id, node_id, timestamp_ns, reason:u32, user_name:T[64] |
| 12 | SET_NODE_FULL_SYNC | NodeManagement |
| 13 | SET_NODE_TO_LEARNER | NodeManagement |
| 14 | PUT_JOIN_NODE | Join |
| 15 | PUT_NODE_DOWN | NodeManagement |
| 16 | CLUSTER_NODE_UP | NodeManagement |
| 17 | CLUSTER_FORCE_HEARTBEAT | ClusterManagement |
| 18 | CLUSTER_DOWN | ClusterManagement |
| 19 | CLUSTER_UP | ClusterManagement |
| 20 | CLUSTER_INIT | ClusterManagement |
| 21 | CLUSTER_NODE_FENCE | NodeManagement |
| 22 | STORAGE_NODE_UPDATE | cluster_id, node_id, StorageNode, hive_version:u32, hive_patch_level:u32 |
| 30 | SNAPSHOT_MARK | magic:u32, opcode:u16, snap_id, ss_time, type, last_index_idx |
| 31 | LEASE_MAKE | Lease |
| 32 | LEASE_RENEW | Lease |
| 33 | LEASE_RELEASE | Lease |
| 34..37 | CACHE_CHECK, CACHE_CLEAR, CACHE_EVICTION, CACHE_PURGE | cluster_id, node_id, shard_id, volume_id, inode_id, block_no, flags:u32, tag:T[128] |
| 50 | NEW_TOKEN | token_id, expires_ns, token_type:u32, flags:u32, machine_uid:T[128], token:T[64], TokenMetadata |
| 51 | EXPIRE_TOKEN | token_id, flags:u32, token:T[64] |
| 52 | ATOMIC_RENAME | volume_id, src_parent_inode, dst_parent_inode, src_inode, dst_inode, flags:u32, src_name:N[256], dst_name:N[256] |

Nested records:

* **Stripe:** storage_node_id:u32, shard_id:u32, estripe_id:u64, block_offset:u64.
* **Extent:** block_start:u32, block_count:u32.
* **Fingerprint:** block_no:u32, hash:B[32], hash_algo:u8.
* **Inode:** i_generational_epoch:u32, i_msg_flags:u32, i_version:u8, i_flags:u8,
  i_mode:u32, i_ino:u64, i_uid:u16, i_gid:u16, i_hrd_lnk:u16, i_atime:u32,
  i_mtime:u32, i_ctime:u32, i_size:u64, i_name:B[256], 4*Extent, i_blocks:u32,
  i_bytes:u32, i_links:u8, 128*Fingerprint, i_hash_count:u16, i_hash_head:u16.
  Existing little-endian inode scalar members are converted to/from the command's
  big-endian integers. The existing native inode and its persistent layout do not
  change. Counts must be <=128, head <128, and fp_index must be <128 or 65535
  (no individual fingerprint replacement). Outer inode_id must match i_ino.
* **NodeManagement:** cluster_id, node_id, timestamp_ns, arg0, arg1, flags:u32.
* **ClusterManagement:** cluster_id, timestamp_ns, arg0, arg1, flags:u32.
* **Join:** cluster_id, node_id, min_nodes_req, flags:u32, cluster_name:T[128],
  cluster_desc:T[512], cluster_state:T[32], database_state:T[32], kv_state:T[32],
  cont1_state:T[32], cont2_state:T[32], bootstrap_token:T[44], first_boot_ts:T[128],
  config_status:T[64], config_progress:T[64], config_msg:T[256], hive_version:T[64],
  hive_patch_level:T[64], pub_key:T[4096], cduid:T[128], machine_uid:T[128],
  action:T[64], user_id:T[128], raft_replay:u32 (0 or 1).
* **StorageNode:** id:u32, name:T[100], address:T[64], uid:T[128], serial:T[100],
  guard_port:u16, stripe_port:u16, last_heartbeat, online:u8, fenced:u8,
  hive_version:u32, hive_patch_level:u32, last_maintenance, maintenance_reason:T[256],
  maintenance_started_at, maintenance_ended_at, date_added_to_cluster,
  storage_capacity_bytes, storage_used_bytes, storage_reserved_bytes,
  storage_overhead_bytes, client_connect_timeout_ms:u32,
  storage_node_connect_timeout_ms:u32. online and fenced must be 0 or 1.
* **Lease:** key:T[192], token, ttl_ms, timestamp_ms, owner_node_id:u32,
  requester_node_id:u32, flags:u32, mode:u8. Mode is 0..2; MAKE requires 1 or 2.
  MAKE/RENEW require a nonzero command timestamp and reject expiry overflow,
  preventing the existing handlers' local-clock fallback. RENEW's existing
  default TTL remains 30,000ms when the command TTL is zero.
* **TokenMetadata:** cluster_id, has_cluster_id:u8 (0 or 1), bootstrap_token:T[44],
  first_boot_ts:T[32], tid:T[37], token_type:T[32], host_uuid:T[128], host_mid:T[128],
  issued_at:T[32], expires_at:T[32], approved_at:T[32], approved_by:T[15]. These
  existing control-plane strings are not new inode UUIDs.

Existing hash algorithm codes 0/1/2 remain unchanged; unknown codes are rejected.
The codec carries the existing 32-byte hash fields without hashing or truncating
them. This does not resolve any pre-existing CAS algorithm/identity discrepancies.
SNAPSHOT_MARK requires the existing `SNAPSHOT_MAGIC` value, 0x534e4150.

## API, dispatch and compatibility

`hg_raft_command_encode()` allocates a buffer owned by the caller (`free()`).
With valid output arguments, errors leave a NULL buffer and zero length.
`hg_raft_command_decode()` validates into a private temporary and publishes the
output only on complete success. Failure leaves the caller's output untouched.
`hg_raft_command_dispatch()` invokes exactly one supplied handler after a complete
decode. Handler errors propagate without becoming success. These APIs are not commit
APIs. The legacy `hg_raft_apply_encoded()` gateway now validates then refuses mutation;
it is not a direct state-machine entry point. Actual application is owned by the
real consensus FSM and typed metadata routing.

Error classes use negative errno values: EINVAL for invalid native arguments,
EMSGSIZE for truncated input, E2BIG for oversized messages, EBADMSG for malformed
fields/trailing bytes, EPROTONOSUPPORT for unknown versions or unversioned input,
EOPNOTSUPP for unknown opcodes/algorithms or unsupported mutations, and ENOMEM for
allocation failure. A malformed payload can return EOPNOTSUPP when its algorithm
code is unknown; callers must treat every nonzero result as failure.

All 36 registered command shapes have codecs. The current real FSM enables only
PUT_SETTING_TXN (53), SETTINGS_TXN (54) and RESERVE_IDS_INTERNAL (55). The last has
no normal public allocation endpoint. Every opcode has an explicit disposition in
`hive_guard_mutations.def`; all legacy direct-apply gateways reject mutation.
Historical namespace/SQL/session/security handler scaffolding is not enabled by
codec support. See [METADATA_ROUTING.md](METADATA_ROUTING.md).

DELETE_INODE keeps code 9 **only inside the new versioned envelope**. ATOMIC_RENAME
uses previously unused code 52. All unversioned native-structure records, including
ambiguous opcode-9 records, are rejected. No discriminator can reliably recover
their original meaning, so no automatic import, reinterpretation or migration is
provided. The unused `cluster_make_sec` and `join_node` union alternatives have no
independent opcode and cannot be selected by guessing a structure layout.

PUT_DIRENT still represents the legacy 32-bit directory-reference command and remains
disabled. Its source has no entry-type, flags or update-time fields. A future command
must explicitly represent complete 64-bit identity references and required metadata
rather than overloading this shape or silently narrowing larger IDs.

Future global identities can be encoded as two explicit u64 fields, originating
volume_id then volume-local inode_id. This commit changes neither identity
structures nor allocation paths. CAS IDs remain separate B[32] fields. Existing
RocksDB keys, metadata record versions, values and legacy snapshot files are not
rewritten. Alternate packed-layout tests exercise messages only, never disk records.

## Commit 6 extension

Opcode 54 SETTINGS_TXN adds bounded canonical conditional guard-admin edits without
changing any earlier opcode or the HGRC v1 envelope. The exact payload, atomically
persisted outcome and peer capability upgrade are in [METADATA_ROUTING.md](METADATA_ROUTING.md).
At Commit 6 the registry contained 35 commands; 53 and 54 enabled guard-admin settings.
Other legacy codecs remain useful for explicit compatibility/error detection.

## Commit 8 internal reservation command

Opcode 55 RESERVE_IDS_INTERNAL adds explicit request length/bytes, cluster u64, kind
u8, origin volume u64 and count u64 to HGRC v1. All integers are big-endian; no
existing opcode changes. See [ALLOCATION.md](ALLOCATION.md) for bounds, internal-only
exposure, result encoding and the HGRP v4 peer upgrade requirement. There are now
36 defined opcodes; codec support does not enable a public namespace operation.
