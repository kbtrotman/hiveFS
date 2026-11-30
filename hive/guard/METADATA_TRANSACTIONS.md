# Atomic metadata persistence — Stage 0, Commit 3

S1-7A current lifecycle/removal/replacement contract is in
[FILESYSTEM_LIFECYCLE.md](FILESYSTEM_LIFECYCLE.md): active HGFR v1 bytes are preserved,
retained INODE values use explicit v2, peers HGRP v10 and exported checkpoints HGRS v7.
Private unlink/rmdir and explicit replacement retain objects forever; no resurrection,
reclamation or production activation. Historical stage/version descriptions below
remain their original context.

The transaction engine uses the **existing RocksDB handle** opened by
`hg_kv_init()`. It introduces no second database, filesystem identity format,
consensus algorithm, SQL store, RPC or inode allocator. There is one engine per
guard process, independent of operating mode. Normal daemon startup remains
blocked; real Raft integration remains Commit 4.

`hg_meta_txn_commit()` means synchronous **local database application**, not a
Raft proposal or quorum acknowledgment. The future adapter must invoke it only
for an already committed command, in Raft application order. It must acknowledge
success only after both consensus commit and this persistence step succeed.

## API and lifecycle

Include `hive_guard_txn.h`. Lifecycle:

1. Open the existing KV handle using `hg_kv_init(path)`.
2. For an explicitly initialized **empty** store, call
   `hg_meta_store_initialize()`. It writes only the schema manifest and initial
   zero applied position, together in one synchronous batch. Populated databases
   are refused, including legacy metadata, local fragments and orphaned controls.
3. After normal database reopen, call `hg_meta_store_open()`. This is read-only:
   it validates all transaction controls, request/receipt cross-references and
   the applied-position chain before marking the engine ready. It never adopts
   legacy metadata, resets counters, guesses formats or repairs records.
4. Begin/apply/commit or abort transactions. Stop clients and local data workers
   before `hg_kv_shutdown()`. Shutdown waits for a metadata transaction in another
   thread; calling it from inside a transaction is refused.

Initialization is an explicit engine operation, not permission to bootstrap a
Raft group. Commit 4 must additionally validate persisted cluster/node identity,
Raft history and snapshot/log compatibility. A valid transaction manifest alone
does not establish matching consensus history.

Typical future FSM usage:

```c
struct hg_meta_txn *tx = NULL;
int status = hg_meta_txn_begin(actual_entry_position, &request_identity,
                               canonical_command, command_length, &tx);
if (status < 0)
    return status;
if (status == HG_META_NEW) {
    /* Read with hg_meta_txn_get(), check expectations, stage puts/deletes,
     * reserve counters if needed, and stage the deterministic result.
     * Check helper return values: 1 is an already-staged business conflict;
     * negative values are errors, never successful operation results. */
}
return hg_meta_txn_commit(&tx, &durable_result);
```

Every nonnegative begin owns a transaction and the serialization mutex until
commit/abort. REPLAY and CONFLICT must still finish: a retry at a later committed
log position needs a durable receipt and applied-position update even when it
does not modify namespace records. Do not expose tentative counters, a previous
result, or success between begin and commit.

Transactions are thread-bound and non-reentrant. Nested begin/lifecycle calls
return EDEADLK. Helpers and commit return EPERM from a different thread; abort
there does nothing. Commit consumes a valid owner-thread transaction even on
failure, sets its pointer to NULL, and leaves the output result unchanged on
error. Successful get buffers belong to the caller (`free()`). A present empty
value is distinct from a missing record (`-ENOENT`).

The engine copies staged values and supports read-your-writes, including deletes
and repeated writes to one key. Limits: 128 bytes each for binary request scope
and ID, 1,024-byte metadata keys, 1 MiB per metadata value/canonical operation,
4,096-byte results, 1,024 staged keys and 4 MiB of staged key/value bytes. The
bounded control records add their small fixed overhead to the RocksDB batch.

## Preconditions, outcomes and serialization

One process-local mutex covers begin, reads, preconditions, staging and persistence.
All engine applications share it. A transaction can require existence, absence,
exact value equality, or a 4/8-byte generation at an explicit offset and endian
order. The engine does not infer native structure offsets or convert legacy values.

The first business conflict discards all tentative metadata and counter writes.
Its deterministic result is still committed with idempotency and position controls.
The first conflict wins; later mutation helpers return 1 without staging changes.
Malformed generation records and invalid API arguments are errors, not invented
business outcomes. Application-specific conflict codes start at 65,536.

| Outcome code | Meaning |
| --- | --- |
| 0 | Operation succeeded |
| 1 | Required record does not exist |
| 2 | Required absence failed |
| 3 | Expected value/generation differs |
| 4 | Counter reservation exhausted its inclusive range |
| 5 | Counter policy differs from its persisted policy |
| 6 | Request identity reused with different canonical contents |
| 65,536..2^32−1 | Caller-defined deterministic business conflicts |

Legacy metadata writers acquire the same mutex and fail with EROFS once controls
are recognized or the store is managed. This includes the old object/namespace,
fingerprint, H2S, block metadata and unused generic increment-helper paths.
Reopen recognizes controls before allowing any such writer, even before recovery
validation. They are not silently redirected to transactions: authoritative routing
remains Commit 6. Legacy record bytes/key layouts and unmanaged-store behavior are
preserved. New writes use WriteBatch, while keeping existing value encodings.

Existing local fragment bytes (`ed`) and fragment-handle counters (`ea`) remain
outside replicated metadata and retain their original implementation. Transaction
metadata keys cannot target these prefixes or NUL-prefixed control keys. Arbitrary
raw RocksDB writes into managed metadata are forbidden outside test-only corruption
injection and the separately reviewed future recovery mechanism. Lifecycle shutdown
does not replace the existing requirement to quiesce physical-data workers.

## Idempotency and applied positions

A binary `(scope, request ID)` identifies an operation. A domain-separated SHA-256
fingerprint covers an explicit u64 length plus the canonical command bytes:
`HGTX.operation.v1 || length_be64 || bytes`. The caller must supply the same
versioned canonical encoding on every replica/retry, including chosen timestamps
and random inputs. No native structure, clock, process ID or local mode enters it.
This fingerprint is transaction control information, unrelated to CAS identity.

The first application records the result and original position. Retrying the same
identity/fingerprint returns those original result bytes, including an original
business conflict even when current state would now satisfy its preconditions.
A different fingerprint produces code 6 without replacing the original request
record. Each later committed retry gets its own receipt; namespace/reference/
allocation mutations are not repeated. `result.replayed` is runtime information;
`result.original_position` remains the first application's position.

The API accepts an actual **entry term and log index**. Terms/indices must be
nonzero, new indices increase, and terms cannot decrease at later positions.
Indices may skip membership/barrier and other non-metadata entries. There is no
synthetic mutation-index generator. The persisted position is the last metadata
command applied, not necessarily libraft's last position after configuration or
barrier entries. The adapter must obtain the actual entry term, not substitute
the current leadership term, and must reconcile state with libraft recovery.

At an index already applied, an exact matching receipt returns the recorded
result with no write or head movement. A missing receipt is ESTALE; a mismatched
term, identity, fingerprint, or regressing term is EUCLEAN. These are application/
recovery errors, not business conflicts or permission to invent a newer index.
Out-of-order concurrent application is rejected; the future Raft adapter must
preserve committed command order. A durable metadata position ahead of compatible
Raft history must stop startup rather than fast-forward consensus state.

## Counter foundation

`hg_meta_txn_reserve_counter()` reserves a contiguous range using a generic binary
counter name. The caller supplies an inclusive `[first_allowed, last_allowed]`
policy; values below `first_allowed`, including zero, are explicitly reserved.
The record stores that policy and the highest reserved value. Bounds cannot
silently change, subtraction checks prevent overflow, and the final u64 value can
be reserved exactly once. Reservations share the metadata/result/position batch
and are discarded on any business conflict or abort.

Allocated ranges are tentative until commit; an allocator must include the chosen
range in its deterministic result so retries can return it. No existing inode
allocation calls this helper. Origin-volume naming, reserved-inode policy, volume
allocation and legacy counter seeding remain Commit 8/separately approved migration.
A missing generic counter is not evidence that a legacy volume has no live IDs.

## Durability and uncertain outcomes

One RocksDB WriteBatch contains all successful metadata puts/deletes and counter
changes, the first request's result record if new, the current entry receipt, and
the applied-position record. Expected conflicts commit only controls. WAL is
explicitly enabled and `sync=1`; success is returned after `rocksdb_write()` confirms
completion. Exact already-durable replay needs no new database write.

Any write error returns EIO and quarantines that handle as UNCERTAIN. It does not
prove rollback: tests simulate an error both before the real write and after real
synchronous persistence. Another begin, applied-position read, or store_open on
that handle is refused with EUCLEAN. The caller must stop acknowledgment, close
and reopen RocksDB, validate controls, then use the original request/position to
determine whether it persisted. No retry loop or guessed success is provided.

Failed preconditions are durable business decisions. Storage errors, malformed
records, allocation failures and invalid positions are negative API errors and
cannot become successful result codes. No partial batch is exposed as a completed
operation. Raw diagnostic readers can observe a fully persisted but unacknowledged
batch; the authoritative engine remains blocked until recovery resolves it.
The FSM caller must stop application on any negative result, never skip to a later
metadata command or independently mark that failed command applied.

## Transaction-control schema v1

All integers below are unsigned big endian. No compiler layout is serialized.
Existing namespace, CAS, placement and fragment encodings remain unchanged.

Every control key starts with the five bytes `00 48 47 54 58` (NUL + `HGTX`),
then key version u8=1 and kind u8. Existing repository key builders start with
ASCII prefixes, so these controls cannot collide with them.

| Kind | Key suffix after the 7-byte header |
| --- | --- |
| 1: manifest | None |
| 2: applied position | None |
| 3: request/result | scope_length:u16, scope bytes, ID_length:u16, ID bytes |
| 4: counter | name_length:u16, name bytes |
| 5: entry receipt | actual log index:u64 |

Value layouts:

* **Manifest, 8 bytes:** ASCII HGTM, schema:u16=1, reserved:u16=0.
* **Applied, 56 bytes:** ASCII HGAP, schema:u16=1, reserved:u16=0, term:u64,
  index:u64, head_receipt_digest:B[32]. Initial term/index/digest are zero.
* **Counter, 32 bytes:** ASCII HGCT, schema:u16=1, reserved:u16=0,
  first_allowed:u64, last_allowed:u64, highest_reserved:u64.
* **Request/result or receipt, 98-byte header plus bytes:** ASCII HGTR,
  schema:u16=1, reserved:u16=0, current term/index (two u64), previous metadata
  term/index (two u64), original term/index (two u64), operation_fingerprint:B[32],
  outcome:u32, result_length:u32, request_key_length:u16, complete request key bytes,
  opaque result bytes. Limits are 267 request-key bytes and 4,096 result bytes.

Request values describe their first occurrence. Receipts describe each actual log
occurrence and link to its predecessor metadata position. The applied record binds
the last receipt with SHA-256 of `HGTX.receipt.v1 || length_be64 || receipt_bytes`.
Recovery checks all versions/lengths/bounds, original-result cross-references, the
ordered receipt chain (permitting index gaps), and its applied head/digest. Missing,
orphaned, malformed or unsupported controls fail without modification. This is not
an adversarial tamper-proof signature or a substitute for matching Raft history.
The first request result and its original receipt must match byte-for-byte,
including their predecessor position; both were created from one value in one batch.

Opening is O(number of retained controls). Receipts and idempotency results are
not pruned in this stage. Future checkpoints must preserve these controls and
counter state while keeping node-local ed/ea data separate. Any retention-floor,
schema or legacy-adoption change requires an explicit reviewed compatibility plan.
Older guard binaries that do not recognize these controls are not safe writers
for a managed store. Do not downgrade or mix such writers with managed metadata;
recognition and write refusal in this version cannot retrofit older executables.

## Commit 4 adapter

[REAL_RAFT.md](REAL_RAFT.md) describes the libraft adapter now invoking this API.
`hg_meta_store_read()` provides mutex-protected managed-store reads without
inventing an application position. The adapter performs a Raft barrier first.
`hg_kv_open_existing()` disables create-if-missing for recovery. These additions
change no transaction-control or legacy metadata formats.

## Raft checkpoint integration (Commit 7)

[CHECKPOINTS.md](CHECKPOINTS.md) describes portable, validated capture/installation.
The metadata applied position still denotes an actual metadata command; a later Raft
checkpoint can include barriers without changing that control record. All request,
result, counter and receipt history survives compaction and atomic restore.

## Typed logical allocation (Commit 8)

[ALLOCATION.md](ALLOCATION.md) uses HGCT v1 counters with versioned HGAC names for
cluster-volume and originating-volume inode scopes. Future creation must compose
reservation and all object/dentry writes inside the same transaction. The internal
reservation command has no normal daemon RPC; allocation integration tests expose
it only through a separately linked administrative bridge.

## S1-3A narrow filesystem staging

The generic NUL/HGFS key prohibition remains. `hive_guard_fs_txn_internal.h` adds
only typed volume/anchor/reserved-root get/create helpers implemented inside the same
transaction engine with shared get/stage/absence checks and resource limits. Actual
volume/bootstrap operations stage allocation and records plus existing controls in
one sync batch after real Raft commitment. See [FILESYSTEM_BOOTSTRAP.md](FILESYSTEM_BOOTSTRAP.md).
No second commit path or arbitrary-key external API is added.

## S1-4A typed ordinary staging

[FILESYSTEM_CREATION.md](FILESYSTEM_CREATION.md) specifies opcode 58, internal approved-
family typed reads and atomic counter/inode/dentry/alias/expected-parent staging.
Generic HGFS/NUL permissions stay unchanged. Reserved-root creation remains restricted;
`hg_meta_txn_fs_create_child` exposes no arbitrary typed overwrite. Late conflicts
roll back all provisional data/counter changes; sync WAL, receipts, actual-position,
idempotency and uncertain-failure behavior reuse the existing transaction engine.

## S1-4B attribute-specific staging

New types reuse existing complete child staging. `hg_meta_txn_fs_setattr` compares exact
expected inode bytes and constructs only permitted mask-selected attr updates, privilege
clearing and checked generation/ctime. It has no generic overwrite, counter or namespace
update. No-op writes controls only; later conflicts discard staged attrs. Same engine,
mutex, sync WAL, uncertain outcome and actual position semantics apply. See
[FILESYSTEM_ATTRIBUTES.md](FILESYSTEM_ATTRIBUTES.md).

## S1-6A complete namespace plans

`hg_meta_txn_fs_namespace` accepts only a complete link/rename command, obtains its own
fixed read-only prepared plan and checks every exact before/absence before staging
all changes. No caller-supplied edits or independent edge deletion API. A conflict after
provisional removal/insertion/inode updates still discards all data. The existing
mutex/resource accounting/sync WAL/results/actual position/fail-stop are reused. See
[FILESYSTEM_NAMESPACE_MUTATIONS.md](FILESYSTEM_NAMESPACE_MUTATIONS.md).
