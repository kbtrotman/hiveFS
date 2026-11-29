/* Offline test fixture editor, never a daemon/RPC namespace writer. */
#include "fs_graph_fixture.h"
#include <rocksdb/c.h>
int main(int argc,char **argv)
{
    assert(argc==3 || argc==4);uint64_t cluster=argc==4?strtoull(argv[3],NULL,10):73;assert(cluster);struct fixture f;fixture_base(&f);
    const char *names[]={"Z","a\1","aa","a\200","\200"};
    for(unsigned j=0;j<5;++j)fixture_edge(&f,1,11,13,HG_FS_REGULAR,names[j]);
    char maximum[256];memset(maximum,255,255);maximum[255]=0;fixture_edge(&f,1,11,13,HG_FS_REGULAR,maximum);
    size_t i=fixture_find(&f,HG_FS_INODE,1,13,NULL);struct hg_fs_record rec=fixture_read(&f,i);rec.u.inode.ordinary_links+=6;fixture_replace(&f,i,rec);
    for(size_t j=0;j<f.n;++j) {
        struct fixture_row *row=&f.owned[j];
        if(row->kn==33 && !memcmp(row->key,"\0HGTX\1\4",7))fixture_put(row->key+17,cluster,8);
        else {struct hg_fs_record r=fixture_read(&f,j);if(r.kind==HG_FS_ANCHOR){r.u.anchor.cluster_id=cluster;fixture_replace(&f,j,r);}}
    }
    rocksdb_options_t *o=rocksdb_options_create();rocksdb_options_set_create_if_missing(o,0);char *error=NULL;
    rocksdb_t *db=rocksdb_open(o,argv[2],&error);assert(db && !error);rocksdb_options_destroy(o);
    rocksdb_writebatch_t *b=rocksdb_writebatch_create();
    if(!strcmp(argv[1],"seed"))for(size_t j=0;j<f.n;++j)rocksdb_writebatch_put(b,(char *)f.owned[j].key,f.owned[j].kn,(char *)f.owned[j].value,f.owned[j].vn);
    else if(!strcmp(argv[1],"generation")) {
        i=fixture_find(&f,HG_FS_INODE,1,11,NULL);rec=fixture_read(&f,i);rec.u.inode.generation=2;fixture_replace(&f,i,rec);
        rocksdb_writebatch_put(b,(char *)f.owned[i].key,f.owned[i].kn,(char *)f.owned[i].value,f.owned[i].vn);
    } else assert(!"unknown fixture operation");
    rocksdb_writeoptions_t *wo=rocksdb_writeoptions_create();rocksdb_writeoptions_set_sync(wo,1);rocksdb_write(db,wo,b,&error);assert(!error);
    rocksdb_writeoptions_destroy(wo);rocksdb_writebatch_destroy(b);rocksdb_close(db);fixture_close(&f);return 0;
}
