# HiveFS protocol and persistent format registry

Stage 1 acceptance registry, verified against source at accepted S1-7A
`2edaf1120799fa353e123abb8be26e2c0b2018ea`. Acceptance changes no identifier,
format version or runtime encoding. Byte layouts remain owned by the linked documents
and source, rather than copied here. Magic strings are identifiers; no acronym
expansion is implied. Integer encodings below are big-endian unless stated otherwise.

## Consensus, provenance and recovery

| Identifier / current writer and reader | Purpose and source owner | Layout authority and compatibility |
| --- | --- | --- |
| `HGRP`, version 10 only | 40-byte group peer preface; hive_guard_raft_transport.c | [CLUSTER_TEST.md](CLUSTER_TEST.md). Immutable configured manifest digest/cluster binding; v1..v9 connections refuse. Capability gate, not peer authentication. |
| `HGRC`, envelope v1; individual new payload schemas v1 | Canonical replicated commands; hive_guard_raft_codec.c/.h | [REAL_RAFT.md](REAL_RAFT.md), operation documents below and [hive_guard_raft_opcodes.def](hive_guard_raft_opcodes.def). All 46 unique opcode definitions are authoritative there. Explicit fields, canonical absent conditions, bounded lengths; never native C serialization. Unknown retained commands refuse recovery. |
| `HGCM`, v1 read/write | Canonical fresh group genesis manifest; hive_guard_cluster.c | [CLUSTER_TEST.md](CLUSTER_TEST.md). Topology/incarnation and digest, shared native bootstrap configuration; no adoption/rebootstrap of bound history. |
| `HGDV`, v1; `HGDC`, v2 | Local development / cluster store-pair ownership bindings; hive_guard_development.c | [CONFIGURATION.md](CONFIGURATION.md), [CLUSTER_TEST.md](CLUSTER_TEST.md). Magic followed by u16 version. Development binding/initialized v1 began with Stage 0 single-node Raft; group binding/initialized v2 and owner files use the shared binding encoder from multi-node Stage 0. Identity/store token is not an inode ID or an authorization credential. Preserve files, identities and store pair together. |
| `HGRS`, write v7; read v1..v7 under restrictions | Portable metadata checkpoint inside libraft's native configuration/term/index envelope; hive_guard_snapshot_store.c, hive_guard_raft_snapshot.c | [CHECKPOINTS.md](CHECKPOINTS.md), [FILESYSTEM_LIFECYCLE.md](FILESYSTEM_LIFECYCLE.md). v1: no HGFS; v2..v4: original inode subset; v5: special metadata; v6: link/rename capability; v7: explicit retained lifecycle. Pre-v7 retained records refuse even if resealed. Same header/order/SHA-256/caps; old decoders reject newer versions. |
| Native libraft files | Configuration, segments, snapshot persistence and transfer, external library ownership | [LIBRAFT_INTEGRATION.md](LIBRAFT_INTEGRATION.md). These are external libraft 0.22.1 formats, not HGFS or filesystem snapshots. Never delete history to force downgrade. |

HGRP introduction history: Stage 0 Commit 5 v1, Commit 6 v2, Commit 7 v3,
Commit 8 v4; S1-2B v5, S1-3A v6, S1-4A v7, S1-4B v8, S1-6A v9, S1-7A v10.
HGRS began at Stage 0 Commit 7 v1; S1-2B v2, S1-3A v3, S1-4A v4,
S1-4B v5, S1-6A v6, S1-7A v7. HGRC v1 began in Stage 0; subsequent operations
add unique opcodes without changing accepted layouts. Genesis/group binding appeared
with multi-node Stage 0; acceptance creates neither a new incarnation nor new bindings.

## Authoritative database families

| Identifier / reader and writer | Meaning and source owner | Format authority and restrictions |
| --- | --- | --- |
| `NUL HGFS`, key schema u8=1; kinds 1..5 | Volume, inode, dentry, reverse ordinary alias, namespace anchor; hive_guard_fs_codec.c/.h | [FILESYSTEM_CODEC_FORMAT.md](FILESYSTEM_CODEC_FORMAT.md). Composite OID is two unsigned u64 fields; type-independent INODE key. Independent parent/child origins. Raw name order, terminal zero; no native struct persistence. Introduced S1-2A, graph/checkpoint adoption S1-2B, writers S1-3A onward. |
| `HGFR`, value v1 and v2 | Filesystem value envelope, hive_guard_fs_codec.c | [FILESYSTEM_CODEC_FORMAT.md](FILESYSTEM_CODEC_FORMAT.md), [FILESYSTEM_LIFECYCLE.md](FILESYSTEM_LIFECYCLE.md). v1 active/all other families retains accepted bytes; v2 only retained INODE, with explicit lifecycle suffix and detached directory representation. No v2 active interpretation. Original types S1-2A; special types S1-4B; lifecycle v2 S1-7A. |
| `NUL HGTX`, key version u8=1 | Transaction controls; hive_guard_txn.c | [METADATA_TRANSACTIONS.md](METADATA_TRANSACTIONS.md). Subtypes 1 manifest, 2 applied position, 3 request/result, 4 counter, 5 receipt. Exact key lengths/schemas/cross references; receipts and request results retained indefinitely. Stage 0 transaction infrastructure, unchanged by Stage 1. |
| `HGTM` v1, `HGAP` v1, `HGTR` v1 | Transaction manifest, actual metadata applied position, request/result and receipt record encodings; hive_guard_txn.c | [METADATA_TRANSACTIONS.md](METADATA_TRANSACTIONS.md). HGTM 8 bytes, HGAP 56 bytes; HGTR bounded variable request/result/receipt representation. Control chain validates actual positions, original requests/results and predecessor digests. No read-barrier metadata position fabrication. |
| `HGCT` v1, exactly 32 bytes | Existing generic counter value; hive_guard_txn.c | [ALLOCATION.md](ALLOCATION.md). Bounds plus last reserved unsigned u64; never next-ID or reset/reuse policy. |
| `HGAC` name schema u16=1, 24 bytes | Typed cluster volume / cluster+origin inode counter scope; hive_guard_allocation.c | [ALLOCATION.md](ALLOCATION.md). Introduced Stage 0 Commit 8. Reserved prefix is validated, not opaque fallback. Volume 0 and inode 0..11 reserved. Existing non-HGAC generic names remain compatible. |
| `gs`, BE key schema 1; `HGSV` v1 value | Replicated guard-admin settings, hive_guard_metadata.c | [METADATA_TRANSACTIONS.md](METADATA_TRANSACTIONS.md). Introduced in Stage 0 settings transactions. Exact cluster/key/value schemas, existing command 53/54 behavior; not a filesystem arbitrary-key interface. |

## Operation results and request domains

All below are explicit BE v1 encodings. They are stored with existing request/result,
receipt and applied-position controls. Inspect the deterministic outcome before result
placeholder fields. Same canonical request retries return original result/position;
changed command contents conflict. Timeout or leadership loss means unknown outcome.

| Magic / length | Source owner and authority | Introduced / scope |
| --- | --- | --- |
| `HGAR`, 24 | hive_guard_allocation.c; [ALLOCATION.md](ALLOCATION.md) | Stage 0 Commit 8; internal opcode55, `ac` + cluster u64 |
| `HGVR`, 32 | hive_guard_fs_volume.c; [FILESYSTEM_BOOTSTRAP.md](FILESYSTEM_BOOTSTRAP.md) | S1-3A, 56/57, `fv` + cluster |
| `HGOR`, 32 | hive_guard_fs_create.c; [FILESYSTEM_CREATION.md](FILESYSTEM_CREATION.md), [FILESYSTEM_SPECIAL_OBJECTS.md](FILESYSTEM_SPECIAL_OBJECTS.md) | S1-4A ordinary58; S1-4B special59, `fo` + cluster |
| `HGAT`, 40 | hive_guard_fs_create.c; [FILESYSTEM_ATTRIBUTES.md](FILESYSTEM_ATTRIBUTES.md) | S1-4B attribute60, `fa` + cluster |
| `HGNS`, 64 | hive_guard_fs_namespace.c; [FILESYSTEM_NAMESPACE_MUTATIONS.md](FILESYSTEM_NAMESPACE_MUTATIONS.md) | S1-6A link61/non-overwrite rename62; preserved, `fn` + cluster |
| `HGLR`, 104 | hive_guard_fs_namespace.c; [FILESYSTEM_LIFECYCLE.md](FILESYSTEM_LIFECYCLE.md) | S1-7A unlink63/rmdir64/explicit replacement65, same `fn` domain |

Settings keep their distinct `gs` request domain. Request scope is not permission.
The complete canonical command (including opcode/conditions/time) is fingerprinted.
Result schema readers and writers must agree; old binaries must refuse new commands
and capability-marked compacted histories even when final active records look familiar.

## Administrative, diagnostic and node-local encodings

| Identifier / versions | Owner and authority | Compatibility boundary |
| --- | --- | --- |
| u32 BE length + bounded JSON; no magic | hive_guard_development.c / hive_guard_control.c; [FILESYSTEM_READS.md](FILESYSTEM_READS.md) | UID-owned mode-0600 Unix service only, development/cluster-test. Stage 0 private control, extended narrowly in S1-4B. Ordinary 4096-byte request storage, response <=4095 bytes. Marked 12288-byte extension only for special-create/readlink payloads, not a general enlarged API. |
| `HGFC` v1; `read_version=1` | Ephemeral page cursor/read response; hive_guard_fs_read.c / read_control.c | [FILESYSTEM_READS.md](FILESYSTEM_READS.md). Cursor 106+name bytes, existing context digest, parent generation and checksum. No persistent session/identifier, authentication or snapshot pin across pages. Introduced S1-5A. |
| `HGAF` v1, 32 bytes | Persistent local apply-failure diagnostic file; hive_guard_consensus.c | [REAL_RAFT.md](REAL_RAFT.md). Introduced Stage 0 Commit 5. Local saturating failure count and actual term/index; never checkpointed or copied as replicated metadata. |
| `ed` / `ea` | Physical bytes and node-local allocation high-water; hive_guard_kv.c | [CHECKPOINTS.md](CHECKPOINTS.md), [ALLOCATION.md](ALLOCATION.md). Exact ed key 10 bytes with existing native u64 handle; ea key 6 bytes and value 4 bytes, LE u32 node/counter. Pre-existing physical formats, retained unchanged through Stage 0 and Stage 1. Not logical inode counters; excluded from checkpoints. Existing physical TCP protocol is distinct from libraft snapshot transfer. |
| Legacy SQL/native KV/artifact formats | Existing subsystem owners, fenced managed writers | [FILESYSTEM_METADATA_INVENTORY.md](FILESYSTEM_METADATA_INVENTORY.md), [MUTATION_INVENTORY.md](MUTATION_INVENTORY.md). sb/vr/de/in/vp/ip/dp/su/rd/di/iw/mb/ms/vb/h2/es/vif/next_id_counter are unadopted or ambiguous and refuse checkpoint classification. No implied migration or reinterpretation. |

RocksDB WAL/SST, Raft, libraft, libuv, SHA-256 and erasure coding are external standards,
algorithms or dependencies, not HiveFS-specific acronym expansions or new object IDs.
CAS identity is independently algorithm-qualified 256-bit content identity; no Stage 1
operation publishes content or converts legacy SQL hashes. Checksums establish integrity,
not peer/principal authentication. Portable RS regression is not native ISA-L qualification.

## Upgrade rule

Coordinated stop/upgrade/restart of all members preserves the original bound stores,
identities, manifest and history, without initialize/prepare. Supported older stores are
read under explicit version restrictions; no automatic legacy adoption. Once new commands
or newer checkpoints persist, source-only downgrade is unsupported. Use reviewed complete
pre-upgrade backups. Do not move accepted tags/history or delete recovery artifacts.
Future protocol/library/backend changes require the compatibility and consensus
requalification in [LIBRAFT_INTEGRATION.md](LIBRAFT_INTEGRATION.md).
