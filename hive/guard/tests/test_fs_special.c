/* New types/attribute transactions: real isolated RocksDB; explicit unit positions. */
#include "../hive_guard_fs_create.h"
#include "../hive_guard_fs_volume.h"
#include "../hive_guard_fs_txn_internal.h"
#include "../hive_guard_fs_read.h"
#include "../hive_guard_raft_codec.h"
#include "../hive_guard_snapshot_store.h"
#include "../hive_guard_kv_internal.h"
#include "../hive_guard_kv.h"
#include <assert.h>
#include <stdio.h>
#include <openssl/evp.h>
#define SPECIAL_GOLDEN "484752430001003b00000048000000000001000000017800000000000000490000000000000001000000000000000b03000000000000000000000178000001ff000000000000000000000000000000010000000200022f78"
#define ATTR_GOLDEN "484752430001003c0000005c000000000001000000017800000000000000490000000000000001000000000000000c0000001f000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000300000004"
static const char *RECORD_GOLDEN[]={"484746520001020000000000000000680000000000000001000000000000000c03020000000001ff0000000000000000000000000000000100000000000000020000000000000001000000000000000000000000000000010000000200000000000000010000000200000000000000010000000200022f78","484746520001020000000000000000640000000000000001000000000000000c04000000000001a400000000000000000000000000000001000000000000000000000000000000010000000000000000000000000000000100000002000000000000000100000002000000000000000100000002","4847465200010200000000000000006c0000000000000001000000000000000c05000000000001a400000000000000000000000000000001000000000000000000000000000000010000000000000000000000000000000100000002000000000000000100000002000000000000000100000002ffffffff00000000","4847465200010200000000000000006c0000000000000001000000000000000c06000000000001a400000000000000000000000000000001000000000000000000000000000000010000000000000000000000000000000100000002000000000000000100000002000000000000000100000002ffffffff00000000"};
static uint64_t index_;
static struct hg_meta_result apply(struct RaftCmd *cmd)
{
    uint8_t *bytes;size_t n;assert(!hg_raft_command_encode(cmd,&bytes,&n));struct hg_meta_txn *tx=NULL;
    int rc=hg_mutation_begin(cmd,(struct hg_meta_position){1,++index_},bytes,n,&tx);assert(rc>=0);
    if(rc==HG_META_NEW)assert(!hg_mutation_stage(cmd,tx));
    struct hg_meta_result r;assert(!hg_meta_txn_commit(&tx,&r));free(bytes);return r;
}
static struct hg_fs_inode inode(uint64_t v,uint64_t id)
{
    struct hg_fs_read_request q={.kind=HG_FS_READ_OBJECT,.cluster_id=73,.oid={v,id}};struct hg_fs_read_result r;
    assert(!hg_fs_read_execute(&q,&r));return r.record.u.inode;
}
static void raw(struct hg_fs_record *r,bool erase)
{
    uint8_t k[HG_FS_MAX_KEY],v[HG_FS_MAX_VALUE];size_t kn,vn;assert(!hg_fs_record_encode(r,k,sizeof(k),&kn,v,sizeof(v),&vn));
    rocksdb_t *db=hg_kv_metadata_lock();rocksdb_writeoptions_t *wo=rocksdb_writeoptions_create();char *error=NULL;
    if(erase)rocksdb_delete(db,wo,(char *)k,kn,&error);else rocksdb_put(db,wo,(char *)k,kn,(char *)v,vn,&error);
    assert(!error);rocksdb_writeoptions_destroy(wo);hg_kv_metadata_unlock();
}
static struct RaftCmd create(const char *id,uint8_t type)
{
    struct RaftCmd cmd={.op_type=HG_OP_FS_CREATE_SPECIAL};struct RaftFsSpecialTxn *s=&cmd.u.fs_special;
    s->common=(struct RaftFsCreateTxn){.cluster_id=73,.parent={1,11},.type=type,.mode=type==HG_FS_SYMLINK?0777:0644,.created={1,2}};
    s->common.request_length=strlen(id);memcpy(s->common.request,id,strlen(id));s->common.name.length=strlen(id);memcpy(s->common.name.bytes,id,strlen(id));
    if(type==HG_FS_SYMLINK){s->target_length=2;memcpy(s->target,"/x",2);}return cmd;
}
static struct RaftCmd attrs(const char *id,uint64_t target,uint32_t mask)
{
    struct RaftCmd cmd={.op_type=HG_OP_FS_SETATTR};cmd.u.fs_attr=(struct RaftFsAttrTxn){.cluster_id=73,.oid={1,target},.mask=mask,.changed={3,4},.request_length=strlen(id)};
    memcpy(cmd.u.fs_attr.request,id,strlen(id));return cmd;
}
static void golden(const uint8_t *bytes,size_t n,const char *hex)
{assert(n==strlen(hex)/2);for(size_t i=0;i<n;++i){unsigned x;assert(sscanf(hex+2*i,"%2x",&x)==1 && bytes[i]==x);}}
static void codec(void)
{
    struct RaftCmd cmd=create("x",HG_FS_SYMLINK);uint8_t *wire;size_t n;assert(!hg_raft_command_encode(&cmd,&wire,&n));
    golden(wire,n,SPECIAL_GOLDEN);
    struct RaftCmd decoded;for(size_t i=0;i<n;++i)assert(hg_raft_command_decode(wire,i,&decoded));
    assert(!hg_raft_command_decode(wire,n,&decoded));free(wire);
    cmd=attrs("x",12,31);assert(!hg_raft_command_encode(&cmd,&wire,&n));golden(wire,n,ATTR_GOLDEN);free(wire);
    for(uint8_t type=HG_FS_SYMLINK;type<=HG_FS_BLOCK;++type) {
        struct hg_fs_record r={.kind=HG_FS_INODE,.u.inode={.oid={1,12},.type=type,.generation=1,.ordinary_links=1,.mode=type==3?0777:0644,.atime={1,2},.mtime={1,2},.ctime={1,2}}};
        if(type==HG_FS_SYMLINK){r.u.inode.content=HG_FS_CONTENT_INLINE_TARGET;r.u.inode.target_length=2;r.u.inode.size=2;memcpy(r.u.inode.target,"/x",2);}
        if(type>=HG_FS_CHARACTER){r.u.inode.device_major=UINT32_MAX;r.u.inode.device_minor=0;}
        uint8_t k[HG_FS_MAX_KEY],v[HG_FS_MAX_VALUE];size_t kn,vn;assert(!hg_fs_record_encode(&r,k,sizeof(k),&kn,v,sizeof(v),&vn));
        golden(v,vn,RECORD_GOLDEN[type-3]);struct hg_fs_record out;
        for(size_t j=0;j<vn;++j)assert(hg_fs_record_decode(k,kn,v,j,&out));
        assert(!hg_fs_record_decode(k,kn,v,vn,&out));
        if(type==HG_FS_SYMLINK) {
            r.u.inode.target_length=HG_FS_TARGET_MAX;r.u.inode.size=HG_FS_TARGET_MAX;memset(r.u.inode.target,0xff,sizeof(r.u.inode.target));
            assert(!hg_fs_record_encode(&r,k,sizeof(k),&kn,v,sizeof(v),&vn) && vn==4213);
            assert(!hg_fs_record_decode(k,kn,v,vn,&out) && out.u.inode.target_length==4095);
            r.u.inode.target[4094]=0;assert(hg_fs_record_validate(&r));r.u.inode.target_length=0;assert(hg_fs_record_validate(&r));
        } else {r.u.inode.target_length=1;assert(hg_fs_record_validate(&r));}
    }
    cmd=attrs("bad",12,0);assert(!hg_fs_attr_command_valid(&cmd.u.fs_attr,73));cmd.u.fs_attr.mask=32;assert(!hg_fs_attr_command_valid(&cmd.u.fs_attr,73));
    cmd=attrs("bad",12,1);cmd.u.fs_attr.uid=1;assert(!hg_fs_attr_command_valid(&cmd.u.fs_attr,73));
    cmd=attrs("bad",12,8);cmd.u.fs_attr.atime.nanoseconds=1000000000;assert(!hg_fs_attr_command_valid(&cmd.u.fs_attr,73));
    const uint8_t result[]={0x48,0x47,0x41,0x54,0,1,0,0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0,12,0,0,0,0,0,0,0,2,1,0,0,0,0,0,0,0};
    struct hg_fs_attr_result decoded_result;assert(!hg_fs_attr_result_decode(result,sizeof(result),&decoded_result) && decoded_result.changed && decoded_result.generation==2 && decoded_result.oid.inode_id==12);
    for(size_t i=0;i<sizeof(result);++i)assert(hg_fs_attr_result_decode(result,i,&decoded_result));
    uint8_t corrupt[40];memcpy(corrupt,result,40);corrupt[31]=1;assert(hg_fs_attr_result_decode(corrupt,40,&decoded_result));
    memcpy(corrupt,result,40);corrupt[39]=1;assert(hg_fs_attr_result_decode(corrupt,40,&decoded_result));
    puts("PASS independent special/attribute command and four record golden vectors, all truncated prefixes, max target and malformed type payloads");
}
int main(int argc,char **argv)
{
    assert(argc==2);codec();
#ifdef HG_SPECIAL_CODEC_ONLY
    puts("PASS packed/short-enum special record and command golden codecs; no database opened");return 0;
#endif
    assert(!hg_kv_init(argv[1]) && !hg_meta_store_initialize());
    struct RaftCmd boot={.op_type=HG_OP_FS_BOOTSTRAP};boot.u.fs_volume=(struct RaftFsVolumeTxn){.cluster_id=73,.request_length=1,.request="b",.mode=02775,.uid=5,.gid=6,.created={-1,0}};assert(!apply(&boot).code);
    for(uint8_t type=3;type<=6;++type) {
        char id[8];snprintf(id,sizeof(id),"n%u",type);struct RaftCmd cmd=create(id,type);if(type>=5){cmd.u.fs_special.device_major=UINT32_MAX;cmd.u.fs_special.device_minor=UINT32_MAX;}
        struct hg_meta_result result=apply(&cmd);assert(!result.code);struct hg_fs_object_result made;assert(!hg_fs_object_result_decode(result.data,result.length,&made) && made.oid.inode_id==UINT64_C(9)+type);
        struct hg_fs_inode i=inode(1,made.oid.inode_id);assert(i.type==type && i.ordinary_links==1 && !i.has_parent && i.generation==1);
        assert(apply(&cmd).replayed);assert(inode(1,11).generation==(uint64_t)type-1 && !inode(1,11).subdirectories && inode(1,11).uid==5);
        struct hg_fs_read_request q={.kind=HG_FS_READ_LINK,.cluster_id=73,.oid=made.oid};struct hg_fs_read_result link;
        assert(hg_fs_read_execute(&q,&link)==(type==3?0:-ENOLINK));
        if(type==3)assert(link.record.u.inode.target_length==2 && !memcmp(link.record.u.inode.target,"/x",2));
    }
    struct hg_fs_record alias={.kind=HG_FS_ALIAS,.u.entry={.parent={1,11},.child={1,16},.child_type=HG_FS_SYMLINK,.generation=1,.name={.length=4,.bytes="late"}}};raw(&alias,false);
    struct RaftCmd late=create("late",3);assert(apply(&late).code==HG_META_EXPECT_ABSENT);raw(&alias,true);assert(inode(1,11).generation==5);
    late=create("late-ok",3);struct hg_meta_result r=apply(&late);struct hg_fs_object_result made;assert(!r.code && !hg_fs_object_result_decode(r.data,r.length,&made) && made.oid.inode_id==16);
    struct RaftCmd cmd=attrs("all",13,31);cmd.u.fs_attr.mode=06777;cmd.u.fs_attr.uid=7;cmd.u.fs_attr.gid=8;cmd.u.fs_attr.atime=(struct hg_fs_time){INT64_MIN,999999999};cmd.u.fs_attr.mtime=(struct hg_fs_time){INT64_MAX,0};
    r=apply(&cmd);struct hg_fs_attr_result changed;assert(!r.code && !hg_fs_attr_result_decode(r.data,r.length,&changed) && changed.changed && changed.generation==2);
    struct hg_fs_inode before=inode(1,13);assert(before.mode==0777 && before.uid==7 && before.gid==8 && before.ctime.seconds==3 && before.atime.seconds==INT64_MIN);
    assert(inode(1,11).generation==6);assert(apply(&cmd).replayed && inode(1,13).generation==2);
    cmd=attrs("mode",13,1);cmd.u.fs_attr.mode=06755;assert(!apply(&cmd).code && inode(1,13).mode==06755);
    cmd=attrs("noop",13,1);cmd.u.fs_attr.mode=06755;cmd.u.fs_attr.changed.seconds=100;r=apply(&cmd);assert(!r.code && !hg_fs_attr_result_decode(r.data,r.length,&changed) && !changed.changed && changed.generation==3);assert(inode(1,13).ctime.seconds==3);
    cmd=attrs("stale",13,2);cmd.u.fs_attr.has_expected_generation=1;cmd.u.fs_attr.expected_generation=2;assert(apply(&cmd).code==HG_FS_TARGET_STALE && inode(1,13).uid==7);
    cmd=attrs("link-mode",12,1);cmd.u.fs_attr.mode=0;assert(apply(&cmd).code==HG_FS_ATTRIBUTE_MODE && inode(1,12).mode==0777);
    cmd=attrs("zero",13,31);assert(!apply(&cmd).code);before=inode(1,13);assert(!before.mode && !before.uid && !before.gid && !before.atime.seconds && !before.mtime.seconds);
    cmd=attrs("root",11,1);cmd.u.fs_attr.mode=0700;assert(!apply(&cmd).code);assert(inode(1,11).parent.inode_id==11 && !inode(1,11).ordinary_links);
    /* Unit-only overflow fixture and exact-parent staging conflict. */
    struct hg_fs_record saved={.kind=HG_FS_INODE,.u.inode=inode(1,13)},full=saved;full.u.inode.generation=UINT64_MAX;raw(&full,false);
    cmd=attrs("full",13,2);cmd.u.fs_attr.uid=9;assert(apply(&cmd).code==HG_FS_GENERATION_EXHAUSTED);cmd=attrs("full-noop",13,1);r=apply(&cmd);assert(!r.code && !hg_fs_attr_result_decode(r.data,r.length,&changed) && !changed.changed);raw(&saved,false);
    uint8_t *bytes;size_t n;cmd=attrs("rollback",13,1);cmd.u.fs_attr.mode=0777;assert(!hg_raft_command_encode(&cmd,&bytes,&n));struct hg_meta_txn *tx=NULL;
    assert(hg_mutation_begin(&cmd,(struct hg_meta_position){1,++index_},bytes,n,&tx)==HG_META_NEW);free(bytes);
    struct hg_fs_inode wrong=saved.u.inode;wrong.uid=99;bool yes;uint64_t gen;
    assert(hg_meta_txn_fs_setattr(tx,&wrong,&cmd.u.fs_attr,&yes,&gen)==1);assert(!hg_meta_txn_commit(&tx,&r) && r.code==HG_META_EXPECT_VALUE);assert(!inode(1,13).mode);
    cmd=attrs("rollback-after-stage",13,1);cmd.u.fs_attr.mode=0755;assert(!hg_raft_command_encode(&cmd,&bytes,&n));
    assert(hg_mutation_begin(&cmd,(struct hg_meta_position){1,++index_},bytes,n,&tx)==HG_META_NEW);free(bytes);
    assert(!hg_fs_attr_stage(&cmd.u.fs_attr,tx));assert(!hg_meta_txn_set_result(tx,HG_FS_TARGET_STALE,NULL,0));
    assert(!hg_meta_txn_commit(&tx,&r) && r.code==HG_FS_TARGET_STALE);assert(!inode(1,13).mode);
    assert(!hg_snapshot_validate_store(73));
    uint8_t group[32]={0},*checkpoint=NULL;size_t checkpoint_size;struct hg_snapshot_view view;
    assert(!hg_snapshot_export(73,group,(struct hg_meta_position){1,index_},&checkpoint,&checkpoint_size));
    assert(checkpoint[5]==6 && !hg_snapshot_decode(checkpoint,checkpoint_size,73,group,&view));hg_snapshot_view_close(&view);
    checkpoint[5]=4;unsigned digest_size;assert(EVP_Digest(checkpoint,checkpoint_size-32,checkpoint+checkpoint_size-32,&digest_size,EVP_sha256(),NULL) && digest_size==32);
    assert(hg_snapshot_decode(checkpoint,checkpoint_size,73,group,&view)==-EPROTONOSUPPORT);free(checkpoint);
    hg_kv_shutdown();assert(!hg_kv_open_existing(argv[1]) && !hg_meta_store_open() && !hg_snapshot_validate_store(73));
    assert(inode(1,12).target_length==2 && inode(1,15).device_major==UINT32_MAX);
    uint8_t bad[40]={0};for(size_t i=0;i<=40;++i)assert(hg_fs_attr_result_decode(bad,i,&changed));
    hg_kv_shutdown();printf("PASS real RocksDB new types, attrs/no-op/privilege clearing, zero fields/root/overflow/replay/conflicts/rollback/reopen; decoded inode=%zu record=%zu read-result=%zu command=%zu bytes\n",sizeof(struct hg_fs_inode),sizeof(struct hg_fs_record),sizeof(struct hg_fs_read_result),sizeof(struct RaftCmd));
    return 0;
}
