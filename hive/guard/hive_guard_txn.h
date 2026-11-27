/* Local persistence substrate for committed FSM commands, not a proposal/RPC API.
 * No consensus is performed here. Positions and canonical bytes come from the
 * future Raft adapter. All modes use this same engine. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HG_META_MAX_IDENTITY 128u
#define HG_META_MAX_KEY 1024u
#define HG_META_MAX_VALUE (1024u * 1024u)
#define HG_META_MAX_RESULT 4096u
#define HG_META_MAX_WRITES 1024u
#define HG_META_MAX_BATCH_BYTES (4u * 1024u * 1024u)

struct hg_meta_position { uint64_t term, index; };
struct hg_meta_identity {
    const void *scope; size_t scope_length;
    const void *request; size_t request_length;
};
enum hg_meta_begin_status { HG_META_NEW, HG_META_REPLAY, HG_META_CONFLICT };
enum hg_meta_outcome {
    HG_META_OK = 0,
    HG_META_EXPECT_EXISTS = 1,
    HG_META_EXPECT_ABSENT = 2,
    HG_META_EXPECT_VALUE = 3,
    HG_META_COUNTER_EXHAUSTED = 4,
    HG_META_COUNTER_POLICY = 5,
    HG_META_REQUEST_REUSED = 6,
    HG_META_APPLICATION_CONFLICT = 65536
};
struct hg_meta_result {
    uint32_t code;
    struct hg_meta_position original_position;
    bool replayed;
    size_t length;
    uint8_t data[HG_META_MAX_RESULT];
};
struct hg_meta_txn;

/* Uses hg_kv_init's existing database. Explicit initialization requires an empty
 * database; open is read-only and verifies the complete control-record chain.
 * No legacy adoption, identity allocation or migration is provided. */
int hg_meta_store_initialize(void);
int hg_meta_store_open(void);
int hg_meta_store_applied(struct hg_meta_position *out);

/* Nonnegative begin results own a transaction and its serialization lock. Only
 * HG_META_NEW requires application. REPLAY/CONFLICT still require commit to
 * durably account for a later log position. Never expose a result before commit.
 * Negative errors leave *out NULL. Index gaps are allowed; zero positions aren't. */
/* A transaction is bound to the thread that began it. Do not nest transactions
 * or store lifecycle calls; same-thread nesting returns -EDEADLK. */
int hg_meta_txn_begin(struct hg_meta_position position,
                       const struct hg_meta_identity *identity,
                       const void *canonical_operation, size_t operation_length,
                       struct hg_meta_txn **out);
/* get is read-your-writes; success buffers belong to the caller (free()). Missing
 * records return -ENOENT. Metadata keys cannot target control or ed/ea records. */
int hg_meta_txn_get(struct hg_meta_txn *tx, const void *key, size_t key_length,
                     uint8_t **out, size_t *length);
int hg_meta_txn_put(struct hg_meta_txn *tx, const void *key, size_t key_length,
                     const void *value, size_t length);
int hg_meta_txn_delete(struct hg_meta_txn *tx, const void *key, size_t key_length);
enum hg_meta_expectation { HG_META_EXISTS, HG_META_ABSENT, HG_META_VALUE_EQUALS };
/* 1 means a deterministic conflict was staged; it is not an I/O error. */
int hg_meta_txn_expect(struct hg_meta_txn *tx, const void *key, size_t key_length,
                        enum hg_meta_expectation expectation,
                        const void *expected, size_t length);
int hg_meta_txn_expect_generation(struct hg_meta_txn *tx, const void *key,
                                   size_t key_length, size_t offset, unsigned width,
                                   bool little_endian, uint64_t expected);
/* Generic high-water reservation only. Values 0..first_allowed-1 are explicitly
 * reserved. The inclusive policy bounds are persisted and cannot silently change.
 * No existing inode allocation path invokes this helper. */
int hg_meta_txn_reserve_counter(struct hg_meta_txn *tx, const void *name, size_t length,
                                 uint64_t first_allowed, uint64_t last_allowed,
                                 uint64_t count, uint64_t *first);
int hg_meta_txn_set_result(struct hg_meta_txn *tx, uint32_t code,
                            const void *result, size_t length);
/* Owner-thread calls consume *tx on success or error. Wrong-thread commit returns
 * -EPERM without consuming it; wrong-thread abort has no effect.
 * Success means durable result.code (which can
 * be a business conflict); storage errors are negative and leave *out unchanged.
 * Any write error blocks the engine until database close/reopen and store_open;
 * an error does not prove rollback. There is no blind retry on the same handle. */
int hg_meta_txn_commit(struct hg_meta_txn **tx, struct hg_meta_result *out);
void hg_meta_txn_abort(struct hg_meta_txn **tx);

/* Read-only managed-store access. A Raft barrier is the adapter's responsibility. */
int hg_meta_store_read(const void *key, size_t key_length, uint8_t **out, size_t *length);

/* Diagnostic digest of all authoritative records and controls, excluding ed/ea
 * physical data. Position and ordered record bytes share the metadata lock. */
int hg_meta_store_digest(uint8_t digest[32], struct hg_meta_position *position);

/* Read-only startup check of typed allocation scopes against this cluster. */
int hg_meta_store_validate_counters(uint64_t cluster);
