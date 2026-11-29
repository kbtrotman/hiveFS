/* Real RocksDB/codec fixtures. No ordinary namespace writer is implemented. */
#include "fs_graph_fixture.h"
#include "hive_guard_fs_read.h"
#include "hive_guard_fs_read_control.h"
#include "hive_guard_kv.h"
#include "hive_guard_kv_internal.h"
#include <errno.h>
#include <openssl/evp.h>
static unsigned gets,nexts,snapshots,releases;static int fail_read;static bool hook;
static struct fixture *active;
static void write_fixture(struct fixture *f)
{
    rocksdb_t *db=hg_kv_metadata_lock();rocksdb_writebatch_t *batch=rocksdb_writebatch_create();
    for(size_t i=0;i<f->n;++i)rocksdb_writebatch_put(batch,(char *)f->owned[i].key,f->owned[i].kn,(char *)f->owned[i].value,f->owned[i].vn);
    rocksdb_writeoptions_t *wo=rocksdb_writeoptions_create();rocksdb_writeoptions_set_sync(wo,1);char *error=NULL;
    rocksdb_write(db,wo,batch,&error);assert(!error);rocksdb_writeoptions_destroy(wo);rocksdb_writebatch_destroy(batch);hg_kv_metadata_unlock();
}
rocksdb_pinnableslice_t *__real_rocksdb_get_pinned(rocksdb_t *,const rocksdb_readoptions_t *,const char *,size_t,char **);
rocksdb_pinnableslice_t *__wrap_rocksdb_get_pinned(rocksdb_t *db,const rocksdb_readoptions_t *ro,const char *key,size_t n,char **error)
{
    ++gets;if(fail_read){*error=strdup("injected read storage error");return NULL;}
    rocksdb_pinnableslice_t *value=__real_rocksdb_get_pinned(db,ro,key,n,error);
    if(hook) {
        hook=false;size_t child=fixture_find(active,HG_FS_INODE,1,13,NULL);struct hg_fs_record r=fixture_read(active,child);
        r.u.inode.generation=2;r.u.inode.uid=222;fixture_replace(active,child,r);
        for(unsigned k=0;k<2;++k){size_t e=fixture_find(active,k?HG_FS_ALIAS:HG_FS_DENTRY,1,13,"a");r=fixture_read(active,e);r.u.entry.generation=2;fixture_replace(active,e,r);}
        write_fixture(active);
    }
    return value;
}
void __real_rocksdb_iter_next(rocksdb_iterator_t *);
void __wrap_rocksdb_iter_next(rocksdb_iterator_t *it){++nexts;__real_rocksdb_iter_next(it);}
const rocksdb_snapshot_t *__real_rocksdb_create_snapshot(rocksdb_t *);
const rocksdb_snapshot_t *__wrap_rocksdb_create_snapshot(rocksdb_t *db){++snapshots;return __real_rocksdb_create_snapshot(db);}
void __real_rocksdb_release_snapshot(rocksdb_t *,const rocksdb_snapshot_t *);
void __wrap_rocksdb_release_snapshot(rocksdb_t *db,const rocksdb_snapshot_t *s){++releases;__real_rocksdb_release_snapshot(db,s);}
static struct hg_fs_read_request query(enum hg_fs_read_kind kind,uint64_t volume,uint64_t inode)
{
    struct hg_fs_read_request q={.kind=kind,.cluster_id=73,.volume_id=volume,.oid={volume,inode},.limit=8,.byte_limit=2048};q.context[0]=17;return q;
}
static struct hg_fs_read_result read_ok(struct hg_fs_read_request *q,unsigned expected_gets)
{
    struct hg_fs_read_result r;gets=nexts=0;unsigned before=snapshots;
    assert(!hg_fs_read_execute(q,&r));assert(gets==expected_gets && snapshots==before+1 && snapshots==releases);
    if(q->kind!=HG_FS_READ_PAGE)assert(nexts==0);
    return r;
}
static void bad(struct hg_fs_read_request *q,int expected)
{
    struct hg_fs_read_result r,saved;memset(&r,0xa5,sizeof(r));saved=r;int rc=hg_fs_read_execute(q,&r);
    if(rc!=expected){fprintf(stderr,"read kind %d expected %d got %d\n",q->kind,expected,rc);abort();}
    assert(!memcmp(&r,&saved,sizeof(r)) && snapshots==releases);
}
static void seal(struct hg_fs_read_request *q)
{unsigned size;assert(EVP_Digest(q->cursor,q->cursor_length-32,q->cursor+q->cursor_length-32,&size,EVP_sha256(),NULL) && size==32);}
static void remove_key(struct fixture *f,size_t i)
{
    rocksdb_t *db=hg_kv_metadata_lock();rocksdb_writeoptions_t *wo=rocksdb_writeoptions_create();char *error=NULL;
    rocksdb_delete(db,wo,(char *)f->owned[i].key,f->owned[i].kn,&error);assert(!error);rocksdb_writeoptions_destroy(wo);hg_kv_metadata_unlock();
}
int main(int argc,char **argv)
{
    assert(argc==2);assert(!hg_kv_init(argv[1]) && !hg_meta_store_initialize());
    struct hg_fs_read_request q=query(HG_FS_READ_ANCHOR,0,0);bad(&q,-ENODATA);
    q=query(HG_FS_READ_OBJECT,1,11);bad(&q,-ENOENT);q.oid.inode_id=10;bad(&q,-EINVAL);
    struct fixture f;fixture_base(&f);active=&f;
    char maximum[256];memset(maximum,255,255);maximum[255]=0;
    fixture_edge(&f,1,11,13,HG_FS_REGULAR,"Z");fixture_edge(&f,1,11,13,HG_FS_REGULAR,maximum);
    size_t i=fixture_find(&f,HG_FS_INODE,1,13,NULL);struct hg_fs_record record=fixture_read(&f,i);record.u.inode.ordinary_links+=2;fixture_replace(&f,i,record);write_fixture(&f);
    q=query(HG_FS_READ_OBJECT,2,11);struct hg_fs_read_result r=read_ok(&q,1);assert(r.record.u.inode.oid.origin_volume_id==2);
    q=query(HG_FS_READ_OBJECT,1,13);r=read_ok(&q,1);assert(r.record.u.inode.oid.origin_volume_id==1);
    q=query(HG_FS_READ_OBJECT,2,13);r=read_ok(&q,1);assert(r.record.u.inode.oid.origin_volume_id==2);
    q=query(HG_FS_READ_VOLUME,2,0);r=read_ok(&q,2);assert(r.record.u.volume.root.origin_volume_id==2);
    q.volume_id=3;bad(&q,-ENOENT);q.volume_id=0;bad(&q,-EINVAL);
    q=query(HG_FS_READ_ANCHOR,0,0);r=read_ok(&q,3);assert(r.record.u.anchor.root.origin_volume_id==1);
    q=query(HG_FS_READ_CHILD,1,11);q.name.length=1;q.name.bytes[0]='a';r=read_ok(&q,3);assert(r.record.u.inode.oid.inode_id==13);
    hook=true;r=read_ok(&q,3);assert(r.dentry.generation==1 && r.record.u.inode.generation==1 && r.record.u.inode.uid==0);
    r=read_ok(&q,3);assert(r.dentry.generation==2 && r.record.u.inode.generation==2 && r.record.u.inode.uid==222);
    q.oid.inode_id=13;bad(&q,-ENOTDIR);q.oid.inode_id=11;q.name.bytes[0]='x';bad(&q,-ENOENT);
    q.name.bytes[0]='.';bad(&q,-EINVAL);q.name.bytes[0]='/';bad(&q,-EINVAL);q.name.bytes[0]=0;bad(&q,-EINVAL);
    q.name.length=255;memcpy(q.name.bytes,maximum,255);r=read_ok(&q,3);assert(r.dentry.name.length==255);
    q=query(HG_FS_READ_PAGE,2,11);r=read_ok(&q,1);assert(r.count==1 && !r.more && r.entries[0].child.origin_volume_id==2);
    q=query(HG_FS_READ_PAGE,1,13);bad(&q,-ENOTDIR);
    q=query(HG_FS_READ_PAGE,1,11);q.limit=2;r=read_ok(&q,1);assert(r.count==2 && r.more && r.entries[0].name.bytes[0]=='Z' && r.entries[1].name.bytes[0]=='a');
    struct hg_fs_read_request resume=q;resume.cursor_length=r.cursor_length;memcpy(resume.cursor,r.cursor,r.cursor_length);
    r=read_ok(&resume,1);assert(r.count==2 && !r.more && r.entries[0].child.inode_id==12 && r.entries[1].name.length==255 && !r.cursor_length);
    q.byte_limit=640;q.limit=8;r=read_ok(&q,1);assert(r.more && r.count==3 && r.entries_bytes<=640);
    q.cursor_length=r.cursor_length;memcpy(q.cursor,r.cursor,r.cursor_length);r=read_ok(&q,1);assert(r.count==1 && r.entries[0].name.length==255 && !r.more);
    char response[HG_FS_READ_RESPONSE];assert(!hg_fs_read_response(&q,&r,response) && strlen(response)<HG_FS_READ_RESPONSE);
    q=resume;q.extended=true;bad(&q,-EOPNOTSUPP);q=resume;q.byte_limit=639;bad(&q,-E2BIG);q=resume;q.limit=9;bad(&q,-E2BIG);
    for(size_t n=1;n<resume.cursor_length;++n){q=resume;q.cursor_length=n;bad(&q,-EBADMSG);}
    q=resume;q.cursor_length=HG_FS_READ_CURSOR_MAX+1;bad(&q,-EBADMSG);
    q=resume;q.cursor[4]=1;bad(&q,-EPROTONOSUPPORT);
    q=resume;q.cursor[6]=1;bad(&q,-EBADMSG);
    q=resume;q.cursor[q.cursor_length-1]^=1;bad(&q,-EBADMSG);
    q=resume;q.oid.origin_volume_id=2;bad(&q,-EXDEV);
    q=resume;q.cluster_id=74;bad(&q,-EXDEV);
    q=resume;q.context[0]^=1;bad(&q,-EXDEV);
    q=resume;q.cursor[39]=2;seal(&q);bad(&q,-ESTALE);
    i=fixture_find(&f,HG_FS_INODE,1,11,NULL);record=fixture_read(&f,i);record.u.inode.generation=2;fixture_replace(&f,i,record);write_fixture(&f);
    q=resume;bad(&q,-ESTALE);record.u.inode.generation=1;fixture_replace(&f,i,record);write_fixture(&f);
    struct hg_fs_basic_entry maximum_entry={.child={UINT64_MAX,UINT64_MAX},.type=HG_FS_DIRECTORY};
    maximum_entry.name.length=255;memset(maximum_entry.name.bytes,255,255);char max_json[HG_FS_READ_ENTRY_JSON];
    assert(hg_fs_read_entry_json(&maximum_entry,max_json,sizeof(max_json))==616);
    size_t entry_index=fixture_find(&f,HG_FS_DENTRY,1,13,"a");record=fixture_read(&f,entry_index);record.u.entry.child_type=HG_FS_DIRECTORY;fixture_replace(&f,entry_index,record);write_fixture(&f);
    q=query(HG_FS_READ_CHILD,1,11);q.name.length=1;q.name.bytes[0]='a';bad(&q,-EUCLEAN);
    record.u.entry.child_type=HG_FS_REGULAR;fixture_replace(&f,entry_index,record);write_fixture(&f);
    remove_key(&f,fixture_find(&f,HG_FS_INODE,2,11,NULL));q=query(HG_FS_READ_VOLUME,2,0);bad(&q,-EUCLEAN);write_fixture(&f);
    q=query(HG_FS_READ_OBJECT,1,13);fail_read=1;bad(&q,-EIO);fail_read=0;
    size_t child=fixture_find(&f,HG_FS_INODE,1,13,NULL);remove_key(&f,child);
    q=query(HG_FS_READ_CHILD,1,11);q.name.length=1;q.name.bytes[0]='a';bad(&q,-EUCLEAN);write_fixture(&f);
    i=fixture_find(&f,HG_FS_INODE,1,13,NULL);f.owned[i].value[5]=99;write_fixture(&f);q=query(HG_FS_READ_OBJECT,1,13);bad(&q,-EUCLEAN);f.owned[i].value[5]=1;write_fixture(&f);
    remove_key(&f,fixture_find(&f,HG_FS_ANCHOR,0,0,NULL));q=query(HG_FS_READ_ANCHOR,0,0);bad(&q,-EUCLEAN);write_fixture(&f);
    fixture_close(&f);hg_kv_shutdown();
    char scale[1024];snprintf(scale,sizeof(scale),"%s-scale",argv[1]);assert(!hg_kv_init(scale) && !hg_meta_store_initialize());
    const unsigned total=10000;fixture_init(&f,2*total+6);fixture_counter(&f,HG_ALLOC_VOLUME,0,1);fixture_counter(&f,HG_ALLOC_INODE,1,100);fixture_volume(&f,1,0);
    fixture_add(&f,(struct hg_fs_record){.kind=HG_FS_ANCHOR,.u.anchor={73,{1,11},1}});fixture_add(&f,fixture_inode(1,13,HG_FS_REGULAR,0,total,0));
    for(unsigned j=0;j<total;++j){char name[32];snprintf(name,sizeof(name),"entry-%08u",j);fixture_edge(&f,1,11,13,HG_FS_REGULAR,name);}write_fixture(&f);
    q=query(HG_FS_READ_PAGE,1,11);unsigned seen=0,pages=0;
    do {r=read_ok(&q,1);assert(nexts<=9 && r.count<=8 && r.entries_bytes<=2048);
        for(size_t j=0;j<r.count;++j){char expected[32];snprintf(expected,sizeof(expected),"entry-%08u",seen++);assert(r.entries[j].name.length==strlen(expected) && !memcmp(r.entries[j].name.bytes,expected,strlen(expected)));}
        q.cursor_length=r.cursor_length;memcpy(q.cursor,r.cursor,r.cursor_length);++pages;
    } while(r.more);
    assert(seen==total && pages==1250);fixture_close(&f);hg_kv_shutdown();
    puts("PASS real RocksDB typed/global/anchor/child reads; same-view multi-record consistency, raw names, cursor context/generation/bounds and corruption/storage distinctions");
    puts("PASS 10000-entry directory: 1250 bounded pages, <=9 iterator advances/page and exactly one inode get/page; no target inode fetch, full scan, sort or retained snapshot");return 0;
}
