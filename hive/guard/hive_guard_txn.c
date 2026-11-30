#include "hive_guard_txn.h"
#include "hive_guard_fs_txn_internal.h"
#include "hive_guard_fs_create.h"
#include "hive_guard_fs_namespace.h"
#include "hive_guard_txn_internal.h"
#include "hive_guard_allocation.h"
#include "hive_guard_kv_internal.h"

#include <errno.h>
#include <openssl/evp.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

enum { MANIFEST = 1, APPLIED = 2, REQUEST = 3, COUNTER = 4, RECEIPT = 5 };
enum { KEY_HEADER = 7, ID_KEY_MAX = 267, RESULT_HEADER = 98, RECORD_MAX = 4461 };
static const uint8_t manifest[] = {'H','G','T','M',0,1,0,0};

struct record {
    struct hg_meta_position position, previous, original;
    uint8_t fingerprint[32], key[ID_KEY_MAX];
    size_t key_length;
    struct hg_meta_result result;
};
struct entry { uint8_t *key, *value; size_t key_length, length; bool deleted; };
struct hg_meta_txn {
    rocksdb_t *db;
    pthread_t owner;
    struct record record;
    struct entry *entries;
    size_t count, capacity, bytes;
    int error;
    bool skip, exact, new_request;
};

static void put_be(uint8_t *out, uint64_t n, unsigned width)
{
    for (unsigned i = 0; i < width; ++i) out[i] = (uint8_t)(n >> (8 * (width - i - 1)));
}
static uint64_t get_be(const uint8_t *in, unsigned width)
{
    uint64_t n = 0;
    for (unsigned i = 0; i < width; ++i) n = (n << 8) | in[i];
    return n;
}
static bool same_position(struct hg_meta_position a, struct hg_meta_position b)
{ return a.term == b.term && a.index == b.index; }
static bool valid_position(struct hg_meta_position p)
{ return p.term && p.index; }
static void key_header(uint8_t *out, unsigned type)
{
    memcpy(out, HG_META_CONTROL_PREFIX, HG_META_CONTROL_PREFIX_SIZE);
    out[5] = 1; out[6] = (uint8_t)type;
}
static void receipt_key(uint8_t key[15], uint64_t index)
{ key_header(key, RECEIPT); put_be(key + 7, index, 8); }

static int digest(const char *domain, const void *bytes, size_t length, uint8_t out[32])
{
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    if (!ctx) return -ENOMEM;
    uint8_t encoded_length[8]; put_be(encoded_length, length, 8);
    unsigned n = 0;
    int ok = EVP_DigestInit_ex(ctx, EVP_sha256(), NULL) == 1 &&
        EVP_DigestUpdate(ctx, domain, strlen(domain)) == 1 &&
        EVP_DigestUpdate(ctx, encoded_length, 8) == 1 &&
        EVP_DigestUpdate(ctx, bytes, length) == 1 && EVP_DigestFinal_ex(ctx, out, &n) == 1;
    EVP_MD_CTX_free(ctx);
    return ok && n == 32 ? 0 : -EIO;
}

/* Return owned malloc memory, including for a present zero-length value.
 * Pinned gets distinguish an empty value from an absent record. */
static int read_value(rocksdb_t *db, const void *key, size_t key_length,
                       size_t limit, uint8_t **out, size_t *length)
{
    *out = NULL; *length = 0;
    rocksdb_readoptions_t *options = rocksdb_readoptions_create();
    if (!options) return -ENOMEM;
    char *error = NULL;
    rocksdb_pinnableslice_t *value = rocksdb_get_pinned(db, options, key, key_length, &error);
    rocksdb_readoptions_destroy(options);
    if (error) { rocksdb_free(error); if (value) rocksdb_pinnableslice_destroy(value); return -EIO; }
    if (!value) return -ENOENT;
    size_t n;
    const char *bytes = rocksdb_pinnableslice_value(value, &n);
    if (n > limit) { rocksdb_pinnableslice_destroy(value); return -E2BIG; }
    uint8_t *copy = malloc(n ? n : 1);
    if (!copy) { rocksdb_pinnableslice_destroy(value); return -ENOMEM; }
    if (n) memcpy(copy, bytes, n);
    rocksdb_pinnableslice_destroy(value);
    *out = copy; *length = n;
    return 0;
}

static bool identity_key_valid(const uint8_t *key, size_t length)
{
    if (length < 13 || length > ID_KEY_MAX || memcmp(key, HG_META_CONTROL_PREFIX, 5) ||
        key[5] != 1 || key[6] != REQUEST) return false;
    size_t scope = (size_t)get_be(key + 7, 2);
    if (!scope || scope > HG_META_MAX_IDENTITY || scope > length - 11) return false;
    size_t id = (size_t)get_be(key + 9 + scope, 2);
    return id && id <= HG_META_MAX_IDENTITY && length == 11 + scope + id;
}

static int decode_record(const uint8_t *bytes, size_t length, struct record *r)
{
    if (length < RESULT_HEADER || length > RECORD_MAX || memcmp(bytes, "HGTR", 4)) return -EBADMSG;
    if (get_be(bytes + 4, 2) != 1) return -EPROTONOSUPPORT;
    if (get_be(bytes + 6, 2)) return -EBADMSG;
    memset(r, 0, sizeof(*r));
    r->position = (struct hg_meta_position){get_be(bytes + 8, 8), get_be(bytes + 16, 8)};
    r->previous = (struct hg_meta_position){get_be(bytes + 24, 8), get_be(bytes + 32, 8)};
    r->original = (struct hg_meta_position){get_be(bytes + 40, 8), get_be(bytes + 48, 8)};
    memcpy(r->fingerprint, bytes + 56, 32);
    r->result.code = (uint32_t)get_be(bytes + 88, 4);
    r->result.length = (size_t)get_be(bytes + 92, 4);
    r->key_length = (size_t)get_be(bytes + 96, 2);
    if (r->result.length > HG_META_MAX_RESULT || r->key_length > ID_KEY_MAX ||
        length != RESULT_HEADER + r->key_length + r->result.length) return -EBADMSG;
    memcpy(r->key, bytes + RESULT_HEADER, r->key_length);
    if (!identity_key_valid(r->key, r->key_length) || !valid_position(r->position) ||
        !valid_position(r->original) || r->original.index > r->position.index ||
        r->original.term > r->position.term || r->previous.index >= r->position.index ||
        r->previous.term > r->position.term || (!r->previous.index != !r->previous.term) ||
        (r->result.code > HG_META_REQUEST_REUSED && r->result.code < HG_META_APPLICATION_CONFLICT)) return -EBADMSG;
    if (r->result.length) memcpy(r->result.data, bytes + RESULT_HEADER + r->key_length, r->result.length);
    r->result.original_position = r->original;
    return 0;
}

static size_t encode_record(const struct record *r, uint8_t bytes[RECORD_MAX])
{
    memcpy(bytes, "HGTR\0\1\0\0", 8);
    put_be(bytes + 8, r->position.term, 8); put_be(bytes + 16, r->position.index, 8);
    put_be(bytes + 24, r->previous.term, 8); put_be(bytes + 32, r->previous.index, 8);
    put_be(bytes + 40, r->original.term, 8); put_be(bytes + 48, r->original.index, 8);
    memcpy(bytes + 56, r->fingerprint, 32); put_be(bytes + 88, r->result.code, 4);
    put_be(bytes + 92, r->result.length, 4); put_be(bytes + 96, r->key_length, 2);
    memcpy(bytes + RESULT_HEADER, r->key, r->key_length);
    if (r->result.length) memcpy(bytes + RESULT_HEADER + r->key_length, r->result.data, r->result.length);
    return RESULT_HEADER + r->key_length + r->result.length;
}

static int load_record(rocksdb_t *db, const void *key, size_t key_length, struct record *out)
{
    uint8_t *bytes; size_t length;
    int rc = read_value(db, key, key_length, RECORD_MAX, &bytes, &length);
    if (!rc) rc = decode_record(bytes, length, out);
    free(bytes);
    return rc;
}

static int load_applied(rocksdb_t *db, struct hg_meta_position *out, uint8_t hash[32])
{
    uint8_t key[7]; key_header(key, APPLIED);
    uint8_t *bytes; size_t length;
    int rc = read_value(db, key, sizeof(key), 56, &bytes, &length);
    if (!rc) {
        if (length != 56 || memcmp(bytes, "HGAP", 4) || get_be(bytes + 6, 2)) rc = -EBADMSG;
        else if (get_be(bytes + 4, 2) != 1) rc = -EPROTONOSUPPORT;
        else {
            out->term = get_be(bytes + 8, 8); out->index = get_be(bytes + 16, 8);
            memcpy(hash, bytes + 24, 32);
            uint8_t zero[32] = {0};
            if ((!out->term != !out->index) || (!out->index && memcmp(hash, zero, 32))) rc = -EBADMSG;
        }
    }
    free(bytes);
    return rc;
}

static int persist(rocksdb_t *db, rocksdb_writebatch_t *batch)
{
    rocksdb_writeoptions_t *options = rocksdb_writeoptions_create();
    if (!options) return -ENOMEM;
    rocksdb_writeoptions_set_sync(options, 1);
    rocksdb_writeoptions_disable_WAL(options, 0);
    char *error = NULL;
    rocksdb_write(db, options, batch, &error);
    rocksdb_writeoptions_destroy(options);
    if (error) {
        rocksdb_free(error);
        hg_kv_metadata_set_state(HG_KV_META_UNCERTAIN);
        return -EIO; /* The write may already have persisted. Never retry blindly. */
    }
    return 0;
}

static int counter_decode(const uint8_t *bytes, size_t length, uint64_t *minimum,
                            uint64_t *maximum, uint64_t *last)
{
    if (length != 32 || memcmp(bytes, "HGCT", 4) || get_be(bytes + 6, 2)) return -EBADMSG;
    if (get_be(bytes + 4, 2) != 1) return -EPROTONOSUPPORT;
    *minimum = get_be(bytes + 8, 8); *maximum = get_be(bytes + 16, 8); *last = get_be(bytes + 24, 8);
    return *minimum && *minimum <= *last && *last <= *maximum ? 0 : -EBADMSG;
}

static int verify_reference(rocksdb_t *db, const struct record *r)
{
    struct record original;
    int rc = load_record(db, r->key, r->key_length, &original);
    if (rc) return rc == -ENOENT ? -EUCLEAN : rc;
    if (!same_position(original.original, original.position) ||
        !same_position(original.original, r->original) || original.result.code == HG_META_REQUEST_REUSED ||
        original.key_length != r->key_length || memcmp(original.key, r->key, r->key_length)) return -EUCLEAN;
    if (r->result.code == HG_META_REQUEST_REUSED)
        return memcmp(r->fingerprint, original.fingerprint, 32) && !r->result.length ? 0 : -EUCLEAN;
    return !memcmp(r->fingerprint, original.fingerprint, 32) && r->result.code == original.result.code &&
        r->result.length == original.result.length &&
        (!r->result.length || !memcmp(r->result.data, original.result.data, r->result.length)) ? 0 : -EUCLEAN;
}

/* Startup validation is deliberately exhaustive. Check the position chain and
 * every request/receipt cross-reference; unknown control versions fail closed. */
static int verify_store(rocksdb_t *db)
{
    uint8_t key[7]; key_header(key, MANIFEST);
    uint8_t *bytes; size_t length;
    int rc = read_value(db, key, sizeof(key), sizeof(manifest), &bytes, &length);
    if (rc) return rc == -ENOENT ? -ENODATA : rc;
    if (length != sizeof(manifest) || memcmp(bytes, manifest, sizeof(manifest))) rc = -EPROTONOSUPPORT;
    free(bytes);
    if (rc) return rc;
    struct hg_meta_position applied, previous = {0};
    uint8_t expected_hash[32], last_hash[32] = {0};
    rc = load_applied(db, &applied, expected_hash);
    if (rc) return rc;
    rocksdb_readoptions_t *read = rocksdb_readoptions_create();
    if (!read) return -ENOMEM;
    rocksdb_iterator_t *it = rocksdb_create_iterator(db, read);
    if (!it) { rocksdb_readoptions_destroy(read); return -ENOMEM; }
    rocksdb_iter_seek(it, HG_META_CONTROL_PREFIX, HG_META_CONTROL_PREFIX_SIZE);
    for (; !rc && rocksdb_iter_valid(it); rocksdb_iter_next(it)) {
        size_t klen, vlen;
        const uint8_t *k = (const uint8_t *)rocksdb_iter_key(it, &klen);
        const uint8_t *v = (const uint8_t *)rocksdb_iter_value(it, &vlen);
        if (klen < 5 || memcmp(k, HG_META_CONTROL_PREFIX, 5)) break;
        if (klen < 7 || k[5] != 1) { rc = -EPROTONOSUPPORT; break; }
        if (k[6] == MANIFEST || k[6] == APPLIED) {
            if (klen != 7) rc = -EBADMSG;
        } else if (k[6] == COUNTER) {
            if(!applied.index)rc=-EBADMSG;
            else rc=hg_meta_counter_record_validate(k,klen,v,vlen,0);
        } else if (k[6] == REQUEST || k[6] == RECEIPT) {
            struct record r;
            rc = decode_record(v, vlen, &r);
            if (rc) break;
            if (k[6] == REQUEST) {
                if (!identity_key_valid(k, klen) || klen != r.key_length || memcmp(k, r.key, klen) ||
                    !same_position(r.position, r.original) || r.result.code == HG_META_REQUEST_REUSED) { rc = -EUCLEAN; break; }
                uint8_t ref[15]; receipt_key(ref, r.position.index);
                uint8_t *original_receipt; size_t receipt_length;
                rc = read_value(db, ref, sizeof(ref), RECORD_MAX, &original_receipt, &receipt_length);
                /* The first result and its receipt were the exact same encoded
                 * value in one batch. Check every field, including predecessor. */
                if (!rc && (receipt_length != vlen || memcmp(original_receipt, v, vlen))) rc = -EUCLEAN;
                free(original_receipt);
            } else {
                if (klen != 15 || get_be(k + 7, 8) != r.position.index || !same_position(previous, r.previous)) {
                    rc = -EUCLEAN; break;
                }
                rc = verify_reference(db, &r);
                if (!rc) rc = digest("HGTX.receipt.v1", v, vlen, last_hash);
                previous = r.position;
            }
        } else rc = -EPROTONOSUPPORT;
    }
    char *error = NULL;
    rocksdb_iter_get_error(it, &error);
    if (error) { rocksdb_free(error); rc = -EIO; }
    rocksdb_iter_destroy(it); rocksdb_readoptions_destroy(read);
    if (!rc && (!same_position(previous, applied) || memcmp(last_hash, expected_hash, 32))) rc = -EUCLEAN;
    return rc;
}

int hg_meta_store_initialize(void)
{
    if (hg_kv_metadata_owned()) return -EDEADLK;
    rocksdb_t *db = hg_kv_metadata_lock();
    int rc = 0;
    if (!db) rc = -ENODEV;
    else if (hg_kv_metadata_state() != HG_KV_META_LEGACY) rc = -EEXIST;
    if (rc) { hg_kv_metadata_unlock(); return rc; }
    rocksdb_readoptions_t *read = rocksdb_readoptions_create();
    if (!read) { hg_kv_metadata_unlock(); return -ENOMEM; }
    rocksdb_iterator_t *it = rocksdb_create_iterator(db, read);
    if (!it) { rocksdb_readoptions_destroy(read); hg_kv_metadata_unlock(); return -ENOMEM; }
    rocksdb_iter_seek_to_first(it);
    if (rocksdb_iter_valid(it)) rc = -ENOTEMPTY;
    char *error = NULL; rocksdb_iter_get_error(it, &error);
    if (error) { rocksdb_free(error); rc = -EIO; }
    rocksdb_iter_destroy(it); rocksdb_readoptions_destroy(read);
    if (!rc) {
        rocksdb_writebatch_t *batch = rocksdb_writebatch_create();
        if (!batch) rc = -ENOMEM;
        else {
            uint8_t key[7], applied[56] = {'H','G','A','P',0,1,0,0};
            key_header(key, MANIFEST);
            rocksdb_writebatch_put(batch, (char *)key, 7, (char *)manifest, sizeof(manifest));
            key_header(key, APPLIED);
            rocksdb_writebatch_put(batch, (char *)key, 7, (char *)applied, sizeof(applied));
            rc = persist(db, batch);
            rocksdb_writebatch_destroy(batch);
            if (!rc) hg_kv_metadata_set_state(HG_KV_META_READY);
        }
    }
    hg_kv_metadata_unlock();
    return rc;
}

int hg_meta_store_open(void)
{
    if (hg_kv_metadata_owned()) return -EDEADLK;
    rocksdb_t *db = hg_kv_metadata_lock();
    int rc = !db ? -ENODEV : hg_kv_metadata_state() == HG_KV_META_UNCERTAIN ? -EUCLEAN : verify_store(db);
    if (!rc) hg_kv_metadata_set_state(HG_KV_META_READY);
    else if (db && hg_kv_metadata_state() != HG_KV_META_LEGACY) hg_kv_metadata_set_state(HG_KV_META_UNCERTAIN);
    hg_kv_metadata_unlock();
    return rc;
}

int hg_meta_store_applied(struct hg_meta_position *out)
{
    if (!out) return -EINVAL;
    if (hg_kv_metadata_owned()) return -EDEADLK;
    rocksdb_t *db = hg_kv_metadata_lock();
    struct hg_meta_position position;
    uint8_t hash[32];
    int rc = !db ? -ENODEV : hg_kv_metadata_state() != HG_KV_META_READY ? -EUCLEAN : load_applied(db, &position, hash);
    if (!rc) *out = position;
    hg_kv_metadata_unlock();
    return rc;
}

static int ready(struct hg_meta_txn *tx)
{ return !tx ? -EINVAL : !pthread_equal(tx->owner, pthread_self()) ? -EPERM : tx->error ? tx->error : tx->skip ? 1 : 0; }
static bool metadata_key(const void *key, size_t length)
{
    if (!key || !length || length > HG_META_MAX_KEY) return false;
    const uint8_t *k = key;
    return k[0] && (length < 2 || (memcmp(k, "ed", 2) && memcmp(k, "ea", 2)));
}
int hg_meta_store_read(const void *key, size_t key_length, uint8_t **out, size_t *length)
{
    if (!out || !length || !metadata_key(key, key_length)) return -EINVAL;
    *out = NULL; *length = 0;
    if (hg_kv_metadata_owned()) return -EDEADLK;
    rocksdb_t *db = hg_kv_metadata_lock();
    int rc = !db ? -ENODEV : hg_kv_metadata_state() != HG_KV_META_READY ? -EUCLEAN : 0;
    if (!rc) rc = read_value(db, key, key_length, HG_META_MAX_VALUE, out, length);
    hg_kv_metadata_unlock();
    return rc;
}

int hg_meta_store_digest(uint8_t out[32], struct hg_meta_position *position)
{
    if (!out || !position) return -EINVAL;
    if (hg_kv_metadata_owned()) return -EDEADLK;
    rocksdb_t *db=hg_kv_metadata_lock();
    int rc=!db ? -ENODEV : hg_kv_metadata_state()!=HG_KV_META_READY ? -EUCLEAN : 0;
    rocksdb_readoptions_t *ro=NULL;rocksdb_iterator_t *it=NULL;
    EVP_MD_CTX *ctx=NULL;uint8_t hash[32];unsigned size=0;
    if(!rc) rc=load_applied(db,position,hash);
    if(!rc) {
        ro=rocksdb_readoptions_create();ctx=EVP_MD_CTX_new();
        if(!ro || !ctx) rc=-ENOMEM;
    }
    if(!rc) {
        it=rocksdb_create_iterator(db,ro);
        if(!it || !EVP_DigestInit_ex(ctx,EVP_sha256(),NULL) ||
            !EVP_DigestUpdate(ctx,"HiveFS.metadata.inspect.v1",sizeof("HiveFS.metadata.inspect.v1")-1)) rc=-EIO;
    }
    if(!rc) for(rocksdb_iter_seek_to_first(it);rocksdb_iter_valid(it);rocksdb_iter_next(it)) {
        size_t klen,vlen;const char *key=rocksdb_iter_key(it,&klen);
        if(klen>=2 && (!memcmp(key,"ed",2) || !memcmp(key,"ea",2))) continue;
        const char *value=rocksdb_iter_value(it,&vlen);uint8_t lengths[16];
        put_be(lengths,klen,8);put_be(lengths+8,vlen,8);
        if(!EVP_DigestUpdate(ctx,lengths,16) || !EVP_DigestUpdate(ctx,key,klen) ||
            !EVP_DigestUpdate(ctx,value,vlen)) {rc=-EIO;break;}
    }
    char *error=NULL;
    if(it) rocksdb_iter_get_error(it,&error);
    if(error) {rocksdb_free(error);rc=-EIO;}
    if(!rc && (!EVP_DigestFinal_ex(ctx,out,&size) || size!=32)) rc=-EIO;
    if(it) rocksdb_iter_destroy(it);
    if(ro) rocksdb_readoptions_destroy(ro);
    EVP_MD_CTX_free(ctx);hg_kv_metadata_unlock();return rc;
}

static int failure(struct hg_meta_txn *tx, int error)
{
    if (tx && !pthread_equal(tx->owner, pthread_self())) return -EPERM;
    if (tx && !tx->error) tx->error = error;
    return error;
}
static int conflict(struct hg_meta_txn *tx, uint32_t code)
{ tx->record.result.code = code; tx->record.result.length = 0; tx->skip = true; return 1; }

int hg_meta_txn_begin(struct hg_meta_position position, const struct hg_meta_identity *id,
                       const void *operation, size_t length, struct hg_meta_txn **out)
{
    if (!out) return -EINVAL;
    *out = NULL;
    if (hg_kv_metadata_owned()) return -EDEADLK;
    if (!valid_position(position) || !id || !id->scope || !id->request || !id->scope_length ||
        !id->request_length || id->scope_length > HG_META_MAX_IDENTITY || id->request_length > HG_META_MAX_IDENTITY ||
        !operation || !length || length > HG_META_MAX_VALUE) return -EINVAL;
    struct hg_meta_txn *tx = calloc(1, sizeof(*tx));
    if (!tx) return -ENOMEM;
    tx->owner = pthread_self();
    struct record *r = &tx->record;
    r->position = r->original = position;
    key_header(r->key, REQUEST);
    put_be(r->key + 7, id->scope_length, 2); memcpy(r->key + 9, id->scope, id->scope_length);
    put_be(r->key + 9 + id->scope_length, id->request_length, 2);
    memcpy(r->key + 11 + id->scope_length, id->request, id->request_length);
    r->key_length = 11 + id->scope_length + id->request_length;
    int rc = digest("HGTX.operation.v1", operation, length, r->fingerprint);
    if (rc) { free(tx); return rc; }
    tx->db = hg_kv_metadata_lock();
    struct hg_meta_position applied;
    uint8_t hash[32];
    if (!tx->db) rc = -ENODEV;
    else if (hg_kv_metadata_state() != HG_KV_META_READY) rc = -EUCLEAN;
    else rc = load_applied(tx->db, &applied, hash);
    if (!rc && position.index <= applied.index) {
        uint8_t key[15]; receipt_key(key, position.index);
        struct record old;
        rc = load_record(tx->db, key, sizeof(key), &old);
        if (rc == -ENOENT) rc = -ESTALE;
        if (!rc && (!same_position(old.position, position) || old.key_length != r->key_length ||
            memcmp(old.key, r->key, r->key_length) || memcmp(old.fingerprint, r->fingerprint, 32))) rc = -EUCLEAN;
        if (!rc) { tx->record = old; tx->skip = tx->exact = true; }
    } else if (!rc) {
        if (position.term < applied.term) rc = -EUCLEAN;
        else {
            r->previous = applied;
            struct record old;
            rc = load_record(tx->db, r->key, r->key_length, &old);
            if (rc == -ENOENT) { tx->new_request = true; rc = 0; }
            else if (!rc) {
                r->original = old.original;
                tx->skip = true;
                if (memcmp(old.fingerprint, r->fingerprint, 32)) r->result.code = HG_META_REQUEST_REUSED;
                else r->result = old.result;
            }
        }
    }
    if (rc) { free(tx); hg_kv_metadata_unlock(); return rc; }
    *out = tx;
    return tx->skip ? r->result.code == HG_META_REQUEST_REUSED ? HG_META_CONFLICT : HG_META_REPLAY : HG_META_NEW;
}

static int get(struct hg_meta_txn *tx, const void *key, size_t klen, uint8_t **out, size_t *length)
{
    *out = NULL; *length = 0;
    for (size_t i = 0; i < tx->count; ++i) {
        struct entry *e = &tx->entries[i];
        if (e->key_length != klen || memcmp(key, e->key, klen)) continue;
        if (e->deleted) return -ENOENT;
        uint8_t *copy = malloc(e->length ? e->length : 1);
        if (!copy) return failure(tx, -ENOMEM);
        if (e->length) memcpy(copy, e->value, e->length);
        *out = copy; *length = e->length;
        return 0;
    }
    int rc = read_value(tx->db, key, klen, HG_META_MAX_VALUE, out, length);
    return rc && rc != -ENOENT ? failure(tx, rc) : rc;
}

int hg_meta_txn_get(struct hg_meta_txn *tx, const void *key, size_t klen, uint8_t **out, size_t *length)
{
    if (!out || !length) return failure(tx, -EINVAL);
    *out = NULL; *length = 0;
    int rc = ready(tx);
    if (rc) return rc;
    if (!metadata_key(key, klen)) return failure(tx, -EINVAL);
    return get(tx, key, klen, out, length);
}

static int stage(struct hg_meta_txn *tx, const void *key, size_t klen,
                   const void *value, size_t length, bool deleted)
{
    if (length > HG_META_MAX_VALUE || (length && !value)) return failure(tx, -EINVAL);
    size_t slot = tx->count;
    for (size_t i = 0; i < tx->count; ++i)
        if (klen == tx->entries[i].key_length && !memcmp(key, tx->entries[i].key, klen)) { slot = i; break; }
    size_t old = slot < tx->count ? tx->entries[slot].key_length + tx->entries[slot].length : 0;
    if (klen + length > HG_META_MAX_BATCH_BYTES - (tx->bytes - old)) return failure(tx, -E2BIG);
    if (slot == tx->count && tx->count == HG_META_MAX_WRITES) return failure(tx, -E2BIG);
    uint8_t *k = malloc(klen), *v = malloc(length ? length : 1);
    if (!k || !v) { free(k); free(v); return failure(tx, -ENOMEM); }
    memcpy(k, key, klen); if (length) memcpy(v, value, length);
    if (slot == tx->count && tx->count == tx->capacity) {
        size_t cap = tx->capacity ? tx->capacity * 2 : 8;
        struct entry *entries = realloc(tx->entries, cap * sizeof(*entries));
        if (!entries) { free(k); free(v); return failure(tx, -ENOMEM); }
        tx->entries = entries; tx->capacity = cap;
    }
    if (slot < tx->count) { free(tx->entries[slot].key); free(tx->entries[slot].value); }
    else ++tx->count;
    tx->entries[slot] = (struct entry){k, v, klen, length, deleted};
    tx->bytes = tx->bytes - old + klen + length;
    return 0;
}

int hg_meta_txn_fs_get(struct hg_meta_txn *tx,const struct hg_fs_key *key,struct hg_fs_record *out)
{
    int rc=ready(tx);if(rc)return rc;
    if(!out || !key)return failure(tx,-EINVAL);
    uint8_t k[HG_FS_MAX_KEY],*value=NULL;size_t kn,n;
    rc=hg_fs_key_encode(key,k,sizeof(k),&kn);if(rc)return failure(tx,rc);
    rc=get(tx,k,kn,&value,&n);
    if(!rc)rc=hg_fs_record_decode(k,kn,value,n,out);
    free(value);return rc && rc!=-ENOENT?failure(tx,rc):rc;
}
static int fs_absent(struct hg_meta_txn *tx,const struct hg_fs_record *record)
{
    uint8_t key[HG_FS_MAX_KEY],value[HG_FS_MAX_VALUE],*prior=NULL;size_t kn,vn,n;
    int rc=hg_fs_record_encode(record,key,sizeof(key),&kn,value,sizeof(value),&vn);if(rc)return failure(tx,rc);
    rc=get(tx,key,kn,&prior,&n);free(prior);
    if(!rc)return conflict(tx,HG_META_EXPECT_ABSENT);
    return rc==-ENOENT?stage(tx,key,kn,value,vn,false):rc;
}
int hg_meta_txn_fs_create(struct hg_meta_txn *tx,const struct hg_fs_record *record)
{
    int rc=ready(tx);if(rc)return rc;
    if(!record || (record->kind!=HG_FS_VOLUME && record->kind!=HG_FS_ANCHOR &&
       (record->kind!=HG_FS_INODE || record->u.inode.oid.inode_id!=HG_FS_ROOT_INODE)))return failure(tx,-EOPNOTSUPP);
    if((record->kind==HG_FS_VOLUME && record->u.volume.generation!=1) ||
       (record->kind==HG_FS_ANCHOR && record->u.anchor.generation!=1))return failure(tx,-EINVAL);
    int validation=hg_fs_record_validate(record);if(validation)return failure(tx,validation);
    if(record->kind==HG_FS_INODE && (record->u.inode.type!=HG_FS_DIRECTORY ||
        record->u.inode.generation!=1 || record->u.inode.subdirectories))return failure(tx,-EINVAL);
    return fs_absent(tx,record);
}

static bool fs_time_equal(struct hg_fs_time a,struct hg_fs_time b)
{return a.seconds==b.seconds && a.nanoseconds==b.nanoseconds;}
int hg_meta_txn_fs_create_child(struct hg_meta_txn *tx,const struct hg_fs_inode *parent,
    const struct hg_fs_inode *child,const struct hg_fs_name *name,struct hg_fs_time created)
{
    int rc=ready(tx);if(rc)return rc;
    if(!parent || !child || !name || parent->type!=HG_FS_DIRECTORY || parent->lifecycle!=HG_FS_ACTIVE || child->lifecycle!=HG_FS_ACTIVE ||
       child->oid.origin_volume_id!=parent->oid.origin_volume_id || child->oid.inode_id<=HG_FS_ROOT_INODE ||
       child->generation!=1 || child->ordinary_links!=1 || child->subdirectories ||
       !fs_time_equal(child->atime,created) || !fs_time_equal(child->mtime,created) || !fs_time_equal(child->ctime,created) ||
       (child->type==HG_FS_DIRECTORY && !hg_fs_oid_equal(child->parent,parent->oid)))return failure(tx,-EINVAL);
    if(parent->generation==UINT64_MAX || (child->type==HG_FS_DIRECTORY && parent->subdirectories==UINT64_MAX)) {
        rc=hg_meta_txn_set_result(tx,parent->generation==UINT64_MAX?HG_FS_GENERATION_EXHAUSTED:HG_FS_SUBDIRECTORIES_EXHAUSTED,NULL,0);return rc?rc:1;
    }
    struct hg_fs_record previous={.kind=HG_FS_INODE,.u.inode=*parent};
    uint8_t pk[HG_FS_MAX_KEY],pv[HG_FS_MAX_VALUE],*actual=NULL;size_t kn,vn,n;
    rc=hg_fs_record_encode(&previous,pk,sizeof(pk),&kn,pv,sizeof(pv),&vn);if(rc)return failure(tx,rc);
    rc=get(tx,pk,kn,&actual,&n);
    if(rc && rc!=-ENOENT)return rc;
    bool matches=!rc && n==vn && !memcmp(actual,pv,vn);free(actual);
    if(!matches)return conflict(tx,HG_META_EXPECT_VALUE);
    struct hg_fs_record records[]={
        {.kind=HG_FS_INODE,.u.inode=*child},
        {.kind=HG_FS_DENTRY,.u.entry={.parent=parent->oid,.child=child->oid,.child_type=child->type,.generation=1,.name=*name}},
        {.kind=HG_FS_ALIAS,.u.entry={.parent=parent->oid,.child=child->oid,.child_type=child->type,.generation=1,.name=*name}}};
    /* Validate all shapes before staging; later conflicts discard the whole batch. */
    for(unsigned i=0;i<3;++i){rc=hg_fs_record_validate(&records[i]);if(rc)return failure(tx,rc);}
    for(unsigned i=0;i<3;++i){rc=fs_absent(tx,&records[i]);if(rc)return rc;}
    struct hg_fs_record updated=previous;updated.u.inode.generation++;
    updated.u.inode.mtime=created;updated.u.inode.ctime=created;
    if(child->type==HG_FS_DIRECTORY)updated.u.inode.subdirectories++;
    rc=hg_fs_record_encode(&updated,pk,sizeof(pk),&kn,pv,sizeof(pv),&vn);if(rc)return failure(tx,rc);
    return stage(tx,pk,kn,pv,vn,false);
}

int hg_meta_txn_put(struct hg_meta_txn *tx, const void *key, size_t klen, const void *value, size_t length)
{
    int rc = ready(tx); if (rc) return rc;
    if (!metadata_key(key, klen)) return failure(tx, -EINVAL);
    return stage(tx, key, klen, value, length, false);
}
int hg_meta_txn_delete(struct hg_meta_txn *tx, const void *key, size_t klen)
{
    int rc = ready(tx); if (rc) return rc;
    if (!metadata_key(key, klen)) return failure(tx, -EINVAL);
    return stage(tx, key, klen, NULL, 0, true);
}

int hg_meta_txn_expect(struct hg_meta_txn *tx, const void *key, size_t klen,
                        enum hg_meta_expectation expectation, const void *expected, size_t length)
{
    int rc = ready(tx); if (rc) return rc;
    if (expectation > HG_META_VALUE_EQUALS || expectation < HG_META_EXISTS || (length && !expected)) return failure(tx, -EINVAL);
    uint8_t *value; size_t n;
    rc = hg_meta_txn_get(tx, key, klen, &value, &n);
    if (rc && rc != -ENOENT) return rc;
    bool exists = rc == 0;
    bool matches = exists && n == length && (!length || !memcmp(expected, value, length));
    free(value);
    if (expectation == HG_META_EXISTS && !exists) return conflict(tx, HG_META_EXPECT_EXISTS);
    if (expectation == HG_META_ABSENT && exists) return conflict(tx, HG_META_EXPECT_ABSENT);
    if (expectation == HG_META_VALUE_EQUALS && !matches) return conflict(tx, HG_META_EXPECT_VALUE);
    return 0;
}

int hg_meta_txn_expect_generation(struct hg_meta_txn *tx, const void *key, size_t klen,
                                   size_t offset, unsigned width, bool little, uint64_t expected)
{
    int rc = ready(tx); if (rc) return rc;
    if ((width != 4 && width != 8) || (width == 4 && expected > UINT32_MAX)) return failure(tx, -EINVAL);
    uint8_t *value; size_t length;
    rc = hg_meta_txn_get(tx, key, klen, &value, &length);
    if (rc == -ENOENT) return conflict(tx, HG_META_EXPECT_EXISTS);
    if (rc) return rc;
    if (offset > length || width > length - offset) { free(value); return failure(tx, -EBADMSG); }
    uint64_t n = 0;
    for (unsigned i = 0; i < width; ++i) n = (n << 8) | value[offset + (little ? width - 1 - i : i)];
    free(value);
    return n == expected ? 0 : conflict(tx, HG_META_EXPECT_VALUE);
}

int hg_meta_txn_reserve_counter(struct hg_meta_txn *tx, const void *name, size_t length,
                                 uint64_t minimum, uint64_t maximum, uint64_t count, uint64_t *first)
{
    int rc = ready(tx); if (rc) return rc;
    if (!name || !length || length > HG_META_MAX_IDENTITY || !minimum || minimum > maximum || !count || !first)
        return failure(tx, -EINVAL);
    rc=hg_allocation_name_validate(name,length,minimum,maximum,0);
    if(rc)return failure(tx,rc);
    uint8_t key[9 + HG_META_MAX_IDENTITY]; key_header(key, COUNTER);
    put_be(key + 7, length, 2); memcpy(key + 9, name, length);
    uint8_t *value; size_t n;
    rc = get(tx, key, 9 + length, &value, &n);
    uint64_t low = minimum, high = maximum, last = minimum - 1;
    if (!rc) rc = counter_decode(value, n, &low, &high, &last);
    else if (rc == -ENOENT) rc = 0;
    free(value);
    if (rc) return failure(tx, rc);
    if (low != minimum || high != maximum) return conflict(tx, HG_META_COUNTER_POLICY);
    if (count > maximum - last) return conflict(tx, HG_META_COUNTER_EXHAUSTED);
    uint8_t encoded[32]; memcpy(encoded, "HGCT\0\1\0\0", 8);
    put_be(encoded + 8, minimum, 8); put_be(encoded + 16, maximum, 8); put_be(encoded + 24, last + count, 8);
    rc = stage(tx, key, 9 + length, encoded, sizeof(encoded), false);
    if (!rc) *first = last + 1;
    return rc;
}

int hg_meta_txn_set_result(struct hg_meta_txn *tx, uint32_t code, const void *result, size_t length)
{
    int rc = ready(tx); if (rc) return rc;
    if (length > HG_META_MAX_RESULT || (length && !result) || (code && code < HG_META_APPLICATION_CONFLICT)) return failure(tx, -EINVAL);
    tx->record.result.code = code; tx->record.result.length = length;
    if (length) memcpy(tx->record.result.data, result, length);
    if (code) tx->skip = true;
    return 0;
}

void hg_meta_txn_abort(struct hg_meta_txn **ptr)
{
    if (!ptr || !*ptr) return;
    if (!pthread_equal((*ptr)->owner, pthread_self())) return;
    struct hg_meta_txn *tx = *ptr; *ptr = NULL;
    for (size_t i = 0; i < tx->count; ++i) { free(tx->entries[i].key); free(tx->entries[i].value); }
    free(tx->entries); free(tx);
    hg_kv_metadata_unlock();
}

int hg_meta_txn_commit(struct hg_meta_txn **ptr, struct hg_meta_result *out)
{
    if (!ptr || !*ptr) return -EINVAL;
    if (!pthread_equal((*ptr)->owner, pthread_self())) return -EPERM;
    struct hg_meta_txn *tx = *ptr;
    int rc = !out ? -EINVAL : tx->error;
    if (!rc && !tx->exact) {
        rocksdb_writebatch_t *batch = rocksdb_writebatch_create();
        if (!batch) rc = -ENOMEM;
        else {
            if (!tx->record.result.code) {
                for (size_t i = 0; i < tx->count; ++i) {
                    const struct entry *e = &tx->entries[i];
                    if (e->deleted) rocksdb_writebatch_delete(batch, (char *)e->key, e->key_length);
                    else rocksdb_writebatch_put(batch, (char *)e->key, e->key_length, (char *)e->value, e->length);
                }
            }
            uint8_t record[RECORD_MAX], key[15], applied[56];
            size_t length = encode_record(&tx->record, record);
            if (tx->new_request) rocksdb_writebatch_put(batch, (char *)tx->record.key, tx->record.key_length, (char *)record, length);
            receipt_key(key, tx->record.position.index);
            rocksdb_writebatch_put(batch, (char *)key, 15, (char *)record, length);
            memcpy(applied, "HGAP\0\1\0\0", 8);
            put_be(applied + 8, tx->record.position.term, 8); put_be(applied + 16, tx->record.position.index, 8);
            rc = digest("HGTX.receipt.v1", record, length, applied + 24);
            if (!rc) {
                key_header(key, APPLIED);
                rocksdb_writebatch_put(batch, (char *)key, 7, (char *)applied, sizeof(applied));
                rc = persist(tx->db, batch);
            }
            rocksdb_writebatch_destroy(batch);
        }
    }
    if (!rc) {
        tx->record.result.original_position = tx->record.original;
        tx->record.result.replayed = !tx->new_request;
        *out = tx->record.result;
    }
    hg_meta_txn_abort(ptr);
    return rc;
}

/* Snapshot validation reuses the transaction record decoders, not native layouts.
 * Binary lookup keeps full receipt/request validation bounded by O(n log n). */
static const struct hg_snapshot_record *snapshot_find(const struct hg_snapshot_record *r,size_t count,const void *key,size_t length)
{
    size_t lo=0,hi=count;
    while(lo<hi) {
        size_t m=lo+(hi-lo)/2,n=r[m].key_length<length?r[m].key_length:length;
        int c=memcmp(r[m].key,key,n);
        if(!c)c=(r[m].key_length>length)-(r[m].key_length<length);
        if(c<0)lo=m+1;else hi=m;
    }
    return lo<count && r[lo].key_length==length && !memcmp(r[lo].key,key,length)?&r[lo]:NULL;
}
int hg_meta_snapshot_controls(const struct hg_snapshot_record *rows,size_t count,struct hg_meta_position position)
{
    uint8_t key[15];key_header(key,MANIFEST);
    const struct hg_snapshot_record *m=snapshot_find(rows,count,key,7);
    if(!m || m->length!=sizeof(manifest) || memcmp(m->value,manifest,sizeof(manifest)))return -EBADMSG;
    key_header(key,APPLIED);m=snapshot_find(rows,count,key,7);
    if(!m || m->length!=56 || memcmp(m->value,"HGAP\0\1\0\0",8) ||
       get_be(m->value+8,8)!=position.term || get_be(m->value+16,8)!=position.index)return -EBADMSG;
    uint8_t expected[32],last[32]={0};memcpy(expected,m->value+24,32);
    struct hg_meta_position previous={0};
    if(!position.term!=!position.index)return -EBADMSG;
    for(size_t i=0;i<count;++i) {
        const struct hg_snapshot_record *s=&rows[i];const uint8_t *k=s->key;
        if(s->key_length<5 || memcmp(k,HG_META_CONTROL_PREFIX,5))continue;
        if(s->key_length<7 || k[5]!=1)return -EPROTONOSUPPORT;
        unsigned kind=k[6];
        if(kind==MANIFEST || kind==APPLIED) {if(s->key_length!=7)return -EBADMSG;continue;}
        if(kind==COUNTER) {
            if(!position.index)return -EBADMSG;
            int rc=hg_meta_counter_record_validate(k,s->key_length,s->value,s->length,0);if(rc)return rc;
            continue;
        }
        if(kind!=REQUEST && kind!=RECEIPT)return -EPROTONOSUPPORT;
        struct record r;int rc=decode_record(s->value,s->length,&r);if(rc)return rc;
        if(r.position.index>position.index || r.position.term>position.term)return -EUCLEAN;
        if(kind==REQUEST) {
            if(!identity_key_valid(k,s->key_length) || s->key_length!=r.key_length || memcmp(k,r.key,r.key_length) ||
               !same_position(r.position,r.original) || r.result.code==HG_META_REQUEST_REUSED)return -EUCLEAN;
            receipt_key(key,r.position.index);m=snapshot_find(rows,count,key,15);
            if(!m || m->length!=s->length || memcmp(m->value,s->value,s->length))return -EUCLEAN;
        } else {
            if(s->key_length!=15 || get_be(k+7,8)!=r.position.index || !same_position(previous,r.previous))return -EUCLEAN;
            m=snapshot_find(rows,count,r.key,r.key_length);struct record original;
            if(!m || decode_record(m->value,m->length,&original) || !same_position(original.position,r.original))return -EUCLEAN;
            if(r.result.code==HG_META_REQUEST_REUSED) {
                if(!memcmp(r.fingerprint,original.fingerprint,32) || r.result.length)return -EUCLEAN;
            } else if(memcmp(r.fingerprint,original.fingerprint,32) || r.result.code!=original.result.code ||
                      r.result.length!=original.result.length || memcmp(r.result.data,original.result.data,r.result.length))return -EUCLEAN;
            rc=digest("HGTX.receipt.v1",s->value,s->length,last);if(rc)return rc;
            previous=r.position;
        }
    }
    return same_position(previous,position) && !memcmp(last,expected,32)?0:-EUCLEAN;
}

int hg_meta_counter_record_validate(const void *key,size_t length,const void *value,size_t size,uint64_t cluster)
{
    const uint8_t *k=key;
    if(!key || !value || length<10 || length>9+HG_META_MAX_IDENTITY || memcmp(k,"\0HGTX\1\4",7) || get_be(k+7,2)!=length-9)return -EBADMSG;
    uint64_t minimum,maximum,last;int rc=counter_decode(value,size,&minimum,&maximum,&last);
    return rc?rc:hg_allocation_name_validate(k+9,length-9,minimum,maximum,cluster);
}
int hg_meta_store_validate_counters(uint64_t cluster)
{
    if(!cluster)return -EINVAL;
    if(hg_kv_metadata_owned())return -EDEADLK;
    rocksdb_t *db=hg_kv_metadata_lock();
    int rc=!db?-ENODEV:hg_kv_metadata_state()!=HG_KV_META_READY?-EUCLEAN:0;
    rocksdb_readoptions_t *ro=rocksdb_readoptions_create();
    if(!ro){hg_kv_metadata_unlock();return -ENOMEM;}
    rocksdb_iterator_t *it=rc?NULL:rocksdb_create_iterator(db,ro);
    if(!rc && !it)rc=-ENOMEM;
    const char prefix[]="\0HGTX\1\4";
    if(!rc)for(rocksdb_iter_seek(it,prefix,7);!rc && rocksdb_iter_valid(it);rocksdb_iter_next(it)) {
        size_t n,m;const char *k=rocksdb_iter_key(it,&n),*v=rocksdb_iter_value(it,&m);
        if(n<7 || memcmp(k,prefix,7))break;
        rc=hg_meta_counter_record_validate(k,n,v,m,cluster);
    }
    char *error=NULL;if(it)rocksdb_iter_get_error(it,&error);
    if(error){rocksdb_free(error);rc=-EIO;}
    if(it)rocksdb_iter_destroy(it);
    rocksdb_readoptions_destroy(ro);hg_kv_metadata_unlock();return rc;
}

int hg_meta_txn_fs_setattr(struct hg_meta_txn *tx,const struct hg_fs_inode *before,
    const struct RaftFsAttrTxn *t,bool *changed,uint64_t *generation)
{
    int rc=ready(tx);if(rc)return rc;
    if(!before || !t || !changed || !generation || !hg_fs_attr_command_valid(t,t->cluster_id) || !hg_fs_oid_equal(before->oid,t->oid))return failure(tx,-EINVAL);
    if(before->lifecycle!=HG_FS_ACTIVE){rc=hg_meta_txn_set_result(tx,HG_FS_NS_RETAINED,NULL,0);return rc?rc:1;}
    struct hg_fs_record expected={.kind=HG_FS_INODE,.u.inode=*before},after=expected;
    uint8_t k[HG_FS_MAX_KEY],v[HG_FS_MAX_VALUE],*actual=NULL;size_t kn,vn,n;
    rc=hg_fs_record_encode(&expected,k,sizeof(k),&kn,v,sizeof(v),&vn);if(rc)return failure(tx,rc);
    rc=get(tx,k,kn,&actual,&n);if(rc && rc!=-ENOENT)return rc;
    bool matches=!rc && n==vn && !memcmp(actual,v,vn);free(actual);
    if(!matches)return conflict(tx,HG_META_EXPECT_VALUE);
    if(t->has_expected_generation && t->expected_generation!=before->generation){rc=hg_meta_txn_set_result(tx,HG_FS_TARGET_STALE,NULL,0);return rc?rc:1;}
    if(before->type==HG_FS_SYMLINK && (t->mask & HG_FS_ATTR_MODE) && t->mode!=0777){rc=hg_meta_txn_set_result(tx,HG_FS_ATTRIBUTE_MODE,NULL,0);return rc?rc:1;}
    struct hg_fs_inode *a=&after.u.inode;
    if(t->mask & HG_FS_ATTR_MODE)a->mode=t->mode;
    if(t->mask & HG_FS_ATTR_UID)a->uid=t->uid;
    if(t->mask & HG_FS_ATTR_GID)a->gid=t->gid;
    if(t->mask & HG_FS_ATTR_ATIME)a->atime=t->atime;
    if(t->mask & HG_FS_ATTR_MTIME)a->mtime=t->mtime;
    /* Conservative stored-bit policy, no principal/inheritance emulation. */
    if(a->uid!=before->uid || a->gid!=before->gid)a->mode &= ~06000u;
    bool differs=a->mode!=before->mode || a->uid!=before->uid || a->gid!=before->gid ||
        !fs_time_equal(a->atime,before->atime) || !fs_time_equal(a->mtime,before->mtime);
    *generation=before->generation;*changed=differs;
    if(!differs)return 0;
    if(before->generation==UINT64_MAX){rc=hg_meta_txn_set_result(tx,HG_FS_GENERATION_EXHAUSTED,NULL,0);return rc?rc:1;}
    a->generation++;a->ctime=t->changed;
    rc=hg_fs_record_encode(&after,k,sizeof(k),&kn,v,sizeof(v),&vn);if(rc)return failure(tx,rc);
    rc=stage(tx,k,kn,v,vn,false);if(!rc)*generation=a->generation;return rc;
}

int hg_meta_txn_fs_namespace(struct hg_meta_txn *tx,const struct RaftCmd *cmd,struct hg_fs_namespace_result *result)
{
    int rc=ready(tx);if(rc)return rc;if(!cmd || !result)return failure(tx,-EINVAL);
    struct hg_fs_namespace_plan *plan=calloc(1,sizeof(*plan));if(!plan)return failure(tx,-ENOMEM);
    rc=hg_fs_namespace_prepare(tx,cmd,plan);
    if(!rc && plan->count>HG_FS_NS_ROWS)rc=-E2BIG;
    /* Validate every exact prior record/absence before staging any edit. */
    for(size_t i=0;!rc && i<plan->count;++i) {
        const struct hg_fs_namespace_row *r=&plan->rows[i];const struct hg_fs_record *expected=r->has_before?&r->before:&r->after;
        uint8_t k[HG_FS_MAX_KEY],v[HG_FS_MAX_VALUE],*actual=NULL;size_t kn,vn,n;
        rc=hg_fs_record_encode(expected,k,sizeof(k),&kn,v,sizeof(v),&vn);if(rc)break;
        rc=get(tx,k,kn,&actual,&n);
        if(r->has_before) {
            bool match=!rc && n==vn && !memcmp(actual,v,vn);if(rc==-ENOENT)rc=0;
            if(!rc && !match)rc=conflict(tx,HG_META_EXPECT_VALUE);
        } else {if(!rc)rc=conflict(tx,HG_META_EXPECT_ABSENT);else if(rc==-ENOENT)rc=0;}
        free(actual);
    }
    for(size_t i=0;!rc && i<plan->count;++i) {
        const struct hg_fs_namespace_row *r=&plan->rows[i];const struct hg_fs_record *record=r->has_after?&r->after:&r->before;
        uint8_t k[HG_FS_MAX_KEY],v[HG_FS_MAX_VALUE];size_t kn,vn;
        rc=hg_fs_record_encode(record,k,sizeof(k),&kn,v,sizeof(v),&vn);
        if(!rc)rc=stage(tx,k,kn,r->has_after?v:NULL,r->has_after?vn:0,!r->has_after);
        if(!rc){hg_fs_namespace_progress((unsigned)i+1);rc=ready(tx);}
    }
    if(!rc)*result=plan->result;
    free(plan);return rc<0?failure(tx,rc):rc;
}

int hg_meta_txn_fs_first_child(struct hg_meta_txn *tx,struct hg_fs_oid parent,struct hg_fs_record *out)
{
    int rc=ready(tx);if(rc)return rc;
    if(!out || tx->count)return failure(tx,-EINVAL);
    uint8_t prefix[HG_FS_PARENT_PREFIX];size_t pn;
    rc=hg_fs_prefix_encode(HG_FS_DENTRY,parent,prefix,sizeof(prefix),&pn);if(rc)return failure(tx,rc);
    rocksdb_readoptions_t *ro=rocksdb_readoptions_create();if(!ro)return failure(tx,-ENOMEM);
    rocksdb_iterator_t *it=rocksdb_create_iterator(tx->db,ro);
    if(!it){rocksdb_readoptions_destroy(ro);return failure(tx,-ENOMEM);}
    rocksdb_iter_seek(it,(const char *)prefix,pn);rc=-ENOENT;
    if(rocksdb_iter_valid(it)) {
        size_t kn,vn;const char *k=rocksdb_iter_key(it,&kn),*v=rocksdb_iter_value(it,&vn);
        if(kn>=pn && !memcmp(k,prefix,pn))rc=hg_fs_record_decode(k,kn,v,vn,out);
    }
    char *error=NULL;rocksdb_iter_get_error(it,&error);if(error){rocksdb_free(error);rc=-EIO;}
    rocksdb_iter_destroy(it);rocksdb_readoptions_destroy(ro);return rc && rc!=-ENOENT?failure(tx,rc):rc;
}
