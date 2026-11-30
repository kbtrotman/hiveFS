# Foundational filesystem graph validation (S1-2B)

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


Current compatibility is **HGRP v7 / HGRS v4**, supporting old v1/no-HGFS and valid
v2/v3 checkpoint reads. [FILESYSTEM_CREATION.md](FILESYSTEM_CREATION.md) documents
ordinary creation and retained/compacted-history safeguards;
[FILESYSTEM_BOOTSTRAP.md](FILESYSTEM_BOOTSTRAP.md) retains volume/root creation.
Earlier stage version descriptions below refer to their original implementation.

This is complete committed-state verification, not an operation or lookup API.
The S1-2A HGFS/HGFR/OID bytes remain unchanged. Only narrow S1-3A volume/root and S1-4A empty-regular/ordinary-directory creation
are enabled; all other namespace mutations remain disabled.
The shared record codec validates individual records; `hive_guard_fs_graph.c/.h`
validates relationships; future typed transactions must enforce operation-specific
preconditions locally. Ordinary lookups/mutations must not scan the whole graph.

## Supported complete-state contract

`hg_fs_graph_validate(ordered_records, count, cluster, info)` is pure: no database,
repair, clock, random generator, consensus or mutation. `info` is published only
on success. It distinguishes these states:

- No HGFS records: valid **uninitialized filesystem namespace**. Stage 0 settings,
  controls and typed reservation-only counters may exist. This does not mean a root
  exists or that a filesystem API is ready. Root discovery/fabrication is forbidden.
- Any HGFS records: require a complete initialized graph, including exactly one
  anchor for the configured cluster and at least one volume/root. Missing pieces
  are corruption/incomplete initialization, never treated as an empty namespace.

Every inode's immutable origin must resolve to an existing logical volume. Each
volume points to its own `(V,11)` existing directory root; codec validation requires
self-parent, zero incoming ordinary links, valid identity/type and positive generations.
All roots are globally object-addressable without traversing the anchor. The one
anchor names an existing governance volume's root. Other volume roots need no ordinary
attachment to the presented tree and are not counted as missing aliases.

Every ordinary dentry has an existing directory parent and compatible existing child;
its type hint equals the child's authoritative type. Its reverse alias has exactly
the same parent, child, full raw name, type and edge generation. Every alias has the
matching primary dentry. Ordered unique keys reject duplicate names/indexes; valid
regular files may have multiple names, parents and aliases. Inode generations and
edge generations are separate quantities, not required to be equal.

Directory canonical parents must exist and agree with their unique ordinary incoming
edge. Multiple ordinary directory hard links, roots as ordinary aliases, cycles and
unrooted directory components reject. Roots alone use self-parent. No junction/view
record is introduced or conflated with an ordinary alias.

Initial managed graph policy is **same-origin ordinary edges and directory parents**.
Foreign-origin edges/parents return EOPNOTSUPP; codecs continue representing independent
origins without narrowing keys or identities. Volume roots may coexist without linking
them across origins. Foreign links/moves/junction attachments remain a separate approved
operation/policy contract, not a graph-validation shortcut.

Internal `ordinary_links` must equal the number of primary ordinary incoming dentries.
It is 0 for roots, 1 for nonroot directories, and positive for supported regular files.
`subdirectories` equals the count of immediate ordinary directory children; regular
files have 0. These are existing record meanings and relationship integrity checks,
not a POSIX `2 + subdirectories` nlink policy. Zero-link ordinary objects are explicitly
unsupported until a retained-object lifecycle is approved. No quota, owner billing,
open pin, expiry, filesystem snapshot, content manifest or deletion semantics are
invented. Only codec-approved empty regular files and directories are supported.

## Allocation authority

Volume IDs must be no greater than the durable typed HGAC cluster volume high-water.
Each ordinary inode >=12 must be covered by the HGAC `(cluster, origin_volume)` inode
high-water. Lookups use existing typed name generation and counter schema/policy
validation; roots 11 are separately reserved and do not require an inode reservation.
A root-only volume is valid without an inode counter. Existing counters for scopes
with no live objects are allowed: reservation does not establish volume existence.

Coverage is an upper-bound check, not equality with visible maxima or a reconstruction
of consumed IDs. Gaps, deleted/unused reservations and exhausted counters remain valid;
no reset, advancement, decrement, reuse or legacy adoption is performed. Counter
monotonicity and full request/receipt chains remain the existing checkpoint/transaction
responsibility. Coverage cannot prove allocation provenance from untrusted forged data;
only the authoritative mutation boundary can grant allocations. This adds no writer.

## Complexity and bounds

Input is a complete strictly ordered record view with at most 131072 records. Codec
limits bound HGFS keys to 295 and values to 317 bytes. Relationship/counter checks
binary-search that existing bytewise index with encoded keys; no database point reads
or nested namespace scans occur. A 32-byte workspace slot per input record tracks
incoming edges, subdirectory counts, canonical parent index and traversal color.
Iterative tri-color ancestry traversal visits each directory at most twice, without
recursion or a depth-dependent repeated parent walk. Overall time O(N log N) for
bounded key/value sizes; workspace O(N), at most about 4 MiB on this platform.

Existing checkpoint capture/decoding additionally holds its bounded 32 MiB buffer and
record index. Live store validation reuses the same sequence-snapshot capture with a graph-only
selection: retain HGFS and typed allocation authorities, and retain neither if HGFS
is absent. The already-opened transaction engine verifies the complete control chain;
checkpoint decoding/install verifies incoming controls. No second export subsystem
is added. This preserves startup for valid no-HGFS Stage 0 receipt histories larger
than the checkpoint cap, while their checkpoint export still refuses at the cap. RocksDB/prebuilt-library internal allocations are not
claimed to fit that application workspace number. Physical records are validated and
excluded while scanning the store, so live scan work includes all local physical and authoritative records: O(A +
N log N), where A is the store record count and N the retained graph/authority set.
Checkpoint limits, synchronous event-loop export and indefinite receipt retention are
unchanged production limitations; this is not a streaming/scalability qualification.

## Integration boundaries

`hg_snapshot_record_class` reuses the S1-2A decoder for all five families and validates
anchor cluster binding. Unsupported schemas/kinds, malformed records and legacy prefixes
still refuse. Local ed/ea physical records remain excluded. Full controls then graph
validation runs before checkpoint acceptance/export and before any install batch write.
Install preserves existing prefix checks, counter monotonicity and one sync WAL batch.
Malformed/incomplete incoming graphs cannot partially publish namespace records.

`hg_snapshot_validate_store` captures one consistent RocksDB sequence and validates
the graph and allocation authorities against the already-verified control state,
without a synthetic Raft position. Startup runs it after
store/counter opening and before Raft start. Startup first-readiness validation runs
once after recovery; restore also validates the resulting complete store, including
when retaining an ahead-of-checkpoint state. No per-entry graph scan is added to replay.
Future commands must commit complete graph changes atomically; this code never treats
a partially reconstructed set as a final graph. A failed startup refuses service;
unexpected recovery/restore failure retains the existing fail-stop behavior. No repair,
rebootstrap, orphan deletion, root recreation or counter reset is attempted.

## Compatibility and remaining activation gates

Current peers require HGRP v5; checkpoints exported here are HGRS v2, with the exact
same header/record encoding and limits as v1. V2 marks graph-aware validation capability.
The decoder accepts old v1 only without HGFS. The original v1 decoder rejects v2 even
if a checkpoint has no filesystem records. HGRC opcodes/semantics, existing controls,
HGCT, settings, bindings and native libraft membership formats are unchanged.

Stop all members and upgrade together, using original stores, identities and group
manifest; do not initialize or prepare again. A valid Stage 0 no-HGFS full-history or
v1-checkpoint store recovers without migration. V4 peers cannot participate with v5.
Source rollback is not downgrade permission: after any v2 checkpoint old binaries
refuse recovery. Old classifiers cannot validate HGFS. An old full-history executable
is not guaranteed to notice offline fixture HGFS at startup; S1-2B added no writer. S1-3A closes this limitation for authoritative creation
with unknown-to-old opcodes 56/57 and HGRS v3. Do not launch an old binary on an
HGFS-bearing store or remove required history. An all-old,
no-HGFS/no-v2 state with only unchanged supported commands may remain readable,
but mixed peers are unsupported. Prefer verified pre-upgrade backups
of the complete bound store pair; do not remove checkpoints/segments to force rollback.

At S1-2B review the pending creation gates were: approve the exact atomic governance/volume/root bootstrap command and
trust/ownership boundary; add typed HGFS staging because the current generic transaction
API intentionally rejects NUL-prefixed application keys; add deterministic operation
and result validation/replay tests and a suitable peer gate for any new opcode. Before
S1-4A: settle checked count updates/client link limits, parent/root mutation protection,
attribute permissions and empty-object semantics. POSIX reported directory nlink,
zero-link lifecycle and all foreign attachment/retirement/view behavior remain deferred.
Checkpoint adoption is not authorization to enable those operations or production.

S1-3A now implements those narrow creation/staging/history gates; see
[FILESYSTEM_BOOTSTRAP.md](FILESYSTEM_BOOTSTRAP.md). Ordinary object creation, lookup,
retained lifecycle and all later operation/policy approvals remain separate work.

## S1-5A typed read boundary

[FILESYSTEM_READS.md](FILESYSTEM_READS.md) adds bounded leader/barrier-backed global
object, volume, anchor, child and basic directory reads with one view per operation.
Generation/context-bound cursors require the future checked generation updates
specified there. No ordinary namespace mutation, external filesystem API, physical
lookup or production authorization is enabled. Accepted persistent bytes are unchanged.

## S1-4A invariant-preserving creation

[FILESYSTEM_CREATION.md](FILESYSTEM_CREATION.md) preserves these unchanged same-origin
graph invariants through one counter/inode/dentry/alias/parent transaction. Actual
ordinary graphs undergo startup/replay/checkpoint transfer validation. No per-create
whole-graph scan or schema relaxation exists. HGRP v7/HGRS v4 protect capability.

## S1-4B payloads and unchanged graph traversal

The codec now validates exact symlink/FIFO/device shapes; existing graph logic treats
them as nondirectories with positive ordinary aliases and no subdirectories/parent.
Symlink strings are never traversed. Canonical directory cycles, counts, authority
and alias equality remain unchanged. Decoded buffers grow, not the 32-byte node index
or checkpoint limits. Capture/install/recovery validates actual new graphs under
[FILESYSTEM_SPECIAL_OBJECTS.md](FILESYSTEM_SPECIAL_OBJECTS.md).

## S1-6A unchanged whole-graph invariants

Actual link/rename graphs preserve exact aliases/type/relationship generations, inode
links, subdirectory counts, canonical ancestry, roots and counter authority. Whole-graph
validation code is unchanged. Per-move checks use keyed relationships and destination
ancestry only; no per-operation global scan. Multiple aliases/moved directories pass
real checkpoint transfer/restart. [FILESYSTEM_NAMESPACE_MUTATIONS.md](FILESYSTEM_NAMESPACE_MUTATIONS.md)
defines traversal bounds and qualified relationship-generation references.
