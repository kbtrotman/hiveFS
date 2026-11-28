/* Offline test-only fixture editor. Never linked into a guard or RPC.
 * The namespace bytes are fixtures, not supported filesystem mutations. */
#include "fs_graph_fixture.h"
#include <rocksdb/c.h>
int main(int argc,char **argv)
{
    assert(argc==3 || argc==4);uint64_t cluster=argc==4?strtoull(argv[3],NULL,10):73;assert(cluster);rocksdb_options_t *o=rocksdb_options_create();rocksdb_options_set_create_if_missing(o,0);
    char *error=NULL;rocksdb_t *db=rocksdb_open(o,argv[2],&error);assert(db && !error);rocksdb_options_destroy(o);
    rocksdb_writebatch_t *b=rocksdb_writebatch_create();struct fixture f;fixture_base(&f);
    for(size_t i=0;i<f.n;++i) {
        struct fixture_row *row=&f.owned[i];
        if(row->kn==33 && !memcmp(row->key,"\0HGTX\1\4",7))fixture_put(row->key+17,cluster,8);
        else {
            struct hg_fs_record rec=fixture_read(&f,i);
            if(rec.kind==HG_FS_ANCHOR){rec.u.anchor.cluster_id=cluster;fixture_replace(&f,i,rec);}
        }
    }
    for(size_t i=0;i<f.n;++i) {
        const struct fixture_row *r=&f.owned[i];
        if(!strcmp(argv[1],"seed"))rocksdb_writebatch_put(b,(const char *)r->key,r->kn,(const char *)r->value,r->vn);
        else if(!strcmp(argv[1],"strip"))rocksdb_writebatch_delete(b,(const char *)r->key,r->kn);
    }
    if(!strcmp(argv[1],"corrupt")) {
        size_t i=fixture_find(&f,HG_FS_INODE,1,11,NULL);
        rocksdb_writebatch_delete(b,(const char *)f.owned[i].key,f.owned[i].kn);
    } else assert(!strcmp(argv[1],"seed") || !strcmp(argv[1],"strip"));
    rocksdb_writeoptions_t *wo=rocksdb_writeoptions_create();rocksdb_writeoptions_set_sync(wo,1);rocksdb_writeoptions_disable_WAL(wo,0);
    rocksdb_write(db,wo,b,&error);assert(!error);rocksdb_writeoptions_destroy(wo);rocksdb_writebatch_destroy(b);rocksdb_close(db);fixture_close(&f);return 0;
}
