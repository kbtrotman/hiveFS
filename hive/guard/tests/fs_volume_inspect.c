/* Read-only test observer, never linked into a daemon or external API. */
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
    size_t volumes=0,inodes=0,entries=0,anchors=0,inode_counters=0;uint64_t governance=0,high=0;
    rocksdb_t *db=hg_kv_metadata_lock();rocksdb_readoptions_t *ro=rocksdb_readoptions_create();rocksdb_iterator_t *it=rocksdb_create_iterator(db,ro);
    printf("{\"roots\":[");bool comma=false;
    for(rocksdb_iter_seek_to_first(it);rocksdb_iter_valid(it);rocksdb_iter_next(it)) {
        size_t kn,vn;const char *key=rocksdb_iter_key(it,&kn),*value=rocksdb_iter_value(it,&vn);struct hg_fs_record r;
        if(kn==33 && !memcmp(key,"\0HGTX\1\4",7)) {
            if((uint8_t)key[15]==2)++inode_counters;
            if((uint8_t)key[15]==1){for(unsigned j=0;j<8;++j)high=high<<8|(uint8_t)value[24+j];}
        }
        if(hg_fs_record_decode(key,kn,value,vn,&r))continue;
        if(r.kind==HG_FS_VOLUME)++volumes;
        else if(r.kind==HG_FS_INODE) {
            ++inodes;struct hg_fs_inode *i=&r.u.inode;
            printf("%s{\"volume\":%"PRIu64",\"inode\":%"PRIu64",\"mode\":%u,\"uid\":%u,\"gid\":%u,\"seconds\":%"PRId64",\"nanoseconds\":%u}",
                comma?",":"",i->oid.origin_volume_id,i->oid.inode_id,i->mode,i->uid,i->gid,i->atime.seconds,i->atime.nanoseconds);comma=true;
            assert(i->oid.inode_id==11 && i->type==HG_FS_DIRECTORY && i->generation==1 && i->size==0 && !i->ordinary_links && !i->subdirectories &&
                hg_fs_oid_equal(i->parent,i->oid) && i->atime.seconds==i->mtime.seconds && i->atime.seconds==i->ctime.seconds &&
                i->atime.nanoseconds==i->mtime.nanoseconds && i->atime.nanoseconds==i->ctime.nanoseconds);
        } else if(r.kind==HG_FS_ANCHOR){++anchors;governance=r.u.anchor.root.origin_volume_id;}
        else ++entries;
    }
    char *err=NULL;rocksdb_iter_get_error(it,&err);assert(!err);rocksdb_iter_destroy(it);rocksdb_readoptions_destroy(ro);hg_kv_metadata_unlock();hg_kv_shutdown();
    printf("],\"volumes\":%zu,\"inodes\":%zu,\"entries\":%zu,\"anchors\":%zu,\"governance\":%"PRIu64",\"volume_high_water\":%"PRIu64",\"inode_counters\":%zu}\n",volumes,inodes,entries,anchors,governance,high,inode_counters);return 0;
}
