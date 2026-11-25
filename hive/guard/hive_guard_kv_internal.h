/* Internal ownership boundary for the existing single RocksDB handle.
 * Not an RPC interface. Every function below requires the metadata mutex. */
#pragma once
#include <stdbool.h>
#include <rocksdb/c.h>

#define HG_META_CONTROL_PREFIX "\000HGTX"
#define HG_META_CONTROL_PREFIX_SIZE 5u

enum hg_kv_metadata_state {
    HG_KV_META_LEGACY, HG_KV_META_NEEDS_OPEN, HG_KV_META_READY, HG_KV_META_UNCERTAIN
};

/* lock returns the existing handle, possibly NULL. Always pair with unlock.
 * It also serializes initialization/shutdown and all legacy metadata writes. */
rocksdb_t *hg_kv_metadata_lock(void);
void hg_kv_metadata_unlock(void);
bool hg_kv_metadata_owned(void);
enum hg_kv_metadata_state hg_kv_metadata_state(void);
void hg_kv_metadata_set_state(enum hg_kv_metadata_state state);
