/* Native real RocksDB transactions; packed build qualifies portable codecs only. */
#include "../hive_guard_fs_namespace.h"
#include "../hive_guard_fs_create.h"
#include "../hive_guard_fs_volume.h"
#include "../hive_guard_fs_txn_internal.h"
#include "../hive_guard_fs_read.h"
#include "../hive_guard_raft_codec.h"
#include "../hive_guard_kv_internal.h"
#include "../hive_guard_kv.h"
#include "../hive_guard_snapshot_store.h"
#include <assert.h>
#include <inttypes.h>
#include "../hive_guard_allocation.h"
#include <time.h>
#include <openssl/evp.h>
#define LINK_GOLDEN "484752430001003d0000004f000000000001000000017800000000000000490000000000000001000000000000000c0000000000000001000000000000000b00016c03ffffffffffffffff0000000000000001ffffffffffffffff3b9ac9ff"
#define RENAME_GOLDEN "484752430001003e0000006a000000000001000000017800000000000000490000000000000001000000000000000b0001610000000000000001000000000000000d0001620f000000000000000100000000000000020000000000000001000000000000000cffffffffffffffff800000000000000000000000"
#define RESULT_GOLDEN "48474e53000100000000000000000001000000000000000c00000000000000020000000000000000000000000000000200000000000000010100000000000000"
static uint64_t position_;static struct hg_meta_txn *active;static unsigned abort_phase,max_phase;static size_t gets_;
void __wrap_hg_fs_namespace_progress(unsigned phase)
{if(phase>max_phase)max_phase=phase;if(active && phase==abort_phase){abort_phase=0;assert(!hg_meta_txn_set_result(active,HG_FS_NS_CYCLE,NULL,0));}}
rocksdb_pinnableslice_t *__real_rocksdb_get_pinned(rocksdb_t *,const rocksdb_readoptions_t *,const char *,size_t,char **);
rocksdb_pinnableslice_t *__wrap_rocksdb_get_pinned(rocksdb_t *db,const rocksdb_readoptions_t *ro,const char *k,size_t n,char **e)
{++gets_;return __real_rocksdb_get_pinned(db,ro,k,n,e);}
static int run(struct RaftCmd *cmd,struct hg_meta_result *out)
{
    uint8_t *bytes;size_t n;assert(!hg_raft_command_encode(cmd,&bytes,&n));struct hg_meta_txn *tx=NULL;
    int rc=hg_mutation_begin(cmd,(struct hg_meta_position){1,++position_},bytes,n,&tx);free(bytes);if(rc<0)return rc;
    active=tx;if(rc==HG_META_NEW)rc=hg_mutation_stage(cmd,tx);else rc=0;active=NULL;
    if(rc){hg_meta_txn_abort(&tx);return rc;}return hg_meta_txn_commit(&tx,out);
}
static struct hg_meta_result apply(struct RaftCmd *cmd)
{struct hg_meta_result r;assert(!run(cmd,&r));return r;}
static struct hg_fs_namespace_result good(struct RaftCmd *cmd)
{struct hg_meta_result r=apply(cmd);struct hg_fs_namespace_result out;assert(!r.code && !hg_fs_namespace_result_decode(r.data,r.length,&out));return out;}
static struct hg_fs_oid oid(uint64_t id){return (struct hg_fs_oid){1,id};}
static struct hg_fs_name name(const char *text)
{struct hg_fs_name n={.length=strlen(text)};memcpy(n.bytes,text,n.length);return n;}
static struct RaftCmd link_request(const char *id,uint64_t target,uint64_t parent,const char *text)
{
    struct RaftCmd cmd={.op_type=HG_OP_FS_LINK};cmd.u.fs_link=(struct RaftFsLinkTxn){.cluster_id=73,.request_length=strlen(id),.target=oid(target),.parent=oid(parent),.name=name(text),.changed={3,4}};
    memcpy(cmd.u.fs_link.request,id,strlen(id));return cmd;
}
static struct RaftCmd rename_request(const char *id,uint64_t sp,const char *sn,uint64_t dp,const char *dn)
{
    struct RaftCmd cmd={.op_type=HG_OP_FS_RENAME};cmd.u.fs_rename=(struct RaftFsRenameTxn){.cluster_id=73,.request_length=strlen(id),.source_parent=oid(sp),.destination_parent=oid(dp),.source_name=name(sn),.destination_name=name(dn),.changed={5,6}};
    memcpy(cmd.u.fs_rename.request,id,strlen(id));return cmd;
}
static void boot(void)
{
    struct RaftCmd cmd={.op_type=HG_OP_FS_BOOTSTRAP};cmd.u.fs_volume=(struct RaftFsVolumeTxn){.cluster_id=73,.request_length=1,.request="b",.mode=0755,.created={1,2}};assert(!apply(&cmd).code);
}
static uint64_t create(const char *id,uint64_t parent,const char *text,uint8_t type)
{
    struct RaftCmd cmd={.op_type=type<=2?HG_OP_FS_CREATE_OBJECT:HG_OP_FS_CREATE_SPECIAL};struct RaftFsCreateTxn *c=type<=2?&cmd.u.fs_create:&cmd.u.fs_special.common;
    *c=(struct RaftFsCreateTxn){.cluster_id=73,.request_length=strlen(id),.parent=oid(parent),.name=name(text),.type=type,.mode=type==3?0777:0755,.created={1,2}};memcpy(c->request,id,strlen(id));
    if(type==3){cmd.u.fs_special.target_length=2;memcpy(cmd.u.fs_special.target,"/x",2);}if(type>=5){cmd.u.fs_special.device_major=UINT32_MAX;cmd.u.fs_special.device_minor=7;}
    struct hg_meta_result r=apply(&cmd);struct hg_fs_object_result result;assert(!r.code && !hg_fs_object_result_decode(r.data,r.length,&result));return result.oid.inode_id;
}
static struct hg_fs_record inode(uint64_t id)
{struct hg_fs_read_request q={.kind=HG_FS_READ_OBJECT,.cluster_id=73,.oid=oid(id)};struct hg_fs_read_result r;assert(!hg_fs_read_execute(&q,&r));return r.record;}
static int child(uint64_t parent,const char *text,struct hg_fs_read_result *r)
{struct hg_fs_read_request q={.kind=HG_FS_READ_CHILD,.cluster_id=73,.oid=oid(parent),.name=name(text)};return hg_fs_read_execute(&q,r);}
static void raw_batch(rocksdb_writebatch_t *batch,const struct hg_fs_record *r)
{
    uint8_t k[HG_FS_MAX_KEY],v[HG_FS_MAX_VALUE];size_t kn,vn;assert(!hg_fs_record_encode(r,k,sizeof(k),&kn,v,sizeof(v),&vn));rocksdb_writebatch_put(batch,(char *)k,kn,(char *)v,vn);
}
static void persist_batch(rocksdb_writebatch_t *b)
{rocksdb_t *db=hg_kv_metadata_lock();rocksdb_writeoptions_t *wo=rocksdb_writeoptions_create();char *error=NULL;rocksdb_write(db,wo,b,&error);assert(!error);rocksdb_writeoptions_destroy(wo);hg_kv_metadata_unlock();rocksdb_writebatch_destroy(b);}
static void raw(const struct hg_fs_record *r)
{rocksdb_writebatch_t *b=rocksdb_writebatch_create();raw_batch(b,r);persist_batch(b);}
static void edge(uint64_t parent,uint64_t id,const char *text,uint8_t type,uint64_t gen)
{struct hg_fs_record r={.kind=HG_FS_DENTRY,.u.entry={.parent=oid(parent),.child=oid(id),.name=name(text),.child_type=type,.generation=gen}};raw(&r);r.kind=HG_FS_ALIAS;raw(&r);}
static void golden(const uint8_t *bytes,size_t n,const char *text)
{assert(n==strlen(text)/2);for(size_t i=0;i<n;++i){unsigned v;assert(sscanf(text+2*i,"%2x",&v)==1 && bytes[i]==v);}}
static void codecs(void)
{
    struct RaftCmd l=link_request("x",12,11,"l");l.u.fs_link.conditions=3;l.u.fs_link.expected_target=UINT64_MAX;l.u.fs_link.expected_parent=1;l.u.fs_link.changed=(struct hg_fs_time){-1,999999999};
    struct RaftCmd r=rename_request("x",11,"a",13,"b");r.u.fs_rename.conditions=15;r.u.fs_rename.expected_source_parent=1;r.u.fs_rename.expected_destination_parent=2;r.u.fs_rename.expected_child=oid(12);r.u.fs_rename.expected_child_generation=UINT64_MAX;r.u.fs_rename.changed=(struct hg_fs_time){INT64_MIN,0};
    for(unsigned i=0;i<2;++i){struct RaftCmd input=i?r:l,out;uint8_t *bytes;size_t n;assert(!hg_raft_command_encode(&input,&bytes,&n));golden(bytes,n,i?RENAME_GOLDEN:LINK_GOLDEN);
        for(size_t j=0;j<n;++j)assert(hg_raft_command_decode(bytes,j,&out));
        assert(!hg_raft_command_decode(bytes,n,&out));
        uint8_t saved=bytes[17];bytes[17]=2;assert(hg_raft_command_decode(bytes,n,&out)==-EPROTONOSUPPORT);bytes[17]=saved;free(bytes);}
    l.u.fs_link.conditions=0;assert(!hg_fs_namespace_valid(&l,73));r.u.fs_rename.conditions=16;assert(!hg_fs_namespace_valid(&r,73));
    uint8_t bytes[64];for(size_t i=0;i<64;++i){unsigned x;assert(sscanf(RESULT_GOLDEN+2*i,"%2x",&x)==1);bytes[i]=x;}
    struct hg_fs_namespace_result result;assert(!hg_fs_namespace_result_decode(bytes,64,&result) && result.changed && !result.source_generation && result.relationship_generation==1);
    for(size_t i=0;i<64;++i)assert(hg_fs_namespace_result_decode(bytes,i,&result));
    bytes[63]=1;assert(hg_fs_namespace_result_decode(bytes,64,&result));
    puts("PASS independent link/rename/result golden BE vectors, native/packed values, every truncation and invalid presence/schema/result fields");
}
static void deep(const char *path)
{
    assert(!hg_kv_init(path) && !hg_meta_store_initialize());position_=0;boot();rocksdb_writebatch_t *batch=rocksdb_writebatch_create();
    struct hg_fs_record root=inode(11);root.u.inode.subdirectories=2;raw_batch(batch,&root);
    const uint64_t last=40012;
    for(uint64_t id=12;id<=last;++id) {
        uint64_t parent=id<=13?11:id-1;struct hg_fs_record r={.kind=HG_FS_INODE,.u.inode={.oid={1,id},.type=HG_FS_DIRECTORY,.content=HG_FS_CONTENT_NONE,.has_parent=true,.parent={1,parent},.mode=0755,.generation=1,.ordinary_links=1,.subdirectories=(id>12 && id<last)?1:0}};
        raw_batch(batch,&r);r=(struct hg_fs_record){.kind=HG_FS_DENTRY,.u.entry={.parent={1,parent},.child={1,id},.child_type=HG_FS_DIRECTORY,.generation=1,.name=name(id==12?"move":"d")}};
        raw_batch(batch,&r);r.kind=HG_FS_ALIAS;raw_batch(batch,&r);
    }
    uint8_t key[33],value[32];memcpy(key,"\0HGTX\1\4\0\30",9);struct hg_allocation_scope scope={HG_ALLOC_INODE,73,1};assert(!hg_allocation_name(&scope,key+9));
    memcpy(value,"HGCT\0\1\0\0",8);for(unsigned i=0;i<8;++i){value[8+i]=UINT64_C(12)>>(56-8*i);value[16+i]=0xff;value[24+i]=last>>(56-8*i);}rocksdb_writebatch_put(batch,(char *)key,33,(char *)value,32);persist_batch(batch);
    assert(!hg_snapshot_validate_store(73));struct RaftCmd cmd=rename_request("deep",11,"move",last,"moved");gets_=0;clock_t start=clock();struct hg_fs_namespace_result r=good(&cmd);double elapsed=(double)(clock()-start)/CLOCKS_PER_SEC;
    assert(r.changed && gets_>=40001 && gets_<=40001+20);printf("PASS 40000-directory ancestry: %zu point reads, %.3f CPU seconds; constant-memory Brent traversal; plan=%zu bytes\n",gets_,elapsed,sizeof(struct hg_fs_namespace_plan));
    assert(inode(12).u.inode.parent.inode_id==last && !hg_snapshot_validate_store(73));hg_kv_shutdown();
}
int main(int argc,char **argv)
{
    assert(argc==2);codecs();
#ifdef HG_NAMESPACE_CODEC_ONLY
    puts("PASS pure packed namespace codecs; no database opened");return 0;
#endif
    assert(!hg_kv_init(argv[1]) && !hg_meta_store_initialize());boot();assert(create("f",11,"f",1)==12);assert(create("a",11,"a",2)==13);assert(create("b",11,"b",2)==14);
    struct RaftCmd cmd=link_request("link",12,13,"alias");gets_=0;struct hg_fs_namespace_result result=good(&cmd);assert(gets_<=13 && result.generation==2 && result.destination_generation==2 && !result.source_generation);
    assert(inode(12).u.inode.ordinary_links==2 && inode(12).u.inode.mtime.seconds==1 && inode(12).u.inode.ctime.seconds==3);
    assert(apply(&cmd).replayed && inode(12).u.inode.generation==2);cmd.u.fs_link.name=name("other");assert(apply(&cmd).code==HG_META_REQUEST_REUSED);
    cmd=link_request("exists",12,13,"alias");assert(apply(&cmd).code==HG_FS_NAME_EXISTS);cmd=link_request("dir",13,11,"bad");assert(apply(&cmd).code==HG_FS_NS_DIRECTORY_LINK);cmd=link_request("root",11,13,"bad");assert(apply(&cmd).code==HG_FS_NS_ROOT);
    cmd=link_request("missing",99,11,"bad");assert(apply(&cmd).code==HG_FS_TARGET_MISSING);cmd=link_request("parent",12,99,"bad");assert(apply(&cmd).code==HG_FS_PARENT_MISSING);
    cmd=link_request("not-dir",12,12,"bad");assert(apply(&cmd).code==HG_FS_PARENT_NOT_DIRECTORY);cmd=link_request("foreign",12,11,"bad");cmd.u.fs_link.parent.origin_volume_id=2;assert(apply(&cmd).code==HG_FS_NS_CROSS_ORIGIN);
    cmd=rename_request("noop",11,"f",13,"alias");result=good(&cmd);assert(!result.changed && inode(12).u.inode.generation==2);
    cmd=rename_request("conditions",11,"f",11,"f");cmd.u.fs_rename.conditions=3;cmd.u.fs_rename.expected_source_parent=4;cmd.u.fs_rename.expected_destination_parent=5;assert(apply(&cmd).code==HG_FS_PARENT_STALE);
    cmd=rename_request("missing-source",11,"absent",13,"x");assert(apply(&cmd).code==HG_FS_NS_SOURCE_MISSING);
    cmd=rename_request("identity",11,"f",14,"m");cmd.u.fs_rename.conditions=4;cmd.u.fs_rename.expected_child=oid(99);assert(apply(&cmd).code==HG_FS_NS_CHILD_CHANGED);
    struct hg_fs_record before=inode(12),root=inode(11),dest=inode(14);
    for(unsigned phase=1;phase<=7;++phase){char id[32];snprintf(id,sizeof(id),"rollback-%u",phase);cmd=rename_request(id,11,"f",14,"m");abort_phase=phase;max_phase=0;
        assert(apply(&cmd).code==HG_FS_NS_CYCLE && max_phase==phase);struct hg_fs_read_result q;assert(!child(11,"f",&q) && child(14,"m",&q)==-ENOENT);
        assert(inode(12).u.inode.generation==before.u.inode.generation && inode(11).u.inode.generation==root.u.inode.generation && inode(14).u.inode.generation==dest.u.inode.generation);}
    cmd=rename_request("rename",11,"f",14,"m");gets_=0;result=good(&cmd);assert(gets_<=19 && result.changed && result.relationship_generation==2 && inode(12).u.inode.ordinary_links==2);struct hg_fs_read_result q;assert(child(11,"f",&q)==-ENOENT && !child(14,"m",&q));
    cmd=rename_request("return",14,"m",11,"f");result=good(&cmd);assert(result.relationship_generation==3);assert(!child(11,"f",&q) && q.dentry.generation==3);
    /* Local-only boundary fixtures; restore before final graph/reopen. */
    before=inode(12);struct hg_fs_record full=before;full.u.inode.ordinary_links=UINT64_MAX;raw(&full);cmd=link_request("links-full",12,14,"n");assert(apply(&cmd).code==HG_FS_NS_LINKS_EXHAUSTED);raw(&before);
    full=before;full.u.inode.generation=UINT64_MAX;raw(&full);cmd=link_request("gen-full",12,14,"n");assert(apply(&cmd).code==HG_FS_GENERATION_EXHAUSTED);cmd=rename_request("noop-full",11,"f",13,"alias");assert(!good(&cmd).changed);raw(&before);
    edge(11,12,"f",1,UINT64_MAX);cmd=rename_request("rel-full-noop",11,"f",11,"f");assert(!good(&cmd).changed);cmd=rename_request("rel-full",11,"f",14,"n");assert(apply(&cmd).code==HG_FS_NS_REL_EXHAUSTED);edge(11,12,"f",1,3);
    root=inode(11);full=root;full.u.inode.generation=UINT64_MAX;raw(&full);cmd=rename_request("parent-full-noop",11,"f",11,"f");assert(!good(&cmd).changed);cmd=rename_request("parent-full",11,"f",14,"n");assert(apply(&cmd).code==HG_FS_GENERATION_EXHAUSTED);raw(&root);
    edge(13,11,"root-fixture",HG_FS_DIRECTORY,1);cmd=rename_request("root-source",13,"root-fixture",14,"root");assert(apply(&cmd).code==HG_FS_NS_ROOT);
    rocksdb_writebatch_t *erase=rocksdb_writebatch_create();
    for(unsigned kind=HG_FS_DENTRY;kind<=HG_FS_ALIAS;++kind) { /* Only the paired edge families are erased in this test fixture. */
        if(kind!=HG_FS_DENTRY && kind!=HG_FS_ALIAS)continue;
        struct hg_fs_record record={.kind=kind,.u.entry={.parent={1,13},.child={1,11},.child_type=HG_FS_DIRECTORY,.generation=1,.name=name("root-fixture")}};
        uint8_t k[HG_FS_MAX_KEY],v[HG_FS_MAX_VALUE];size_t kn,vn;assert(!hg_fs_record_encode(&record,k,sizeof(k),&kn,v,sizeof(v),&vn));rocksdb_writebatch_delete(erase,(char *)k,kn);
    }
    persist_batch(erase);
    uint64_t nested=create("nested",13,"sub",2);assert(nested==15);cmd=rename_request("cycle",11,"a",15,"a");assert(apply(&cmd).code==HG_FS_NS_CYCLE);
    struct hg_fs_record a=inode(13),b=inode(14);full=b;full.u.inode.parent=oid(15);raw(&full);struct hg_fs_record n=inode(15),n_bad=n;n_bad.u.inode.parent=oid(14);raw(&n_bad);
    cmd=rename_request("corrupt-cycle",11,"a",14,"a");struct hg_meta_result rr;assert(run(&cmd,&rr)==-EUCLEAN);raw(&b);raw(&n);
    full=a;full.u.inode.parent=oid(14);raw(&full);cmd=rename_request("bad-canonical",11,"a",14,"a");assert(run(&cmd,&rr)==-EUCLEAN);raw(&a);
    full=b;full.u.inode.parent=oid(99);raw(&full);cmd=rename_request("missing-ancestor",11,"a",14,"a");assert(run(&cmd,&rr)==-EUCLEAN);raw(&b);
    full=root;full.u.inode.subdirectories=0;raw(&full);cmd=rename_request("underflow",11,"a",14,"a");assert(run(&cmd,&rr)==-EUCLEAN);raw(&root);
    full=b;full.u.inode.subdirectories=UINT64_MAX;raw(&full);cmd=rename_request("subdir-full",11,"a",14,"a");assert(apply(&cmd).code==HG_FS_SUBDIRECTORIES_EXHAUSTED);raw(&b);
    cmd=rename_request("move-dir",11,"a",14,"moved-a");result=good(&cmd);assert(inode(13).u.inode.parent.inode_id==14 && inode(13).u.inode.subdirectories==a.u.inode.subdirectories && inode(15).u.inode.parent.inode_id==13);
    assert(!hg_snapshot_validate_store(73));hg_kv_shutdown();assert(!hg_kv_open_existing(argv[1]) && !hg_meta_store_open() && !hg_snapshot_validate_store(73));assert(inode(12).u.inode.ordinary_links==2);hg_kv_shutdown();
    char path[1024];snprintf(path,sizeof(path),"%s-deep",argv[1]);deep(path);
    puts("PASS real RocksDB link/rename/noops/aliases/counts/rollback at all seven stages/overflow/corrupt ancestry/reopen");return 0;
}
