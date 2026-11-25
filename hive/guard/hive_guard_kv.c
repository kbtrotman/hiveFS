/**
 * HiveFS
 *
 * Hive Mind Filesystem
 * By K. B. Trotman
 * License: GNU GPL as of 2023
 *
 */



/*
 * hive_guard_kv.c
 *
 * Simple KV store interface using high-speed SSD-optimized RocksDB key/value store
 */

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <endian.h>
#include <rocksdb/c.h>
#include <errno.h>
#include <pthread.h>

#include "hive_guard_kv.h"
#include "hive_guard_kv_internal.h"
#include "hive_guard_erasure_code.h"
#include "hive_guard_stats.h"

static rocksdb_t *g_db = NULL;
static pthread_mutex_t metadata_mutex = PTHREAD_MUTEX_INITIALIZER;
static enum hg_kv_metadata_state metadata_state = HG_KV_META_LEGACY;
static _Thread_local bool metadata_owned;

rocksdb_t *hg_kv_metadata_lock(void)
{
    pthread_mutex_lock(&metadata_mutex);
    metadata_owned = true;
    return g_db;
}

void hg_kv_metadata_unlock(void) { metadata_owned = false; pthread_mutex_unlock(&metadata_mutex); }
bool hg_kv_metadata_owned(void) { return metadata_owned; }
enum hg_kv_metadata_state hg_kv_metadata_state(void) { return metadata_state; }
void hg_kv_metadata_set_state(enum hg_kv_metadata_state state) { metadata_state = state; }

/* Existing writers retain their old record encodings. Once the transactional
 * engine owns the store they fail closed; routing them through FSM transactions
 * remains Commit 6. Local ed/ea writes use disjoint keys and remain unchanged. */
static int hg_kv_legacy_commit(rocksdb_writeoptions_t *options, rocksdb_writebatch_t *batch)
{
    if (hg_kv_metadata_owned()) return -EROFS;
    rocksdb_t *db = hg_kv_metadata_lock();
    int rc = 0;
    if (!db) rc = -ENODEV;
    else if (metadata_state != HG_KV_META_LEGACY) rc = -EROFS;
    else {
        char *error = NULL;
        rocksdb_write(db, options, batch, &error);
        if (error) {
            fprintf(stderr, "legacy metadata write: %s\n", error);
            rocksdb_free(error);
            rc = -EIO;
        }
    }
    hg_kv_metadata_unlock();
    return rc;
}

#define HG_KV_OBJ_KEY_LEN      (2u + HIFS_META_OBJECT_ID_SIZE)
#define HG_KV_VP_KEY_LEN       (2u + sizeof(uint64_t))
#define HG_KV_IP_KEY_LEN       (2u + (sizeof(uint64_t) * 2u))
#define HG_KV_DP_KEY_LEN       (2u + (sizeof(uint64_t) * 3u))
#define HG_KV_MISC_KEY_LEN     (2u + (sizeof(uint64_t) * 2u))
#define HG_KV_MB_KEY_LEN       (2u + (sizeof(uint64_t) * 3u))

static inline char *hg_kv_store_u64(char *dst, uint64_t value)
{
    uint64_t le = htole64(value);
    memcpy(dst, &le, sizeof(le));
    return dst + sizeof(le);
}

static size_t hg_kv_make_obj_key(char a, char b,
                                 const uint8_t obj_id[HIFS_META_OBJECT_ID_SIZE],
                                 char key_out[HG_KV_OBJ_KEY_LEN])
{
    key_out[0] = a;
    key_out[1] = b;
    memcpy(&key_out[2], obj_id, HIFS_META_OBJECT_ID_SIZE);
    return HG_KV_OBJ_KEY_LEN;
}

static size_t hg_kv_make_vp_key(uint64_t volume_id, char key_out[HG_KV_VP_KEY_LEN])
{
    char *cursor = key_out;
    *cursor++ = 'v';
    *cursor++ = 'p';
    cursor = hg_kv_store_u64(cursor, volume_id);
    return (size_t)(cursor - key_out);
}

static size_t hg_kv_make_ip_key(uint64_t volume_id,
                                uint64_t inode_key,
                                char key_out[HG_KV_IP_KEY_LEN])
{
    char *cursor = key_out;
    *cursor++ = 'i';
    *cursor++ = 'p';
    cursor = hg_kv_store_u64(cursor, volume_id);
    cursor = hg_kv_store_u64(cursor, inode_key);
    return (size_t)(cursor - key_out);
}

static size_t hg_kv_make_dp_key(uint64_t volume_id,
                                uint64_t parent_inode_key,
                                uint64_t name_hash,
                                char key_out[HG_KV_DP_KEY_LEN])
{
    char *cursor = key_out;
    *cursor++ = 'd';
    *cursor++ = 'p';
    cursor = hg_kv_store_u64(cursor, volume_id);
    cursor = hg_kv_store_u64(cursor, parent_inode_key);
    cursor = hg_kv_store_u64(cursor, name_hash);
    return (size_t)(cursor - key_out);
}

static size_t hg_kv_make_misc_key(char a,
                                  char b,
                                  uint64_t volume_id,
                                  uint64_t extra,
                                  char key_out[HG_KV_MISC_KEY_LEN])
{
    char *cursor = key_out;
    *cursor++ = a;
    *cursor++ = b;
    cursor = hg_kv_store_u64(cursor, volume_id);
    cursor = hg_kv_store_u64(cursor, extra);
    return (size_t)(cursor - key_out);
}

static size_t hg_kv_make_mb_key(uint64_t volume_id,
                                uint64_t inode_key,
                                uint64_t block_no,
                                char key_out[HG_KV_MB_KEY_LEN])
{
    char *cursor = key_out;
    *cursor++ = 'm';
    *cursor++ = 'b';
    cursor = hg_kv_store_u64(cursor, volume_id);
    cursor = hg_kv_store_u64(cursor, inode_key);
    cursor = hg_kv_store_u64(cursor, block_no);
    return (size_t)(cursor - key_out);
}

static int hg_kv_put_value(const char *key, size_t key_len,
                           const void *value, size_t value_len)
{
    if (!key || !value || !key_len || !value_len) return -EINVAL;
    rocksdb_writebatch_t *batch = rocksdb_writebatch_create();
    rocksdb_writeoptions_t *options = rocksdb_writeoptions_create();
    if (!batch || !options) {
        if (batch) rocksdb_writebatch_destroy(batch);
        if (options) rocksdb_writeoptions_destroy(options);
        return -ENOMEM;
    }
    rocksdb_writebatch_put(batch, key, key_len, value, value_len);
    int rc = hg_kv_legacy_commit(options, batch);
    rocksdb_writeoptions_destroy(options);
    rocksdb_writebatch_destroy(batch);
    return rc;
}

static int hg_kv_delete_key(const char *key, size_t key_len)
{
    if (!key || !key_len) return -EINVAL;
    rocksdb_writebatch_t *batch = rocksdb_writebatch_create();
    rocksdb_writeoptions_t *options = rocksdb_writeoptions_create();
    if (!batch || !options) {
        if (batch) rocksdb_writebatch_destroy(batch);
        if (options) rocksdb_writeoptions_destroy(options);
        return -ENOMEM;
    }
    rocksdb_writebatch_delete(batch, key, key_len);
    int rc = hg_kv_legacy_commit(options, batch);
    rocksdb_writeoptions_destroy(options);
    rocksdb_writebatch_destroy(batch);
    return rc;
}

static int hg_kv_get_value(const char *key,
                           size_t key_len,
                           void *out_buf,
                           size_t expected_len)
{
    if (!g_db || !key || !out_buf || key_len == 0 || expected_len == 0) {
        return -1;
    }
    char *err = NULL;
    size_t vlen = 0;
    rocksdb_readoptions_t *ropt = rocksdb_readoptions_create();
    char *val = rocksdb_get(g_db, ropt,
                            key, key_len,
                            &vlen, &err);
    rocksdb_readoptions_destroy(ropt);

    if (err != NULL) {
        fprintf(stderr, "rocksdb_get error: %s\n", err);
        free(err);
        return -1;
    }

    if (!val) {
        return -1;
    }

    if (vlen != expected_len) {
        fprintf(stderr, "rocksdb_get size mismatch (%zu != %zu)\n",
                vlen, expected_len);
        free(val);
        return -1;
    }

    memcpy(out_buf, val, expected_len);
    free(val);
    return 0;
}

static int hg_kv_put_meta_obj(char prefix_a, char prefix_b,
                              const uint8_t obj_id[HIFS_META_OBJECT_ID_SIZE],
                              const void *obj,
                              size_t obj_size)
{
    if (!obj_id || !obj) {
        return -1;
    }
    char key[HG_KV_OBJ_KEY_LEN];
    size_t key_len = hg_kv_make_obj_key(prefix_a, prefix_b, obj_id, key);
    return hg_kv_put_value(key, key_len, obj, obj_size);
}

static int hg_kv_get_meta_obj(char prefix_a, char prefix_b,
                              const uint8_t obj_id[HIFS_META_OBJECT_ID_SIZE],
                              void *out_obj,
                              size_t obj_size)
{
    if (!obj_id || !out_obj) {
        return -1;
    }
    char key[HG_KV_OBJ_KEY_LEN];
    size_t key_len = hg_kv_make_obj_key(prefix_a, prefix_b, obj_id, key);
    return hg_kv_get_value(key, key_len, out_obj, obj_size);
}

int hg_kv_put_superblock(const struct hg_meta_superblock_obj *obj)
{
    if (!obj) {
        return -1;
    }
    return hg_kv_put_meta_obj('s', 'b', obj->hdr.self_id, obj, sizeof(*obj));
}

int hg_kv_get_superblock(const uint8_t superblock_id[HIFS_META_OBJECT_ID_SIZE],
                         struct hg_meta_superblock_obj *out)
{
    return hg_kv_get_meta_obj('s', 'b', superblock_id, out, sizeof(*out));
}

int hg_kv_put_volume_root(const struct hg_meta_volume_root_obj *vr)
{
    if (!vr) {
        return -1;
    }
    return hg_kv_put_meta_obj('v', 'r', vr->hdr.self_id, vr, sizeof(*vr));
}

int hg_kv_get_volume_root(const uint8_t volume_root_id[HIFS_META_OBJECT_ID_SIZE],
                          struct hg_meta_volume_root_obj *out)
{
    return hg_kv_get_meta_obj('v', 'r', volume_root_id, out, sizeof(*out));
}

int hg_kv_put_volume_root_ptr(uint64_t volume_id,
                              const uint8_t volume_root_id[HIFS_META_OBJECT_ID_SIZE])
{
    if (!volume_root_id) {
        return -1;
    }
    char key[HG_KV_VP_KEY_LEN];
    size_t key_len = hg_kv_make_vp_key(volume_id, key);
    return hg_kv_put_value(key, key_len, volume_root_id, HIFS_META_OBJECT_ID_SIZE);
}

int hg_kv_get_volume_root_ptr(uint64_t volume_id,
                              uint8_t volume_root_id[HIFS_META_OBJECT_ID_SIZE])
{
    char key[HG_KV_VP_KEY_LEN];
    size_t key_len = hg_kv_make_vp_key(volume_id, key);
    return hg_kv_get_value(key, key_len, volume_root_id, HIFS_META_OBJECT_ID_SIZE);
}

int hg_kv_put_dentry(const struct hg_meta_dentry_obj *de)
{
    if (!de) {
        return -1;
    }
    return hg_kv_put_meta_obj('d', 'e', de->hdr.self_id, de, sizeof(*de));
}

int hg_kv_get_dentry(const uint8_t dentry_id[HIFS_META_OBJECT_ID_SIZE],
                     struct hg_meta_dentry_obj *out)
{
    return hg_kv_get_meta_obj('d', 'e', dentry_id, out, sizeof(*out));
}

int hg_kv_put_dentry_ptr(uint64_t volume_id,
                         uint64_t parent_inode_key,
                         uint64_t name_hash,
                         const uint8_t dentry_id[HIFS_META_OBJECT_ID_SIZE])
{
    if (!dentry_id) {
        return -1;
    }
    char key[HG_KV_DP_KEY_LEN];
    size_t key_len = hg_kv_make_dp_key(volume_id, parent_inode_key, name_hash, key);
    return hg_kv_put_value(key, key_len, dentry_id, HIFS_META_OBJECT_ID_SIZE);
}

int hg_kv_delete_dentry_ptr(uint64_t volume_id,
                            uint64_t parent_inode_key,
                            uint64_t name_hash)
{
    char key[HG_KV_DP_KEY_LEN];
    size_t key_len = hg_kv_make_dp_key(volume_id, parent_inode_key, name_hash, key);
    return hg_kv_delete_key(key, key_len);
}

int hg_kv_put_inode_obj(const struct hg_meta_inode_obj *obj)
{
    if (!obj) {
        return -1;
    }
    return hg_kv_put_meta_obj('i', 'n', obj->hdr.self_id, obj, sizeof(*obj));
}

int hg_kv_get_inode_obj(const uint8_t inode_obj_id[HIFS_META_OBJECT_ID_SIZE],
                        struct hg_meta_inode_obj *out)
{
    return hg_kv_get_meta_obj('i', 'n', inode_obj_id, out, sizeof(*out));
}

int hg_kv_put_inode_ptr(uint64_t volume_id,
                        uint64_t inode_key,
                        const uint8_t inode_obj_id[HIFS_META_OBJECT_ID_SIZE])
{
    if (!inode_obj_id) {
        return -1;
    }
    char key[HG_KV_IP_KEY_LEN];
    size_t key_len = hg_kv_make_ip_key(volume_id, inode_key, key);
    return hg_kv_put_value(key, key_len, inode_obj_id, HIFS_META_OBJECT_ID_SIZE);
}

int hg_kv_get_inode_ptr(uint64_t volume_id,
                        uint64_t inode_key,
                        uint8_t inode_obj_id[HIFS_META_OBJECT_ID_SIZE])
{
    char key[HG_KV_IP_KEY_LEN];
    size_t key_len = hg_kv_make_ip_key(volume_id, inode_key, key);
    return hg_kv_get_value(key, key_len, inode_obj_id, HIFS_META_OBJECT_ID_SIZE);
}

int hg_kv_put_volume_super(uint64_t volume_id,
                           const struct hifs_volume_superblock *vsb)
{
    if (!vsb) {
        return -1;
    }
    char key[HG_KV_MISC_KEY_LEN];
    size_t key_len = hg_kv_make_misc_key('s', 'u', volume_id, 0, key);
    return hg_kv_put_value(key, key_len, vsb, sizeof(*vsb));
}

int hg_kv_get_volume_super(uint64_t volume_id,
                           struct hifs_volume_superblock *out)
{
    if (!out) {
        return -1;
    }
    char key[HG_KV_MISC_KEY_LEN];
    size_t key_len = hg_kv_make_misc_key('s', 'u', volume_id, 0, key);
    return hg_kv_get_value(key, key_len, out, sizeof(*out));
}

int hg_kv_put_root_dentry(uint64_t volume_id,
                          const struct hifs_volume_root_dentry *root)
{
    if (!root) {
        return -1;
    }
    char key[HG_KV_MISC_KEY_LEN];
    size_t key_len = hg_kv_make_misc_key('r', 'd', volume_id, 0, key);
    return hg_kv_put_value(key, key_len, root, sizeof(*root));
}

int hg_kv_get_root_dentry(uint64_t volume_id,
                          struct hifs_volume_root_dentry *out)
{
    if (!out) {
        return -1;
    }
    char key[HG_KV_MISC_KEY_LEN];
    size_t key_len = hg_kv_make_misc_key('r', 'd', volume_id, 0, key);
    return hg_kv_get_value(key, key_len, out, sizeof(*out));
}

int hg_kv_put_volume_dentry(uint64_t volume_id,
                            uint64_t inode_key,
                            uint64_t parent_inode_key,
                            uint64_t name_hash,
                            const struct hifs_volume_dentry *dent)
{
    if (!dent) {
        return -1;
    }
    char inode_key_buf[HG_KV_MISC_KEY_LEN];
    size_t inode_key_len = hg_kv_make_misc_key('d', 'i', volume_id,
                                               inode_key, inode_key_buf);
    int rc = hg_kv_put_value(inode_key_buf, inode_key_len, dent, sizeof(*dent));
    if (rc != 0) {
        return rc;
    }

    char name_key[HG_KV_DP_KEY_LEN];
    size_t name_key_len = hg_kv_make_dp_key(volume_id,
                                            parent_inode_key,
                                            name_hash,
                                            name_key);
    return hg_kv_put_value(name_key, name_key_len, dent, sizeof(*dent));
}

int hg_kv_get_volume_dentry_by_inode(uint64_t volume_id,
                                     uint64_t inode_key,
                                     struct hifs_volume_dentry *out)
{
    if (!out) {
        return -1;
    }
    char key[HG_KV_MISC_KEY_LEN];
    size_t key_len = hg_kv_make_misc_key('d', 'i', volume_id, inode_key, key);
    return hg_kv_get_value(key, key_len, out, sizeof(*out));
}

int hg_kv_get_volume_dentry_by_name(uint64_t volume_id,
                                    uint64_t parent_inode_key,
                                    uint64_t name_hash,
                                    struct hifs_volume_dentry *out)
{
    if (!out) {
        return -1;
    }
    char key[HG_KV_DP_KEY_LEN];
    size_t key_len = hg_kv_make_dp_key(volume_id, parent_inode_key, name_hash, key);
    return hg_kv_get_value(key, key_len, out, sizeof(*out));
}

int hg_kv_put_volume_inode(uint64_t volume_id,
                           const struct hifs_inode_wire *inode)
{
    if (!inode) {
        return -1;
    }
    uint64_t ino_host = le64toh(inode->i_ino);
    char key[HG_KV_MISC_KEY_LEN];
    size_t key_len = hg_kv_make_misc_key('i', 'w', volume_id, ino_host, key);
    return hg_kv_put_value(key, key_len, inode, sizeof(*inode));
}

int hg_kv_get_volume_inode(uint64_t volume_id,
                           uint64_t inode_key,
                           struct hifs_inode_wire *out)
{
    if (!out) {
        return -1;
    }
    char key[HG_KV_MISC_KEY_LEN];
    size_t key_len = hg_kv_make_misc_key('i', 'w', volume_id, inode_key, key);
    return hg_kv_get_value(key, key_len, out, sizeof(*out));
}

int hg_kv_put_block_metadata_batch(const struct hifs_meta_block_record *records,
                                   size_t record_count)
{
    if (!records || record_count == 0) {
        return 0;
    }
    if (!g_db) {
        return -1;
    }

    rocksdb_writebatch_t *wb = rocksdb_writebatch_create();
    if (!wb) {
        return -1;
    }

    char key[HG_KV_MB_KEY_LEN];
    for (size_t i = 0; i < record_count; i++) {
        const struct hifs_meta_block_record *rec = &records[i];
        size_t key_len = hg_kv_make_mb_key(rec->volume_id,
                                           rec->inode_key,
                                           rec->block_no,
                                           key);
        rocksdb_writebatch_put(wb,
                               key,
                               key_len,
                               (const char *)rec,
                               sizeof(*rec));
    }

    rocksdb_writeoptions_t *options = rocksdb_writeoptions_create();
    if (!options) { rocksdb_writebatch_destroy(wb); return -ENOMEM; }
    int rc = hg_kv_legacy_commit(options, wb);
    rocksdb_writeoptions_destroy(options);
    rocksdb_writebatch_destroy(wb);
    return rc;
}

int hg_kv_get_raw(const char *key, size_t key_len,
                  void *out_buf, size_t buf_len)
{
    return hg_kv_get_value(key, key_len, out_buf, buf_len);
}

static int kv_open(const char *path, bool create)
{
    if (!path || !*path) return -EINVAL;
    if (hg_kv_metadata_owned()) return -EDEADLK;
    hg_kv_metadata_lock();
    if (g_db) { hg_kv_metadata_unlock(); return 0; }
    char *error = NULL;
    rocksdb_options_t *options = rocksdb_options_create();
    if (!options) { hg_kv_metadata_unlock(); return -ENOMEM; }
    rocksdb_options_set_create_if_missing(options, create);
    g_db = rocksdb_open(options, path, &error);
    rocksdb_options_destroy(options);
    if (error || !g_db) {
        fprintf(stderr, "rocksdb_open: %s\n", error ? error : "no database handle");
        rocksdb_free(error);
        if (g_db) rocksdb_close(g_db);
        g_db = NULL;
        hg_kv_metadata_unlock();
        return -EIO;
    }
    metadata_state = HG_KV_META_LEGACY;
    /* Recognition is read-only, including unknown future control versions.
     * No managed store can briefly accept legacy writes before store_open. */
    rocksdb_readoptions_t *read = rocksdb_readoptions_create();
    if (!read) {
        rocksdb_close(g_db); g_db = NULL;
        hg_kv_metadata_unlock();
        return -ENOMEM;
    }
    rocksdb_iterator_t *it = rocksdb_create_iterator(g_db, read);
    if (!it) {
        rocksdb_readoptions_destroy(read); rocksdb_close(g_db); g_db = NULL;
        hg_kv_metadata_unlock();
        return -ENOMEM;
    }
    rocksdb_iter_seek(it, HG_META_CONTROL_PREFIX, HG_META_CONTROL_PREFIX_SIZE);
    if (rocksdb_iter_valid(it)) {
        size_t length;
        const char *key = rocksdb_iter_key(it, &length);
        if (length >= HG_META_CONTROL_PREFIX_SIZE &&
            !memcmp(key, HG_META_CONTROL_PREFIX, HG_META_CONTROL_PREFIX_SIZE))
            metadata_state = HG_KV_META_NEEDS_OPEN;
    }
    rocksdb_iter_get_error(it, &error);
    rocksdb_iter_destroy(it);
    rocksdb_readoptions_destroy(read);
    if (error) {
        fprintf(stderr, "metadata ownership detection: %s\n", error);
        rocksdb_free(error);
        rocksdb_close(g_db); g_db = NULL;
        hg_kv_metadata_unlock();
        return -EIO;
    }
    hg_kv_metadata_unlock();
    return 0;
}

int hg_kv_init(const char *path) { return kv_open(path, true); }
int hg_kv_open_existing(const char *path) { return kv_open(path, false); }

void hg_kv_shutdown(void)
{
    if (hg_kv_metadata_owned()) {
        fprintf(stderr, "cannot close RocksDB from inside an active metadata transaction\n");
        return;
    }
    hg_kv_metadata_lock();
    if (g_db) rocksdb_close(g_db);
    g_db = NULL;
    metadata_state = HG_KV_META_LEGACY;
    hg_kv_metadata_unlock();
}

/* Key builder for h2s: [ 'h','2', algo, hash[32] ] */
static void make_h2s_key(uint8_t hash_algo,
                         const uint8_t hash[32],
                         char *key_out,
                         size_t *key_len_out)
{
    key_out[0] = 'h';
    key_out[1] = '2';
    key_out[2] = (char)hash_algo;
    memcpy(&key_out[3], hash, 32);
    *key_len_out = 3 + 32;
}

static void make_vb_key(uint64_t volume_id,
			uint64_t block_no,
			char *key_out,
			size_t *key_len_out)
{
	key_out[0] = 'v';
	key_out[1] = 'b';
	memcpy(&key_out[2], &volume_id, sizeof(volume_id));
	memcpy(&key_out[2 + sizeof(volume_id)], &block_no, sizeof(block_no));
	*key_len_out = 2 + sizeof(volume_id) + sizeof(block_no);
}

static void make_estripe_key(uint64_t estripe_id,
			     char *key_out,
			     size_t *key_len_out)
{
	key_out[0] = 'e';
	key_out[1] = 's';
	memcpy(&key_out[2], &estripe_id, sizeof(estripe_id));
	*key_len_out = 2 + sizeof(estripe_id);
}

static void make_estripe_data_key(uint64_t estripe_id,
				  char *key_out,
				  size_t *key_len_out)
{
	key_out[0] = 'e';
	key_out[1] = 'd';
	memcpy(&key_out[2], &estripe_id, sizeof(estripe_id));
	*key_len_out = 2 + sizeof(estripe_id);
}

/* Each stable storage-node ID owns a 32-bit fragment-handle namespace.
 * Reserve the counter durably before exposing the ID to any network write.
 * These numeric handles are not content hashes or placement IDs. */
int hg_kv_alloc_estripe_id(uint32_t node_id, uint64_t *out)
{
    static pthread_mutex_t allocation_lock = PTHREAD_MUTEX_INITIALIZER;
    if (!node_id || !out)
        return -EINVAL;
    *out = 0;
    pthread_mutex_lock(&allocation_lock);
    int rc = -EIO;
    if (!g_db)
        goto unlock;

    char key[2 + sizeof(uint32_t)] = {'e', 'a'};
    uint32_t node_le = htole32(node_id);
    memcpy(key + 2, &node_le, sizeof(node_le));
    rocksdb_readoptions_t *ropt = rocksdb_readoptions_create();
    rocksdb_writeoptions_t *wopt = rocksdb_writeoptions_create();
    rocksdb_writeoptions_set_sync(wopt, 1);
    char *err = NULL;
    size_t len = 0;
    char *value = rocksdb_get(g_db, ropt, key, sizeof(key), &len, &err);
    uint32_t counter = 0;
    if (err || (value && len != sizeof(counter))) {
        rocksdb_free(value);
        goto cleanup;
    }
    if (value) {
        memcpy(&counter, value, sizeof(counter));
        counter = le32toh(counter);
    }
    rocksdb_free(value);

    uint64_t id;
    for (;;) {
        if (counter == UINT32_MAX) {
            rc = -EOVERFLOW;
            goto cleanup;
        }
        id = ((uint64_t)node_id << 32) | ++counter;
        /* Avoid pre-existing handles when upgrading an older database. */
        char old_key[2 + sizeof(uint64_t)];
        size_t old_key_len;
        make_estripe_data_key(id, old_key, &old_key_len);
        value = rocksdb_get(g_db, ropt, old_key, old_key_len, &len, &err);
        bool exists = value != NULL;
        rocksdb_free(value);
        if (err)
            goto cleanup;
        if (exists)
            continue;
        make_estripe_key(id, old_key, &old_key_len);
        value = rocksdb_get(g_db, ropt, old_key, old_key_len, &len, &err);
        exists = value != NULL;
        rocksdb_free(value);
        if (err)
            goto cleanup;
        if (!exists)
            break;
    }
    counter = htole32(counter);
    rocksdb_put(g_db, wopt, key, sizeof(key),
                (const char *)&counter, sizeof(counter), &err);
    if (!err) {
        *out = id;
        rc = 0;
    }
cleanup:
    if (err) {
        fprintf(stderr, "hg_kv_alloc_estripe_id: %s\n", err);
        rocksdb_free(err);
    }
    rocksdb_readoptions_destroy(ropt);
    rocksdb_writeoptions_destroy(wopt);
unlock:
    pthread_mutex_unlock(&allocation_lock);
    return rc;
}

static void make_vif_key(uint64_t volume_id,
			 uint64_t inode_id,
			 uint16_t fp_index,
			 char *key_out,
			 size_t *key_len_out)
{
	key_out[0] = 'v';
	key_out[1] = 'i';
	key_out[2] = 'f';
	size_t off = 3;
	memcpy(&key_out[off], &volume_id, sizeof(volume_id));
	off += sizeof(volume_id);
	memcpy(&key_out[off], &inode_id, sizeof(inode_id));
	off += sizeof(inode_id);
	memcpy(&key_out[off], &fp_index, sizeof(fp_index));
	off += sizeof(fp_index);
	*key_len_out = off;
}

int hg_kv_put_h2s(uint8_t hash_algo,
                  const uint8_t hash[32],
                  const struct H2SEntry *e)
{
    if (!g_db) return -1;

    char key[3 + 32];
    size_t klen = 0;
    make_h2s_key(hash_algo, hash, key, &klen);

    return hg_kv_put_value(key, klen, e, sizeof(*e));
}

int hg_kv_get_h2s(uint8_t hash_algo,
                  const uint8_t hash[32],
                  struct H2SEntry *out)
{
    if (!g_db) return -1;

    char key[3 + 32];
    size_t klen = 0;
    make_h2s_key(hash_algo, hash, key, &klen);

    char *err = NULL;
    size_t vlen = 0;
    rocksdb_readoptions_t *ropt = rocksdb_readoptions_create();
    char *val = rocksdb_get(g_db, ropt,
                            key, klen,
                            &vlen, &err);
    rocksdb_readoptions_destroy(ropt);

    if (err != NULL) {
        fprintf(stderr, "rocksdb_get error: %s\n", err);
        free(err);
        return -1;
    }

    if (!val) {
        return -1; /* not found */
    }

    if (vlen != sizeof(*out)) {
        fprintf(stderr, "hg_kv_get_h2s: size mismatch (%zu != %zu)\n",
                vlen, sizeof(*out));
        free(val);
        return -1;
    }

    memcpy(out, val, sizeof(*out));
    free(val);
    return 0;
}

int hg_kv_get_vb_entry(uint64_t volume_id,
		       uint64_t block_no,
		       struct VbEntry *out)
{
	if (!g_db || !out)
		return -1;

	char key[2 + sizeof(uint64_t) * 2];
	size_t klen = 0;
	make_vb_key(volume_id, block_no, key, &klen);

	char *err = NULL;
	size_t vlen = 0;
	rocksdb_readoptions_t *ropt = rocksdb_readoptions_create();
	char *val = rocksdb_get(g_db, ropt,
				key, klen,
				&vlen, &err);
	rocksdb_readoptions_destroy(ropt);

	if (err != NULL) {
		fprintf(stderr, "hg_kv_get_vb_entry: rocksdb_get error: %s\n", err);
		free(err);
		return -1;
	}
	if (!val)
		return -1;
	if (vlen != sizeof(*out)) {
		fprintf(stderr, "hg_kv_get_vb_entry: size mismatch (%zu != %zu)\n",
			vlen, sizeof(*out));
		free(val);
		return -1;
	}
	memcpy(out, val, sizeof(*out));
	free(val);
	return 0;
}

int hg_kv_get_estripe_loc(uint64_t estripe_id,
			  struct EstripeLoc *out)
{
	if (!g_db || !out)
		return -1;

	char key[2 + sizeof(uint64_t)];
	size_t klen = 0;
	make_estripe_key(estripe_id, key, &klen);

	char *err = NULL;
	size_t vlen = 0;
	rocksdb_readoptions_t *ropt = rocksdb_readoptions_create();
	char *val = rocksdb_get(g_db, ropt,
				key, klen,
				&vlen, &err);
	rocksdb_readoptions_destroy(ropt);

	if (err != NULL) {
		fprintf(stderr, "hg_kv_get_estripe_loc: rocksdb_get error: %s\n", err);
		free(err);
		return -1;
	}
	if (!val)
		return -1;
	if (vlen != sizeof(*out)) {
		fprintf(stderr, "hg_kv_get_estripe_loc: size mismatch (%zu != %zu)\n",
			vlen, sizeof(*out));
		free(val);
		return -1;
	}
	memcpy(out, val, sizeof(*out));
	free(val);
	return 0;
}

int hg_kv_get_vif_entry(uint64_t volume_id,
			uint64_t inode_id,
			uint16_t fp_index,
			struct hifs_block_fingerprint_wire *out)
{
	if (!g_db || !out)
		return -1;

	char key[3 + sizeof(volume_id) + sizeof(inode_id) + sizeof(fp_index)];
	size_t klen = 0;
	make_vif_key(volume_id, inode_id, fp_index, key, &klen);

	char *err = NULL;
	size_t vlen = 0;
	rocksdb_readoptions_t *ropt = rocksdb_readoptions_create();
	char *val = rocksdb_get(g_db, ropt,
				key, klen,
				&vlen, &err);
	rocksdb_readoptions_destroy(ropt);

	if (err != NULL) {
		fprintf(stderr, "hg_kv_get_vif_entry: rocksdb_get error: %s\n", err);
		free(err);
		return -1;
	}
	if (!val)
		return -1;
	if (vlen != sizeof(*out)) {
		fprintf(stderr, "hg_kv_get_vif_entry: size mismatch (%zu != %zu)\n",
			vlen, sizeof(*out));
		free(val);
		return -1;
	}
	memcpy(out, val, sizeof(*out));
	free(val);
	return 0;
}

int hg_kv_put_estripe_chunk(uint64_t estripe_id,
			    const uint8_t *data,
			    size_t len)
{
	if (!g_db || !data || len == 0)
		return -1;

	char key[2 + sizeof(uint64_t)];
	size_t klen = 0;
	make_estripe_data_key(estripe_id, key, &klen);

	char *err = NULL;
	rocksdb_writeoptions_t *wopt = rocksdb_writeoptions_create();
	rocksdb_put(g_db, wopt,
		    key, klen,
		    (const char *)data, len,
		    &err);
	rocksdb_writeoptions_destroy(wopt);
	if (err != NULL) {
		fprintf(stderr, "hg_kv_put_estripe_chunk: rocksdb_put error: %s\n", err);
		free(err);
		return -1;
	}
	return 0;
}

int hg_kv_get_estripe_chunk(uint64_t estripe_id,
			    uint8_t **out_data,
			    size_t *out_len)
{
	if (!g_db || !out_data || !out_len)
		return -1;

	char key[2 + sizeof(uint64_t)];
	size_t klen = 0;
	make_estripe_data_key(estripe_id, key, &klen);

	char *err = NULL;
	size_t vlen = 0;
	rocksdb_readoptions_t *ropt = rocksdb_readoptions_create();
	char *val = rocksdb_get(g_db, ropt,
				key, klen,
				&vlen, &err);
	rocksdb_readoptions_destroy(ropt);

	if (err != NULL) {
		fprintf(stderr, "hg_kv_get_estripe_chunk: rocksdb_get error: %s\n", err);
		free(err);
		return -1;
	}
	if (!val)
		return -1;

	*out_data = (uint8_t *)val;
	*out_len = vlen;
	return 0;
}

int hg_kv_apply_put_block(const struct RaftPutBlock *cmd)
{
	if (!g_db || !cmd)
		return -1;

	struct H2SEntry h2s = {0};
	bool have_existing = (hg_kv_get_h2s(cmd->hash_algo, cmd->hash, &h2s) == 0);

	if (have_existing) {
		if (h2s.ref_count < UINT64_MAX)
			h2s.ref_count++;
	} else {
		h2s.ref_count = 1;
		for (size_t i = 0; i < HIFS_EC_STRIPES; ++i)
			h2s.estripe_ids[i] = cmd->ec_stripes[i].estripe_id;
	}

	struct VbEntry vb = {0};
	vb.hash_algo = cmd->hash_algo;
	memcpy(vb.block_hash, cmd->hash, HIFS_BLOCK_HASH_SIZE);

	rocksdb_writebatch_t *wb = rocksdb_writebatch_create();

    char h_key[3 + 32];
	size_t h_key_len = 0;
	make_h2s_key(cmd->hash_algo, cmd->hash, h_key, &h_key_len);
	rocksdb_writebatch_put(wb,
			       h_key, h_key_len,
			       (const char *)&h2s, sizeof(h2s));

	char vb_key[2 + sizeof(uint64_t) * 2];
	size_t vb_key_len = 0;
	make_vb_key(cmd->volume_id, cmd->block_no, vb_key, &vb_key_len);
	rocksdb_writebatch_put(wb,
			       vb_key, vb_key_len,
			       (const char *)&vb, sizeof(vb));

#if !HIFS_DEBUG_DISABLE_STRIPES
	for (size_t i = 0; i < HIFS_EC_STRIPES; ++i) {
		struct EstripeLoc loc = {
			.shard_id = cmd->ec_stripes[i].shard_id,
			.storage_node_id = cmd->ec_stripes[i].storage_node_id,
			.block_offset = cmd->ec_stripes[i].block_offset,
		};
		char es_key[2 + sizeof(uint64_t)];
		size_t es_key_len = 0;
		make_estripe_key(cmd->ec_stripes[i].estripe_id, es_key, &es_key_len);
		rocksdb_writebatch_put(wb,
				       es_key, es_key_len,
				       (const char *)&loc, sizeof(loc));
	}
#endif

	uint64_t t0 = hg_now_ns();

	atomic_fetch_add(&g_stats.kv_putblock_calls, 1);
	atomic_fetch_add(&g_stats.kv_putblock_bytes, HIFS_DEFAULT_BLOCK_SIZE );

	if (have_existing) {
		atomic_fetch_add(&g_stats.kv_putblock_dedup_hits, 1);
	} else {
		atomic_fetch_add(&g_stats.kv_putblock_dedup_misses, 1);
	}


    rocksdb_writeoptions_t *options = rocksdb_writeoptions_create();
    if (!options) { rocksdb_writebatch_destroy(wb); return -ENOMEM; }
    int rc = hg_kv_legacy_commit(options, wb);
    rocksdb_writeoptions_destroy(options);
    rocksdb_writebatch_destroy(wb);
    if (rc) return rc;

	uint64_t t1 = hg_now_ns();
	atomic_fetch_add(&g_stats.kv_rocksdb_writes, 1);
	atomic_fetch_add(&g_stats.kv_rocksdb_write_ns, (t1 - t0));

	return 0;
}

bool hifs_volume_inode_fp_replace(uint64_t volume_id,
				  uint64_t inode_id,
				  uint16_t fp_index,
				  const struct hifs_block_fingerprint_wire *fp)
{
	if (!g_db || fp_index >= HIFS_MAX_BLOCK_HASHES)
		return false;

	char key[3 + sizeof(volume_id) + sizeof(inode_id) + sizeof(fp_index)];
	size_t key_len = 0;
	make_vif_key(volume_id, inode_id, fp_index, key, &key_len);

    bool do_delete = (!fp) || ((fp->block_no == 0) && (fp->hash_algo == 0));
    int rc = do_delete ? hg_kv_delete_key(key, key_len) :
                        hg_kv_put_value(key, key_len, fp, sizeof(*fp));
    return rc == 0;
}

bool hifs_volume_inode_fp_sync(uint64_t volume_id,
			       uint64_t inode_id,
			       const struct hifs_block_fingerprint_wire *fps,
			       uint16_t fp_count)
{
	if (!g_db) {
		fprintf(stderr,
			"hifs_volume_inode_fp_sync: RocksDB unavailable (volume %llu inode %llu)\n",
			(unsigned long long)volume_id,
			(unsigned long long)inode_id);
		return false;
	}

	for (uint16_t i = 0; i < HIFS_MAX_BLOCK_HASHES; ++i) {
		const struct hifs_block_fingerprint_wire *fp = NULL;

		if (fps && i < fp_count)
			fp = &fps[i];

            
		if (!hifs_volume_inode_fp_replace(volume_id, inode_id, i, fp))
			return false;
	}

	return true;
}

long long get_next_auto_increment_id(rocksdb_t *db, rocksdb_readoptions_t *read,
                                     rocksdb_writeoptions_t *options)
{
    if (hg_kv_metadata_owned()) return -1;
    rocksdb_t *current = hg_kv_metadata_lock();
    if (!current || db != current || metadata_state != HG_KV_META_LEGACY) {
        hg_kv_metadata_unlock();
        return -1;
    }
    char *error = NULL;
    size_t length;
    char *value = rocksdb_get(db, read, "next_id_counter", 15, &length, &error);
    long long last = 0;
    if (error) { rocksdb_free(error); rocksdb_free(value); hg_kv_metadata_unlock(); return -1; }
    if (value) {
        char number[32];
        if (!length || length >= sizeof(number)) { rocksdb_free(value); hg_kv_metadata_unlock(); return -1; }
        memcpy(number, value, length); number[length] = 0;
        char *end = NULL;
        errno = 0;
        last = strtoll(number, &end, 10);
        if (errno || end != number + length || last < 0 || last == LLONG_MAX) {
            rocksdb_free(value); hg_kv_metadata_unlock(); return -1;
        }
        rocksdb_free(value);
    }
    char encoded[32];
    int size = snprintf(encoded, sizeof(encoded), "%lld", last + 1);
    rocksdb_put(db, options, "next_id_counter", 15, encoded, (size_t)size, &error);
    int failed = error != NULL;
    rocksdb_free(error);
    hg_kv_metadata_unlock();
    return failed ? -1 : last + 1;
}
