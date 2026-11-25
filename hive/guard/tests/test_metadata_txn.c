#include "../hive_guard_txn.h"
#include "../hive_guard_kv.h"
#include "../hive_guard_kv_internal.h"

#include <assert.h>
#include <endian.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* Fail before the real write, or after it persisted but before its outcome is
 * returned. All successful writes still use the actual RocksDB implementation. */
enum { NORMAL, FAIL_BEFORE, FAIL_AFTER, KILL_BEFORE, KILL_AFTER };
static atomic_int injection;
static atomic_uint writes;
static atomic_bool verify_sync = true;
void __real_rocksdb_write(rocksdb_t *, const rocksdb_writeoptions_t *, rocksdb_writebatch_t *, char **);
void __wrap_rocksdb_write(rocksdb_t *db, const rocksdb_writeoptions_t *options,
                          rocksdb_writebatch_t *batch, char **error)
{
    if (atomic_load(&verify_sync)) {
        assert(rocksdb_writeoptions_get_sync((rocksdb_writeoptions_t *)options) == 1);
        assert(rocksdb_writeoptions_get_disable_WAL((rocksdb_writeoptions_t *)options) == 0);
    }
    atomic_fetch_add(&writes, 1);
    int action = atomic_exchange(&injection, NORMAL);
    if (action == KILL_BEFORE) raise(SIGKILL);
    if (action == FAIL_BEFORE) { *error = strdup("injected pre-write failure"); assert(*error); return; }
    __real_rocksdb_write(db, options, batch, error);
    if (action == KILL_AFTER) { assert(!*error); raise(SIGKILL); }
    if (action == FAIL_AFTER) { assert(!*error); *error = strdup("injected lost write outcome"); assert(*error); }
}

static char root[1024];
static const char *self;
/* Read-only observation handle; tests own its lifecycle and never close it while
 * observing. This lets readers inspect committed data while a txn holds the
 * authoritative-write mutex, without recursively acquiring that mutex. */
static rocksdb_t *observation_db;
static void observe_handle(void)
{ observation_db = hg_kv_metadata_lock(); assert(observation_db); hg_kv_metadata_unlock(); }
static void path_for(const char *name, char path[1200])
{ assert(snprintf(path, 1200, "%s/%s", root, name) < 1200); }
static void fresh(const char *name)
{
    char path[1200]; path_for(name, path);
    assert(hg_kv_init(path) == 0);
    assert(hg_meta_store_initialize() == 0);
    observe_handle();
    struct hg_meta_position p;
    assert(hg_meta_store_applied(&p) == 0 && p.term == 0 && p.index == 0);
}
static void reopen(const char *name)
{
    char path[1200]; path_for(name, path);
    hg_kv_shutdown(); assert(hg_kv_init(path) == 0);
    assert(hg_meta_store_open() == 0);
    observe_handle();
}
static int begin_at(uint64_t term, uint64_t index, const char *request, const char *operation, struct hg_meta_txn **tx)
{
    struct hg_meta_identity id = {"test-volume", 11, request, strlen(request)};
    return hg_meta_txn_begin((struct hg_meta_position){term,index}, &id, operation, strlen(operation), tx);
}
static struct hg_meta_txn *begin(uint64_t index, const char *request)
{
    struct hg_meta_txn *tx;
    assert(begin_at(1, index, request, request, &tx) == HG_META_NEW);
    return tx;
}
static struct hg_meta_result commit(struct hg_meta_txn **tx)
{
    struct hg_meta_result result;
    assert(hg_meta_txn_commit(tx, &result) == 0 && !*tx);
    return result;
}
static void put(struct hg_meta_txn *tx, const char *key, const char *value)
{ assert(hg_meta_txn_put(tx, key, strlen(key), value, strlen(value)) == 0); }
static void expect_record(const char *key, const void *value, size_t length)
{
    rocksdb_t *db = observation_db;
    assert(db);
    rocksdb_readoptions_t *read = rocksdb_readoptions_create();
    char *error = NULL;
    rocksdb_pinnableslice_t *found = rocksdb_get_pinned(db, read, key, strlen(key), &error);
    assert(!error);
    if (!value) assert(!found);
    else {
        assert(found);
        size_t n; const char *bytes = rocksdb_pinnableslice_value(found, &n);
        assert(n == length && (!n || !memcmp(bytes, value, n)));
    }
    if (found) rocksdb_pinnableslice_destroy(found);
    rocksdb_readoptions_destroy(read);
}
static void expect_position(uint64_t term, uint64_t index)
{
    struct hg_meta_position p;
    assert(hg_meta_store_applied(&p) == 0 && p.term == term && p.index == index);
}
static void encode_u64(uint8_t out[8], uint64_t n)
{ for (unsigned i = 0; i < 8; ++i) out[i] = (uint8_t)(n >> (56 - i * 8)); }
static uint64_t decode_u64(const uint8_t *in)
{ uint64_t n = 0; for (unsigned i = 0; i < 8; ++i) n = (n << 8) | in[i]; return n; }

static void pairs_and_preconditions(void)
{
    fresh("pairs");
    struct hg_meta_txn *tx = begin(7, "create-pair");
    assert(hg_meta_txn_expect(tx, "inode:representative", 20, HG_META_ABSENT, NULL, 0) == 0);
    put(tx, "inode:representative", "inode-v1"); put(tx, "dentry:representative", "child-id");
    expect_record("inode:representative", NULL, 0);
    expect_record("dentry:representative", NULL, 0);
    uint8_t *value; size_t length;
    assert(hg_meta_txn_get(tx, "inode:representative", 20, &value, &length) == 0);
    assert(length == 8 && !memcmp(value, "inode-v1", 8)); free(value);
    unsigned before = atomic_load(&writes);
    struct hg_meta_result result = commit(&tx);
    assert(result.code == HG_META_OK && !result.replayed && atomic_load(&writes) == before + 1);
    expect_record("inode:representative", "inode-v1", 8); expect_record("dentry:representative", "child-id", 8);
    expect_position(1, 7);

    tx = begin(13, "failed-create");
    put(tx, "inode:orphan", "must-not-persist");
    uint64_t first;
    assert(hg_meta_txn_reserve_counter(tx, "generic", 7, 12, 20, 1, &first) == 0 && first == 12);
    assert(hg_meta_txn_expect(tx, "missing-parent", 14, HG_META_EXISTS, NULL, 0) == 1);
    assert(hg_meta_txn_put(tx, "dentry:orphan", 13, "child", 5) == 1);
    result = commit(&tx); assert(result.code == HG_META_EXPECT_EXISTS);
    expect_record("inode:orphan", NULL, 0); expect_record("dentry:orphan", NULL, 0); expect_position(1, 13);

    tx = begin(20, "counter-not-consumed");
    assert(hg_meta_txn_reserve_counter(tx, "generic", 7, 12, 20, 1, &first) == 0 && first == 12);
    uint8_t generation[] = {0,0,0,7, 8,0,0,0};
    assert(hg_meta_txn_put(tx, "generation", 10, generation, sizeof(generation)) == 0);
    assert(hg_meta_txn_expect_generation(tx, "generation", 10, 0, 4, false, 7) == 0);
    assert(hg_meta_txn_expect_generation(tx, "generation", 10, 4, 4, true, 8) == 0);
    assert(hg_meta_txn_set_result(tx, 0, "allocated", 9) == 0);
    assert(commit(&tx).code == 0);

    tx = begin(21, "generation-conflict");
    put(tx, "inode:orphan", "tentative");
    assert(hg_meta_txn_expect_generation(tx, "generation", 10, 0, 4, false, 9) == 1);
    assert(commit(&tx).code == HG_META_EXPECT_VALUE); expect_record("inode:orphan", NULL, 0);
    tx = begin(22, "exists-conflict");
    assert(hg_meta_txn_expect(tx, "generation", 10, HG_META_ABSENT, NULL, 0) == 1);
    assert(commit(&tx).code == HG_META_EXPECT_ABSENT);
    tx = begin(23, "value-conflict");
    assert(hg_meta_txn_expect(tx, "generation", 10, HG_META_VALUE_EQUALS, "wrong", 5) == 1);
    assert(commit(&tx).code == HG_META_EXPECT_VALUE);

    tx = begin(40, "mixed");
    assert(hg_meta_txn_delete(tx, "inode:representative", 20) == 0);
    put(tx, "replacement", "new");
    assert(hg_meta_txn_put(tx, "empty", 5, NULL, 0) == 0);
    assert(hg_meta_txn_expect(tx, "empty", 5, HG_META_EXISTS, NULL, 0) == 0);
    assert(commit(&tx).code == 0);
    expect_record("inode:representative", NULL, 0); expect_record("replacement", "new", 3); expect_record("empty", "", 0);
    tx = begin(41, "multi-delete");
    assert(hg_meta_txn_delete(tx, "replacement", 11) == 0);
    assert(hg_meta_txn_delete(tx, "dentry:representative", 21) == 0);
    assert(hg_meta_txn_get(tx, "replacement", 11, &value, &length) == -ENOENT);
    assert(commit(&tx).code == 0);
    expect_record("replacement", NULL, 0); expect_record("dentry:representative", NULL, 0);
    tx = begin(42, "make-parent-later"); put(tx, "missing-parent", "now-present"); assert(commit(&tx).code == 0);
    assert(begin_at(1, 50, "failed-create", "failed-create", &tx) == HG_META_REPLAY);
    assert(commit(&tx).code == HG_META_EXPECT_EXISTS); /* Original conflict survives changed state. */
    expect_record("inode:orphan", NULL, 0); expect_record("dentry:orphan", NULL, 0);
    reopen("pairs"); expect_position(1, 50); hg_kv_shutdown();
    puts("PASS atomic multi-key put/delete/mixed batches, read-your-writes, failed create pairs, generations and deterministic preconditions");
}

static void replay_and_counters(void)
{
    fresh("replay");
    struct hg_meta_txn *tx = begin(50, "reserve");
    uint64_t first;
    assert(hg_meta_txn_reserve_counter(tx, "boundary", 8, UINT64_MAX - 1, UINT64_MAX, 2, &first) == 0 && first == UINT64_MAX - 1);
    assert(hg_meta_txn_reserve_counter(tx, "ordinary", 8, 12, 100, 1, &first) == 0 && first == 12);
    uint8_t encoded[8]; encode_u64(encoded, first);
    assert(hg_meta_txn_set_result(tx, 0, encoded, 8) == 0);
    uint8_t refs[8]; encode_u64(refs, 1);
    assert(hg_meta_txn_put(tx, "content.refs", 12, refs, 8) == 0);
    struct hg_meta_result original = commit(&tx); assert(original.original_position.index == 50);
    unsigned before = atomic_load(&writes);
    assert(begin_at(1, 50, "reserve", "reserve", &tx) == HG_META_REPLAY);
    assert(hg_meta_txn_reserve_counter(tx, "ordinary", 8, 12, 100, 1, &first) == 1);
    struct hg_meta_result replayed = commit(&tx);
    assert(replayed.replayed && replayed.length == 8 && !memcmp(replayed.data, original.data, 8));
    assert(atomic_load(&writes) == before);
    reopen("replay"); expect_position(1, 50);
    assert(begin_at(2, 100, "reserve", "reserve", &tx) == HG_META_REPLAY);
    assert(hg_meta_txn_put(tx, "must-not-write", 14, refs, 8) == 1);
    replayed = commit(&tx); assert(replayed.original_position.index == 50 && decode_u64(replayed.data) == 12);
    expect_record("content.refs", refs, 8); expect_record("must-not-write", NULL, 0); expect_position(2, 100);

    assert(begin_at(2, 150, "reserve", "different-operation", &tx) == HG_META_CONFLICT);
    assert(commit(&tx).code == HG_META_REQUEST_REUSED); expect_position(2, 150);
    assert(begin_at(2, 150, "reserve", "different-operation", &tx) == HG_META_CONFLICT);
    assert(commit(&tx).code == HG_META_REQUEST_REUSED);
    assert(begin_at(2, 200, "reserve", "reserve", &tx) == HG_META_REPLAY);
    assert(commit(&tx).code == HG_META_OK);

    assert(begin_at(2, 300, "exhausted", "exhausted", &tx) == HG_META_NEW);
    assert(hg_meta_txn_reserve_counter(tx, "boundary", 8, UINT64_MAX - 1, UINT64_MAX, 1, &first) == 1);
    assert(commit(&tx).code == HG_META_COUNTER_EXHAUSTED);
    assert(begin_at(2, 310, "policy", "policy", &tx) == HG_META_NEW);
    assert(hg_meta_txn_reserve_counter(tx, "ordinary", 8, 13, 100, 1, &first) == 1);
    assert(commit(&tx).code == HG_META_COUNTER_POLICY);
    assert(begin_at(2, 320, "next", "next", &tx) == HG_META_NEW);
    assert(hg_meta_txn_reserve_counter(tx, "ordinary", 8, 12, 100, 1, &first) == 0 && first == 13);
    assert(commit(&tx).code == 0);
    assert(begin_at(2, 400, "business", "business", &tx) == HG_META_NEW);
    put(tx, "inode:orphan", "discard");
    assert(hg_meta_txn_set_result(tx, HG_META_APPLICATION_CONFLICT + 7, "business-detail", 15) == 0);
    struct hg_meta_result conflict_result = commit(&tx); assert(conflict_result.code == HG_META_APPLICATION_CONFLICT + 7);
    reopen("replay");
    assert(begin_at(3, 500, "business", "business", &tx) == HG_META_REPLAY);
    replayed = commit(&tx);
    assert(replayed.code == conflict_result.code && replayed.length == conflict_result.length &&
           !memcmp(replayed.data, conflict_result.data, replayed.length));
    expect_record("inode:orphan", NULL, 0);

    assert(begin_at(3, 499, "missing-receipt", "missing-receipt", &tx) == -ESTALE && !tx);
    assert(begin_at(3, 50, "reserve", "reserve", &tx) == -EUCLEAN && !tx);
    assert(begin_at(1, 600, "term-regression", "term-regression", &tx) == -EUCLEAN && !tx);
    assert(begin_at(0, 600, "zero", "zero", &tx) == -EINVAL && !tx);
    assert(begin_at(3, 0, "zero", "zero", &tx) == -EINVAL && !tx);
    assert(begin_at(3, 500, "business", "changed", &tx) == -EUCLEAN && !tx);
    expect_position(3, 500);
    hg_kv_shutdown();
    puts("PASS idempotency after reopen, duplicate application, request reuse, gaps, terms, overflow and reference/counter replay safety");
}

static void failures(void)
{
    fresh("failures");
    for (int action = FAIL_BEFORE; action <= FAIL_AFTER; ++action) {
        const char *id = action == FAIL_BEFORE ? "before" : "after";
        struct hg_meta_txn *tx = begin(action == FAIL_BEFORE ? 10 : 20, id);
        put(tx, "inode:pair", id); put(tx, "dentry:pair", id);
        uint64_t first;
        assert(hg_meta_txn_reserve_counter(tx, "failure-counter", 15, 12, 100, 1, &first) == 0);
        struct hg_meta_result result, saved;
        memset(&result, 0xa5, sizeof(result)); saved = result;
        atomic_store(&injection, action);
        assert(hg_meta_txn_commit(&tx, &result) == -EIO && !tx);
        assert(!memcmp(&result, &saved, sizeof(result)));
        assert(begin_at(1, 30, "blocked", "blocked", &tx) == -EUCLEAN && !tx);
        assert(hg_meta_store_open() == -EUCLEAN);
        struct hg_meta_position p;
        assert(hg_meta_store_applied(&p) == -EUCLEAN);
        reopen("failures");
        if (action == FAIL_BEFORE) {
            expect_position(0, 0); expect_record("inode:pair", NULL, 0); expect_record("dentry:pair", NULL, 0);
            tx = begin(10, id);
            assert(hg_meta_txn_reserve_counter(tx, "failure-counter", 15, 12, 100, 1, &first) == 0 && first == 12);
            put(tx, "inode:pair", id); put(tx, "dentry:pair", id); assert(commit(&tx).code == 0);
        } else {
            expect_position(1, 20); expect_record("inode:pair", "after", 5); expect_record("dentry:pair", "after", 5);
            assert(begin_at(1, 20, id, id, &tx) == HG_META_REPLAY); assert(commit(&tx).replayed);
        }
    }
    struct hg_meta_txn *tx = begin(30, "check-no-double-reservation");
    uint64_t first;
    assert(hg_meta_txn_reserve_counter(tx, "failure-counter", 15, 12, 100, 1, &first) == 0 && first == 14);
    assert(commit(&tx).code == 0); hg_kv_shutdown();
    puts("PASS write errors before/after real persistence, poisoned-handle refusal, mandatory reopen, durable-result verification and safe retry");
}

struct concurrent { unsigned n; int status; uint64_t allocated; };
static void *concurrent_apply(void *arg)
{
    struct concurrent *c = arg;
    char id[32]; snprintf(id, sizeof(id), "request-%u", c->n);
    struct hg_meta_txn *tx;
    c->status = begin_at(1, 100 + c->n, id, id, &tx);
    if (c->status < 0) { assert(c->status == -ESTALE); return NULL; }
    assert(c->status == HG_META_NEW);
    assert(hg_meta_txn_reserve_counter(tx, "concurrent", 10, 12, 1000, 1, &c->allocated) == 0);
    uint8_t *old; size_t length; uint64_t refs = 0;
    int rc = hg_meta_txn_get(tx, "refs", 4, &old, &length);
    if (!rc) { assert(length == 8); refs = decode_u64(old); free(old); }
    else assert(rc == -ENOENT);
    uint8_t encoded[8]; encode_u64(encoded, refs + 1);
    assert(hg_meta_txn_put(tx, "refs", 4, encoded, 8) == 0);
    char key[40]; snprintf(key, sizeof(key), "inode:%u", c->n); put(tx, key, id);
    snprintf(key, sizeof(key), "dentry:%u", c->n); put(tx, key, id);
    c->status = (int)commit(&tx).code;
    return NULL;
}

static atomic_bool attempted, entered;
static void *contender(void *unused)
{
    (void)unused;
    atomic_store(&attempted, true);
    struct hg_meta_txn *tx = begin(1001, "contender");
    atomic_store(&entered, true);
    assert(hg_meta_txn_expect(tx, "exclusive-name", 14, HG_META_ABSENT, NULL, 0) == 1);
    assert(commit(&tx).code == HG_META_EXPECT_ABSENT);
    return NULL;
}

static void concurrency(void)
{
    fresh("concurrency");
    enum { COUNT = 32 };
    pthread_t threads[COUNT]; struct concurrent calls[COUNT];
    for (unsigned i = 0; i < COUNT; ++i) {
        calls[i] = (struct concurrent){.n = i};
        assert(!pthread_create(&threads[i], NULL, concurrent_apply, &calls[i]));
    }
    unsigned accepted = 0;
    for (unsigned i = 0; i < COUNT; ++i) {
        assert(!pthread_join(threads[i], NULL));
        if (calls[i].status < 0) continue;
        ++accepted;
        assert(calls[i].allocated >= 12);
        for (unsigned j = 0; j < i; ++j)
            if (calls[j].status == 0) assert(calls[i].allocated != calls[j].allocated);
    }
    assert(accepted);
    uint8_t encoded[8]; encode_u64(encoded, accepted); expect_record("refs", encoded, 8);
    expect_position(1, 131);
    struct hg_meta_txn *tx = begin(1000, "first-contender");
    assert(hg_meta_txn_expect(tx, "exclusive-name", 14, HG_META_ABSENT, NULL, 0) == 0);
    pthread_t other; assert(!pthread_create(&other, NULL, contender, NULL));
    while (!atomic_load(&attempted)) sched_yield();
    assert(!atomic_load(&entered));
    put(tx, "exclusive-name", "winner"); assert(commit(&tx).code == 0);
    assert(!pthread_join(other, NULL)); assert(atomic_load(&entered));
    reopen("concurrency"); expect_position(1, 1001); hg_kv_shutdown();
    puts("PASS concurrent applications: serialized reservations and references, ordered preconditions, stale out-of-order positions rejected");
}

static void crash_child(const char *name, int action)
{
    char path[1200]; path_for(name, path);
    assert(hg_kv_init(path) == 0 && hg_meta_store_open() == 0);
    struct hg_meta_txn *tx = begin(77, "crash-request");
    put(tx, "inode:crash", "present"); put(tx, "dentry:crash", "present");
    uint64_t first;
    assert(hg_meta_txn_reserve_counter(tx, "crash-counter", 13, 12, 100, 1, &first) == 0 && first == 12);
    uint8_t result[8]; encode_u64(result, first); assert(hg_meta_txn_set_result(tx, 0, result, 8) == 0);
    atomic_store(&injection, action);
    commit(&tx);
    abort();
}
static void crashes(void)
{
    for (int action = KILL_BEFORE; action <= KILL_AFTER; ++action) {
        const char *name = action == KILL_BEFORE ? "kill-before" : "kill-after";
        fresh(name); hg_kv_shutdown();
        pid_t pid = fork(); assert(pid >= 0);
        if (!pid) {
            char mode[16]; snprintf(mode, sizeof(mode), "%d", action);
            execl(self, self, root, "--crash", name, mode, (char *)NULL);
            _exit(127);
        }
        int status; assert(waitpid(pid, &status, 0) == pid && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
        reopen(name);
        struct hg_meta_txn *tx;
        if (action == KILL_BEFORE) {
            expect_position(0, 0); expect_record("inode:crash", NULL, 0); expect_record("dentry:crash", NULL, 0);
            assert(begin_at(1, 77, "crash-request", "crash-request", &tx) == HG_META_NEW);
            uint64_t first;
            assert(hg_meta_txn_reserve_counter(tx, "crash-counter", 13, 12, 100, 1, &first) == 0 && first == 12);
            hg_meta_txn_abort(&tx);
        } else {
            expect_position(1, 77); expect_record("inode:crash", "present", 7); expect_record("dentry:crash", "present", 7);
            assert(begin_at(1, 77, "crash-request", "crash-request", &tx) == HG_META_REPLAY);
            struct hg_meta_result result = commit(&tx); assert(result.length == 8 && decode_u64(result.data) == 12);
            tx = begin(100, "after-restart");
            uint64_t first;
            assert(hg_meta_txn_reserve_counter(tx, "crash-counter", 13, 12, 100, 1, &first) == 0 && first == 13);
            assert(commit(&tx).code == 0);
        }
        hg_kv_shutdown();
    }
    puts("PASS SIGKILL immediately before persistence and after synchronous persistence; atomic pairs, position and idempotency recover together");
}

static void *wrong_thread(void *arg)
{
    struct hg_meta_txn *tx = arg, *alias = tx;
    assert(hg_meta_txn_put(tx, "wrong-thread", 12, "x", 1) == -EPERM);
    struct hg_meta_result result;
    assert(hg_meta_txn_commit(&alias, &result) == -EPERM && alias == tx);
    hg_meta_txn_abort(&alias); assert(alias == tx);
    return NULL;
}

static void ownership_and_legacy(void)
{
    char path[1200]; path_for("unmanaged-legacy", path);
    assert(hg_kv_init(path) == 0);
    struct hifs_inode_wire legacy = {0}, loaded;
    legacy.i_ino = htole64(42); legacy.i_size = htole64(1234);
    legacy.i_hash_reserved = htole16(0xbeef); memset(legacy.__pad, 0xa5, sizeof(legacy.__pad));
    atomic_store(&verify_sync, false);
    assert(hg_kv_put_volume_inode(19, &legacy) == 0);
    atomic_store(&verify_sync, true);
    unsigned before = atomic_load(&writes);
    assert(hg_meta_store_initialize() == -ENOTEMPTY);
    assert(hg_meta_store_open() == -ENODATA);
    assert(atomic_load(&writes) == before);
    hg_kv_shutdown(); assert(hg_kv_init(path) == 0);
    assert(hg_kv_get_volume_inode(19, 42, &loaded) == 0 && !memcmp(&legacy, &loaded, sizeof(legacy)));
    assert(hg_meta_store_open() == -ENODATA); hg_kv_shutdown();

    fresh("managed-legacy");
    struct hg_meta_txn *tx = begin(7, "legacy-layout");
    uint8_t key[18] = {'i','w'};
    uint64_t volume = htole64(19), inode = htole64(42);
    memcpy(key + 2, &volume, 8); memcpy(key + 10, &inode, 8);
    assert(hg_meta_txn_put(tx, key, sizeof(key), &legacy, sizeof(legacy)) == 0);
    assert(hg_kv_put_volume_inode(19, &legacy) == -EROFS);
    struct hg_meta_txn *nested = (void *)1;
    assert(begin_at(1, 8, "nested", "nested", &nested) == -EDEADLK && !nested);
    assert(hg_meta_store_open() == -EDEADLK && hg_meta_store_initialize() == -EDEADLK);
    struct hg_meta_position p; assert(hg_meta_store_applied(&p) == -EDEADLK);
    pthread_t wrong; assert(!pthread_create(&wrong, NULL, wrong_thread, tx)); assert(!pthread_join(wrong, NULL));
    assert(commit(&tx).code == 0);
    assert(hg_kv_get_volume_inode(19, 42, &loaded) == 0 && !memcmp(&legacy, &loaded, sizeof(legacy)));
    assert(hg_kv_put_volume_inode(19, &legacy) == -EROFS);
    struct H2SEntry h2s = {0}; uint8_t hash[32] = {0};
    assert(hg_kv_put_h2s(1, hash, &h2s) == -EROFS);
    assert(hg_kv_delete_dentry_ptr(19, 42, 1) == -EROFS);
    /* Existing physical data and fragment counters remain local, not metadata. */
    assert(hg_kv_put_estripe_chunk(1, (uint8_t *)"physical", 8) == 0);
    uint64_t fragment; assert(hg_kv_alloc_estripe_id(1, &fragment) == 0 && fragment != 0);
    path_for("managed-legacy", path);
    hg_kv_shutdown(); assert(hg_kv_init(path) == 0);
    assert(hg_kv_put_volume_inode(19, &legacy) == -EROFS);
    assert(hg_meta_store_open() == 0);
    assert(hg_kv_get_volume_inode(19, 42, &loaded) == 0 && !memcmp(&legacy, &loaded, sizeof(legacy)));
    hg_kv_shutdown();
    puts("PASS legacy store refusal and record preservation, managed-writer barriers, nested/thread misuse and separate local fragments");
}

static atomic_bool snapshot_stop;
static atomic_uint snapshot_reads;
static void *snapshot_reader(void *unused)
{
    (void)unused;
    do {
        rocksdb_readoptions_t *read = rocksdb_readoptions_create();
        const rocksdb_snapshot_t *snapshot = rocksdb_create_snapshot(observation_db);
        rocksdb_readoptions_set_snapshot(read, snapshot);
        size_t alen, blen; char *error = NULL;
        char *a = rocksdb_get(observation_db, read, "snapshot:a", 10, &alen, &error); assert(!error && a);
        char *b = rocksdb_get(observation_db, read, "snapshot:b", 10, &blen, &error); assert(!error && b);
        assert(alen == 8 && blen == 8 && !memcmp(a, b, 8));
        rocksdb_free(a); rocksdb_free(b); rocksdb_readoptions_destroy(read); rocksdb_release_snapshot(observation_db, snapshot);
        atomic_fetch_add(&snapshot_reads, 1);
    } while (!atomic_load(&snapshot_stop));
    return NULL;
}

static void atomic_observation(void)
{
    fresh("snapshot-observation");
    struct hg_meta_txn *tx = begin(1, "initial-pair"); uint8_t value[8] = {0};
    assert(hg_meta_txn_put(tx, "snapshot:a", 10, value, 8) == 0 && hg_meta_txn_put(tx, "snapshot:b", 10, value, 8) == 0);
    assert(commit(&tx).code == 0);
    pthread_t reader; assert(!pthread_create(&reader, NULL, snapshot_reader, NULL));
    for (unsigned i = 2; i <= 64; ++i) {
        char request[32]; snprintf(request, sizeof(request), "snapshot-%u", i);
        tx = begin(i, request); encode_u64(value, i);
        assert(hg_meta_txn_put(tx, "snapshot:a", 10, value, 8) == 0 && hg_meta_txn_put(tx, "snapshot:b", 10, value, 8) == 0);
        assert(commit(&tx).code == 0);
    }
    atomic_store(&snapshot_stop, true); assert(!pthread_join(reader, NULL)); assert(atomic_load(&snapshot_reads));
    reopen("snapshot-observation"); expect_position(1, 64); hg_kv_shutdown();
    puts("PASS concurrent RocksDB snapshot readers never observe half of a committed metadata pair");
}

/* Raw edits are test-only corruption injection into a closed isolated database. */
static void raw_edit(const char *name, const uint8_t *key, size_t klen,
                       const uint8_t *value, size_t length, bool remove)
{
    char path[1200]; path_for(name, path);
    rocksdb_options_t *options = rocksdb_options_create();
    char *error = NULL; rocksdb_t *db = rocksdb_open(options, path, &error); assert(db && !error);
    rocksdb_writeoptions_t *write = rocksdb_writeoptions_create(); rocksdb_writeoptions_set_sync(write, 1);
    if (remove) rocksdb_delete(db, write, (char *)key, klen, &error);
    else rocksdb_put(db, write, (char *)key, klen, (char *)value, length, &error);
    assert(!error); rocksdb_writeoptions_destroy(write); rocksdb_close(db); rocksdb_options_destroy(options);
}
static uint8_t *read_control(const uint8_t *key, size_t klen, size_t *length)
{
    rocksdb_readoptions_t *read = rocksdb_readoptions_create();
    char *error = NULL;
    uint8_t *value = (uint8_t *)rocksdb_get(observation_db, read, (char *)key, klen, length, &error);
    assert(!error && value); rocksdb_readoptions_destroy(read);
    return value;
}

static void corrupted_recovery(void)
{
    for (unsigned kind = 0; kind < 9; ++kind) {
        char name[32]; snprintf(name, sizeof(name), "corrupt-%u", kind); fresh(name);
        struct hg_meta_txn *tx = begin(7, "record"); put(tx, "legacy-preserve", "bytes");
        uint64_t first; assert(hg_meta_txn_reserve_counter(tx, "c", 1, 12, 100, 1, &first) == 0);
        assert(commit(&tx).code == 0);
        uint8_t applied[] = {0,'H','G','T','X',1,2};
        uint8_t receipt[15] = {0,'H','G','T','X',1,5}; encode_u64(receipt + 7, 7);
        uint8_t counter[] = {0,'H','G','T','X',1,4,0,1,'c'};
        uint8_t new_version[] = {0,'H','G','T','X',2,1};
        uint8_t request_key[28] = {0,'H','G','T','X',1,3,0,11};
        memcpy(request_key + 9, "test-volume", 11); request_key[21] = 6; memcpy(request_key + 22, "record", 6);
        const uint8_t *key = kind <= 2 ? applied : kind <= 5 ? receipt : kind == 6 ? counter : kind == 7 ? new_version : request_key;
        size_t klen = kind <= 2 ? sizeof(applied) : kind <= 5 ? sizeof(receipt) : kind == 6 ? sizeof(counter) : kind == 7 ? sizeof(new_version) : sizeof(request_key);
        size_t length = 0;
        uint8_t *value = kind == 7 ? (uint8_t *)strdup("future") : read_control(key, klen, &length);
        if (kind == 7) length = 6;
        else if (kind == 0) value[5] = 2; /* unsupported record version */
        else if (kind == 1) --length;
        else if (kind == 2) value[23] = 8; /* AP disagrees with receipt head */
        else if (kind == 3) value[0] = 'X';
        else if (kind == 5) { /* receipt not accounted for by AP */
            encode_u64(receipt + 7, 8); encode_u64(value + 16, 8);
            encode_u64(value + 24, 1); encode_u64(value + 32, 7);
        } else if (kind == 6) value[7] = 1;
        else if (kind == 8) { encode_u64(value + 24, 1); encode_u64(value + 32, 1); }
        hg_kv_shutdown(); raw_edit(name, key, klen, value, length, kind == 4); free(value);
        char path[1200]; path_for(name, path); assert(hg_kv_init(path) == 0); observe_handle();
        struct hifs_inode_wire inode = {0}; assert(hg_kv_put_volume_inode(19, &inode) == -EROFS);
        unsigned before = atomic_load(&writes);
        assert(hg_meta_store_open() < 0 && atomic_load(&writes) == before);
        struct hg_meta_position position; assert(hg_meta_store_applied(&position) == -EUCLEAN);
        expect_record("legacy-preserve", "bytes", 5);
        assert(hg_meta_store_initialize() == -EEXIST);
        hg_kv_shutdown();
    }
    puts("PASS malformed/truncated/future control records, missing/orphan receipts and applied-position mismatches refuse recovery without writes");
}

static void bounds_and_identities(void)
{
    fresh("bounds");
    uint8_t scope[128], request[128], result_bytes[HG_META_MAX_RESULT];
    memset(scope, 0xa5, sizeof(scope)); memset(request, 0x5a, sizeof(request)); memset(result_bytes, 0x42, sizeof(result_bytes));
    struct hg_meta_identity id = {scope,sizeof(scope),request,sizeof(request)};
    struct hg_meta_txn *tx;
    assert(hg_meta_txn_begin((struct hg_meta_position){1,1}, &id, "operation", 9, &tx) == HG_META_NEW);
    assert(hg_meta_txn_set_result(tx, 0, result_bytes, sizeof(result_bytes)) == 0);
    struct hg_meta_result result = commit(&tx); assert(result.length == sizeof(result_bytes));
    reopen("bounds");
    assert(hg_meta_txn_begin((struct hg_meta_position){1,100}, &id, "operation", 9, &tx) == HG_META_REPLAY);
    result = commit(&tx); assert(result.replayed && result.length == sizeof(result_bytes) && !memcmp(result.data, result_bytes, sizeof(result_bytes)));
    id.scope = "ab"; id.scope_length = 2; id.request = "c"; id.request_length = 1;
    assert(hg_meta_txn_begin((struct hg_meta_position){1,101}, &id, "one", 3, &tx) == HG_META_NEW); assert(commit(&tx).code == 0);
    id.scope = "a"; id.scope_length = 1; id.request = "bc"; id.request_length = 2;
    assert(hg_meta_txn_begin((struct hg_meta_position){1,102}, &id, "two", 3, &tx) == HG_META_NEW); assert(commit(&tx).code == 0);
    tx = begin(103, "bad-key");
    assert(hg_meta_txn_put(tx, "ed:physical", 11, "x", 1) == -EINVAL);
    assert(hg_meta_txn_commit(&tx, &result) == -EINVAL); expect_position(1, 102);
    tx = begin(103, "bad-generation"); put(tx, "short-generation", "x");
    assert(hg_meta_txn_expect_generation(tx, "short-generation", 16, 0, 8, false, 0) == -EBADMSG);
    assert(hg_meta_txn_commit(&tx, &result) == -EBADMSG); expect_record("short-generation", NULL, 0);
    tx = begin(103, "bad-result");
    assert(hg_meta_txn_set_result(tx, 0, result_bytes, sizeof(result_bytes) + 1) == -EINVAL);
    assert(hg_meta_txn_commit(&tx, &result) == -EINVAL);
    tx = begin(103, "explicit-abort"); put(tx, "inode:abort", "discard"); hg_meta_txn_abort(&tx); assert(!tx);
    expect_record("inode:abort", NULL, 0); expect_position(1, 102);
    reopen("bounds"); hg_kv_shutdown();
    puts("PASS maximum result/identity widths, unambiguous binary keys, protected physical keys, argument errors and explicit abort");
}

static void mode_fixture(void)
{
    const char *mode = getenv("HIVEFS_MODE");
    assert(mode && (!strcmp(mode, "development") || !strcmp(mode, "cluster-test") || !strcmp(mode, "production")));
    fresh("mode-store");
    struct hg_meta_txn *tx = begin(7, "same-command");
    put(tx, "inode:mode-independent", "inode-bytes"); put(tx, "dentry:mode-independent", "dentry-bytes");
    uint64_t first;
    assert(hg_meta_txn_reserve_counter(tx, "mode-counter", 12, 12, 100, 2, &first) == 0 && first == 12);
    uint8_t result[8]; encode_u64(result, first); assert(hg_meta_txn_set_result(tx, 0, result, 8) == 0);
    assert(commit(&tx).code == HG_META_OK);
    assert(begin_at(1, 17, "same-command", "same-command", &tx) == HG_META_REPLAY);
    assert(commit(&tx).replayed);
    reopen("mode-store"); expect_position(1, 17);
    rocksdb_readoptions_t *read = rocksdb_readoptions_create();
    rocksdb_iterator_t *it = rocksdb_create_iterator(observation_db, read);
    for (rocksdb_iter_seek_to_first(it); rocksdb_iter_valid(it); rocksdb_iter_next(it)) {
        size_t length;
        const uint8_t *bytes = (const uint8_t *)rocksdb_iter_key(it, &length);
        for (size_t i = 0; i < length; ++i) printf("%02x", bytes[i]);
        putchar(':');
        bytes = (const uint8_t *)rocksdb_iter_value(it, &length);
        for (size_t i = 0; i < length; ++i) printf("%02x", bytes[i]);
        putchar('\n');
    }
    char *error = NULL; rocksdb_iter_get_error(it, &error); assert(!error);
    rocksdb_iter_destroy(it); rocksdb_readoptions_destroy(read); hg_kv_shutdown();
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    assert(argc == 2 || argc == 3 || argc == 5);
    assert(strlen(argv[1]) < sizeof(root)); strcpy(root, argv[1]); self = argv[0];
    if (argc == 3) { assert(!strcmp(argv[2], "--mode-fixture")); mode_fixture(); return 0; }
    if (argc == 5) { assert(!strcmp(argv[2], "--crash")); crash_child(argv[3], atoi(argv[4])); return 1; }
    pairs_and_preconditions(); replay_and_counters(); failures(); concurrency(); crashes();
    ownership_and_legacy(); atomic_observation(); corrupted_recovery(); bounds_and_identities();
    return 0;
}
