#include "../hive_guard_fs_volume.h"
#include "../hive_guard_fs_txn_internal.h"
#include "../hive_guard_raft_codec.h"
#include "../hive_guard_allocation.h"
#include "../hive_guard_snapshot_store.h"
#include "../hive_guard_fs_graph.h"
#include "../hive_guard_kv.h"
#include <assert.h>
#include <errno.h>
static unsigned index_;
static struct RaftCmd command(bool bootstrap,const char *id)
{
    struct RaftCmd c={.op_type=bootstrap?HG_OP_FS_BOOTSTRAP:HG_OP_FS_CREATE_VOLUME};
    struct RaftFsVolumeTxn *t=&c.u.fs_volume;t->cluster_id=73;t->request_length=strlen(id);memcpy(t->request,id,t->request_length);
    t->mode=0755;t->uid=UINT32_MAX;t->gid=32;t->created=(struct hg_fs_time){INT64_MIN,999999999};return c;
}
static struct hg_meta_result apply(struct RaftCmd *c)
{
    uint8_t *bytes=NULL;size_t length=0;assert(!hg_raft_command_encode(c,&bytes,&length));
    struct hg_meta_txn *tx=NULL;int rc=hg_mutation_begin(c,(struct hg_meta_position){1,++index_},bytes,length,&tx);
    assert(rc>=0);if(rc==HG_META_NEW)assert(!hg_mutation_stage(c,tx));
    struct hg_meta_result result;assert(!hg_meta_txn_commit(&tx,&result));free(bytes);return result;
}
static struct hg_fs_volume_result success(struct RaftCmd *c)
{struct hg_meta_result result=apply(c);assert(!result.code);struct hg_fs_volume_result r;assert(!hg_fs_volume_result_decode(result.data,result.length,&r));return r;}
static void reserve(uint64_t count)
{
    char id[32];snprintf(id,sizeof(id),"reserve-%u",index_);
    struct hg_meta_identity identity={"test",4,id,strlen(id)};struct hg_meta_txn *tx=NULL;
    assert(hg_meta_txn_begin((struct hg_meta_position){1,++index_},&identity,id,strlen(id),&tx)==HG_META_NEW);
    struct hg_allocation_scope scope={HG_ALLOC_VOLUME,73,0};struct hg_allocation_range range;
    assert(!hg_allocation_reserve(tx,&scope,count,&range));struct hg_meta_result r;assert(!hg_meta_txn_commit(&tx,&r));
}
static void graph(size_t volumes,uint64_t root_volume)
{
    uint8_t zero[32]={0},*bytes=NULL;size_t length=0;struct hg_snapshot_view view={0};
    assert(!hg_snapshot_export(73,zero,(struct hg_meta_position){1,index_+10},&bytes,&length));
    assert(!hg_snapshot_decode(bytes,length,73,zero,&view));struct hg_fs_graph_info info;
    assert(!hg_fs_graph_validate(view.records,view.count,73,&info));
    assert(info.initialized==(volumes!=0) && info.volumes==volumes && info.inodes==volumes && !info.aliases && !info.dentries);
    size_t counters=0;
    for(size_t i=0;i<view.count;++i) {
        const struct hg_snapshot_record *s=&view.records[i];struct hg_fs_record r;
        if(s->key_length==33 && !memcmp(s->key,"\0HGTX\1\4",7))++counters;
        if(hg_fs_record_decode(s->key,s->key_length,s->value,s->length,&r))continue;
        if(r.kind==HG_FS_ANCHOR)assert(r.u.anchor.root.origin_volume_id==root_volume && r.u.anchor.generation==1);
        if(r.kind==HG_FS_INODE){assert(r.u.inode.oid.inode_id==11 && r.u.inode.generation==1 && r.u.inode.mode==0755 &&
            r.u.inode.uid==UINT32_MAX && r.u.inode.gid==32 && r.u.inode.atime.seconds==INT64_MIN && r.u.inode.mtime.nanoseconds==999999999 &&
            !r.u.inode.ordinary_links && !r.u.inode.subdirectories && hg_fs_oid_equal(r.u.inode.parent,r.u.inode.oid));}
    }
    assert(counters==(index_>1?1u:0u)); /* one volume counter, never an inode counter */
    hg_snapshot_view_close(&view);free(bytes);
}
int main(int argc,char **argv)
{
    assert(argc==2);assert(!hg_kv_init(argv[1]) && !hg_meta_store_initialize());
    struct RaftCmd create=command(false,"early");assert(apply(&create).code==HG_FS_NOT_INITIALIZED);graph(0,0);
    reserve(9);struct RaftCmd boot=command(true,"bootstrap");struct hg_fs_volume_result first=success(&boot);
    assert(first.volume_id==10 && first.root.origin_volume_id==10 && first.root.inode_id==11);graph(1,10);
    struct hg_meta_result again=apply(&boot);assert(again.replayed && again.original_position.index==3);
    boot.u.fs_volume.mode=0700;assert(apply(&boot).code==HG_META_REQUEST_REUSED);
    struct RaftCmd second_boot=command(true,"another");assert(apply(&second_boot).code==HG_FS_ALREADY_INITIALIZED);
    create=command(false,"second");assert(success(&create).volume_id==11);graph(2,10);
    create=command(false,"bootstrap");assert(apply(&create).code==HG_META_REQUEST_REUSED);graph(2,10);
    /* Stage a real allocation then a typed absence conflict. Complete batch must
     * discard the reservation; do not construct a corrupt persistent namespace. */
    struct hg_meta_identity id={"rollback",8,"request",7};struct hg_meta_txn *tx=NULL;
    assert(hg_meta_txn_begin((struct hg_meta_position){1,++index_},&id,"rollback",8,&tx)==HG_META_NEW);
    struct hg_allocation_scope scope={HG_ALLOC_VOLUME,73,0};struct hg_allocation_range range;assert(!hg_allocation_reserve(tx,&scope,1,&range));
    struct hg_fs_record provisional={.kind=HG_FS_VOLUME,.u.volume={range.first,{range.first,11},1}};
    assert(!hg_meta_txn_fs_create(tx,&provisional));
    struct hg_fs_key root_key={.kind=HG_FS_INODE,.u.inode={10,11}};struct hg_fs_record existing;
    assert(!hg_meta_txn_fs_get(tx,&root_key,&existing));
    assert(hg_meta_txn_fs_create(tx,&existing)==1);struct hg_meta_result conflict;assert(!hg_meta_txn_commit(&tx,&conflict) && conflict.code==HG_META_EXPECT_ABSENT);
    create=command(false,"after-conflict");assert(success(&create).volume_id==12);graph(3,10);
    reserve(UINT64_MAX-12);create=command(false,"exhausted");assert(apply(&create).code==HG_META_COUNTER_EXHAUSTED);graph(3,10);
    hg_kv_shutdown();assert(!hg_kv_open_existing(argv[1]) && !hg_meta_store_open() && !hg_snapshot_validate_store(73));
    again=apply(&create);assert(again.replayed && again.code==HG_META_COUNTER_EXHAUSTED);
    struct RaftCmd valid=command(true,"codec");uint8_t *wire;size_t n;assert(!hg_raft_command_encode(&valid,&wire,&n));
    assert(n==16+38+5 && wire[16]==0 && wire[17]==1 && wire[20]==0 && wire[21]==5);
    for(size_t k=0;k<n;++k){struct RaftCmd out;memset(&out,0xa5,sizeof(out));struct RaftCmd saved=out;assert(hg_raft_command_decode(wire,k,&out)<0 && !memcmp(&out,&saved,sizeof(out)));}
    struct RaftCmd out;wire[17]=2;assert(hg_raft_command_decode(wire,n,&out)==-EPROTONOSUPPORT);wire[17]=1;
    wire[19]=1;assert(hg_raft_command_decode(wire,n,&out)<0);wire[19]=0;free(wire);
    valid.u.fs_volume.mode=0100755;assert(hg_raft_command_encode(&valid,&wire,&n)<0);
    valid=command(true,"x");valid.u.fs_volume.cluster_id=1;valid.u.fs_volume.uid=1;valid.u.fs_volume.gid=2;
    valid.u.fs_volume.created=(struct hg_fs_time){-1,3};
    assert(!hg_raft_command_encode(&valid,&wire,&n));
    const uint8_t golden[]={ 'H','G','R','C',0,1,0,56,0,0,0,39,0,0,0,0,
        0,1,0,0,0,1,'x',0,0,0,0,0,0,0,1,0,0,1,237,0,0,0,1,0,0,0,2,
        255,255,255,255,255,255,255,255,0,0,0,3 };
    assert(n==sizeof(golden) && !memcmp(wire,golden,n));free(wire);
    valid.u.fs_volume.request_length=129;assert(hg_raft_command_encode(&valid,&wire,&n)<0);
    uint8_t result[32]={'H','G','V','R',0,1,0,0};struct hg_fs_volume_result r;
    for(size_t k=0;k<=32;++k)assert(hg_fs_volume_result_decode(result,k,&r)<0);
    hg_kv_shutdown();puts("PASS real RocksDB atomic bootstrap/independent roots, exact attributes, allocation gaps/exhaustion, rollback, retry/conflicts, reopen, codec/result validation and no ordinary inode counter");return 0;
}
