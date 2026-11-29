/* Read-only whole-store invariant observer for stopped isolated test guards. */
#include "../hive_guard_kv.h"
#include "../hive_guard_kv_internal.h"
#include "../hive_guard_snapshot_store.h"
#include "../hive_guard_fs_codec.h"
#include <assert.h>
#include <inttypes.h>
int main(int argc,char **argv)
{
    assert(argc==3);uint64_t cluster=strtoull(argv[2],NULL,10);
    assert(!hg_kv_open_existing(argv[1]) && !hg_meta_store_open() && !hg_snapshot_validate_store(cluster));
    size_t inodes=0,dentries=0,aliases=0,physical=0;rocksdb_t *db=hg_kv_metadata_lock();
    rocksdb_readoptions_t *ro=rocksdb_readoptions_create();rocksdb_iterator_t *it=rocksdb_create_iterator(db,ro);
    for(rocksdb_iter_seek_to_first(it);rocksdb_iter_valid(it);rocksdb_iter_next(it)) {
        size_t kn,vn;const char *k=rocksdb_iter_key(it,&kn),*v=rocksdb_iter_value(it,&vn);struct hg_fs_record rec;
        if(kn>=2 && (!memcmp(k,"ed",2) || !memcmp(k,"ea",2)))++physical;
        if(hg_fs_record_decode(k,kn,v,vn,&rec))continue;
        if(rec.kind==HG_FS_INODE)++inodes;
        if(rec.kind==HG_FS_DENTRY)++dentries;
        if(rec.kind==HG_FS_ALIAS)++aliases;
    }
    char *error=NULL;rocksdb_iter_get_error(it,&error);assert(!error);rocksdb_iter_destroy(it);rocksdb_readoptions_destroy(ro);hg_kv_metadata_unlock();hg_kv_shutdown();
    printf("{\"inodes\":%zu,\"dentries\":%zu,\"aliases\":%zu,\"physical_records\":%zu}\n",inodes,dentries,aliases,physical);return 0;
}
