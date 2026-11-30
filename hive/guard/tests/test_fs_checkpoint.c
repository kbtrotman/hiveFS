/* Real RocksDB fixture tests. No Raft/namespace operation is claimed here. */
#include "fs_graph_fixture.h"
#include "hive_guard_kv.h"
#include "hive_guard_kv_internal.h"
#include "hive_guard_txn.h"
#include <errno.h>
#include <openssl/evp.h>
static int inject;
void __real_rocksdb_write(rocksdb_t *,const rocksdb_writeoptions_t *,rocksdb_writebatch_t *,char **);
void __wrap_rocksdb_write(rocksdb_t *db,const rocksdb_writeoptions_t *o,rocksdb_writebatch_t *b,char **err)
{
    if(!inject || inject==2)__real_rocksdb_write(db,o,b,err);
    if(inject && !*err)*err=strdup("HGFS checkpoint uncertain persistence");
}
static void open_new(const char *root,const char *name)
{char path[1024];snprintf(path,sizeof(path),"%s/%s",root,name);assert(!hg_kv_init(path));assert(!hg_meta_store_initialize());}
static void seed(void)
{
    struct fixture f;fixture_base(&f);
    struct hg_meta_identity id={"fixture",7,"graph",5};struct hg_meta_txn *tx=NULL;
    assert(hg_meta_txn_begin((struct hg_meta_position){2,3},&id,"explicit fixture",16,&tx)==HG_META_NEW);
    for(size_t i=0;i<3;++i){struct hg_allocation_scope scope={i?HG_ALLOC_INODE:HG_ALLOC_VOLUME,73,i};struct hg_allocation_range range;
        assert(!hg_allocation_reserve(tx,&scope,i?89:9,&range));}
    struct hg_meta_result result;assert(!hg_meta_txn_commit(&tx,&result));
    /* Offline fixture construction only: retain the real transaction NUL-key
     * fence. Namespace creation is not implemented by these tests. */
    rocksdb_t *db=hg_kv_metadata_lock();rocksdb_writebatch_t *b=rocksdb_writebatch_create();
    for(size_t i=3;i<f.n;++i)rocksdb_writebatch_put(b,(const char *)f.owned[i].key,f.owned[i].kn,(const char *)f.owned[i].value,f.owned[i].vn);
    rocksdb_writeoptions_t *wo=rocksdb_writeoptions_create();rocksdb_writeoptions_set_sync(wo,1);char *err=NULL;
    rocksdb_write(db,wo,b,&err);assert(!err);rocksdb_writeoptions_destroy(wo);rocksdb_writebatch_destroy(b);hg_kv_metadata_unlock();fixture_close(&f);
}
static void checksum(uint8_t *b,size_t n){unsigned count;assert(EVP_Digest(b,n-32,b+n-32,&count,EVP_sha256(),NULL) && count==32);}
static void equal_digest(const uint8_t expected[32])
{uint8_t got[32];struct hg_meta_position p;assert(!hg_meta_store_digest(got,&p) && !memcmp(got,expected,32));}
int main(int argc,char **argv)
{
    assert(argc==2);uint8_t group[32]={0},*bytes=NULL;size_t length=0;
    open_new(argv[1],"source");assert(!hg_snapshot_validate_store(73));
    struct fixture blocked;fixture_base(&blocked);
    struct hg_meta_identity id={"fence",5,"hgfs",4};struct hg_meta_txn *tx=NULL;
    assert(hg_meta_txn_begin((struct hg_meta_position){1,1},&id,"blocked",7,&tx)==HG_META_NEW);
    assert(hg_meta_txn_put(tx,blocked.owned[3].key,blocked.owned[3].kn,blocked.owned[3].value,blocked.owned[3].vn)==-EINVAL);
    hg_meta_txn_abort(&tx);fixture_close(&blocked);
    struct hg_meta_position untouched;assert(!hg_meta_store_applied(&untouched) && !untouched.index);
    seed();assert(!hg_snapshot_validate_store(73));
    assert(!hg_snapshot_export(73,group,(struct hg_meta_position){2,7},&bytes,&length));assert(bytes[5]==7);
    struct hg_snapshot_view view={0};assert(!hg_snapshot_decode(bytes,length,73,group,&view));
    /* Old v1 cannot carry HGFS, even if a sender reseals its checksum. */
    uint8_t *old=malloc(length);assert(old);memcpy(old,bytes,length);old[5]=1;checksum(old,length);
    struct hg_snapshot_view rejected={0};assert(hg_snapshot_decode(old,length,73,group,&rejected)==-EPROTONOSUPPORT);free(old);
    hg_kv_shutdown();
    for(int failure=0;failure<=2;++failure) {
        char name[40];snprintf(name,sizeof(name),"target-%d",failure);open_new(argv[1],name);
        uint64_t local;assert(!hg_kv_alloc_estripe_id(2,&local));assert(!hg_kv_put_estripe_chunk(local,(const uint8_t *)"local",5));
        uint8_t before[32];struct hg_meta_position pos;assert(!hg_meta_store_digest(before,&pos));
        struct hg_snapshot_view bad=view;bad.records=calloc(view.count,sizeof(*bad.records));assert(bad.records);
        memcpy(bad.records,view.records,view.count*sizeof(*bad.records));
        size_t root=0;
        for(size_t i=0;i<bad.count;++i){struct hg_fs_record rec;const struct hg_snapshot_record *s=&bad.records[i];
            if(!hg_fs_record_decode(s->key,s->key_length,s->value,s->length,&rec) && rec.kind==HG_FS_INODE && rec.u.inode.oid.inode_id==11){root=i;break;}}
        assert(root);memmove(bad.records+root,bad.records+root+1,(bad.count-root-1)*sizeof(*bad.records));--bad.count;
        assert(hg_snapshot_install(&bad)<0);equal_digest(before);free(bad.records);
        bad=view;bad.count=HG_SNAPSHOT_MAX_RECORDS+1;assert(hg_snapshot_install(&bad)<0);equal_digest(before);
        inject=failure;int rc=hg_snapshot_install(&view);inject=0;assert(rc==(failure?-EIO:0));
        if(failure){hg_kv_shutdown();char path[1024];snprintf(path,sizeof(path),"%s/%s",argv[1],name);assert(!hg_kv_open_existing(path));assert(!hg_meta_store_open());}
        assert(!hg_snapshot_validate_store(73));assert(!hg_meta_store_applied(&pos));assert(pos.index==(failure==1?0:3));
        if(failure==1)assert(!hg_snapshot_install(&view));
        assert(!hg_snapshot_store_matches(&view,false));
        uint8_t *physical=NULL;size_t n=0;assert(!hg_kv_get_estripe_chunk(local,&physical,&n));assert(n==5 && !memcmp(physical,"local",5));free(physical);
        uint64_t next;assert(!hg_kv_alloc_estripe_id(2,&next) && next==local+1);
        /* Corrupt current roots: startup/export verification must refuse, never repair. */
        rocksdb_t *db=hg_kv_metadata_lock();rocksdb_writeoptions_t *wo=rocksdb_writeoptions_create();char *err=NULL;
        rocksdb_delete(db,wo,(const char *)view.records[root].key,view.records[root].key_length,&err);assert(!err);
        rocksdb_writeoptions_destroy(wo);hg_kv_metadata_unlock();
        assert(hg_snapshot_validate_store(73)<0);uint8_t *badbytes=NULL;size_t badn=0;
        assert(hg_snapshot_export(73,group,(struct hg_meta_position){2,8},&badbytes,&badn)<0 && !badbytes);
        hg_kv_shutdown();
    }
    hg_snapshot_view_close(&view);free(bytes);
    /* Existing Stage 0 can outgrow checkpoint export while keeping history.
     * Keep that recovery behavior: graph validation must not impose export caps
     * on a no-HGFS store's immutable receipts. These are real valid control chains. */
    open_new(argv[1],"large-stage0");uint8_t result_bytes[HG_META_MAX_RESULT]={1};
    for(unsigned index=1;index<=4100;++index) {
        char request[32];int size=snprintf(request,sizeof(request),"large-%u",index);
        struct hg_meta_identity identity={"large-stage0",12,request,(size_t)size};struct hg_meta_txn *tx=NULL;
        assert(hg_meta_txn_begin((struct hg_meta_position){3,index},&identity,request,size,&tx)==HG_META_NEW);
        assert(!hg_meta_txn_set_result(tx,HG_META_OK,result_bytes,sizeof(result_bytes)));
        struct hg_meta_result result;assert(!hg_meta_txn_commit(&tx,&result));
    }
    hg_kv_shutdown();char largepath[1024];snprintf(largepath,sizeof(largepath),"%s/large-stage0",argv[1]);
    assert(!hg_kv_open_existing(largepath));assert(!hg_meta_store_open());assert(!hg_snapshot_validate_store(73));
    bytes=NULL;length=0;assert(hg_snapshot_export(73,group,(struct hg_meta_position){3,4101},&bytes,&length)==-E2BIG && !bytes);
    hg_kv_shutdown();
    puts("PASS valid >32 MiB Stage 0 receipt history reopens/validates while unchanged checkpoint cap refuses export");
    puts("PASS real RocksDB HGFS export/install, complete graph refusal before publication, sync write failures/reopen, live corruption checks and local physical isolation");return 0;
}
