/* Real transaction tests; live consensus is covered by process tests. */
#include "../hive_guard_fs_create.h"
#include "../hive_guard_fs_volume.h"
#include "../hive_guard_fs_txn_internal.h"
#include "../hive_guard_fs_read.h"
#include "../hive_guard_raft_codec.h"
#include "../hive_guard_allocation.h"
#include "../hive_guard_snapshot_store.h"
#include "../hive_guard_kv.h"
#include "../hive_guard_kv_internal.h"
#include <assert.h>
#include <errno.h>
static uint64_t index_;
static struct hg_meta_result apply(struct RaftCmd *cmd)
{
    uint8_t *bytes;size_t length;assert(!hg_raft_command_encode(cmd,&bytes,&length));struct hg_meta_txn *tx=NULL;
    int rc=hg_mutation_begin(cmd,(struct hg_meta_position){1,++index_},bytes,length,&tx);assert(rc>=0);
    if(rc==HG_META_NEW)assert(!hg_mutation_stage(cmd,tx));
    struct hg_meta_result result;
    assert(!hg_meta_txn_commit(&tx,&result));free(bytes);return result;
}
static struct RaftCmd request(const char *id,uint64_t volume,uint64_t parent,const char *name,uint8_t type)
{
    struct RaftCmd cmd={.op_type=HG_OP_FS_CREATE_OBJECT};struct RaftFsCreateTxn *c=&cmd.u.fs_create;
    c->cluster_id=73;c->request_length=strlen(id);memcpy(c->request,id,strlen(id));c->parent=(struct hg_fs_oid){volume,parent};
    c->name.length=strlen(name);memcpy(c->name.bytes,name,strlen(name));c->type=type;c->mode=type==HG_FS_REGULAR?0644:0755;c->created=(struct hg_fs_time){3,4};return cmd;
}
static struct hg_fs_object_result good(struct RaftCmd *cmd)
{struct hg_meta_result r=apply(cmd);assert(!r.code);struct hg_fs_object_result out;assert(!hg_fs_object_result_decode(r.data,r.length,&out));return out;}
static struct hg_fs_inode read_inode(uint64_t v,uint64_t id)
{
    struct hg_fs_read_request q={.kind=HG_FS_READ_OBJECT,.cluster_id=73,.oid={v,id}};struct hg_fs_read_result out;
    assert(!hg_fs_read_execute(&q,&out));return out.record.u.inode;
}
static void raw(const struct hg_fs_record *r,bool erase)
{
    uint8_t k[HG_FS_MAX_KEY],v[HG_FS_MAX_VALUE];size_t kn,vn;assert(!hg_fs_record_encode(r,k,sizeof(k),&kn,v,sizeof(v),&vn));
    rocksdb_t *db=hg_kv_metadata_lock();rocksdb_writeoptions_t *wo=rocksdb_writeoptions_create();char *error=NULL;
    if(erase)rocksdb_delete(db,wo,(char *)k,kn,&error);else rocksdb_put(db,wo,(char *)k,kn,(char *)v,vn,&error);
    assert(!error);rocksdb_writeoptions_destroy(wo);hg_kv_metadata_unlock();
}
static void reserve(uint64_t count)
{
    struct RaftCmd cmd={.op_type=HG_OP_RESERVE_IDS_INTERNAL};struct RaftAllocationTxn *a=&cmd.u.allocation;
    a->cluster_id=73;a->kind=HG_ALLOC_INODE;a->origin_volume_id=1;a->count=count;a->request_length=7;memcpy(a->request,"reserve",7);assert(!apply(&cmd).code);
}
int main(int argc,char **argv)
{
    assert(argc==2);assert(!hg_kv_init(argv[1]) && !hg_meta_store_initialize());
    struct RaftCmd cmd=request("early",1,11,"a",HG_FS_REGULAR);assert(apply(&cmd).code==HG_FS_NOT_INITIALIZED);
    struct RaftCmd boot={.op_type=HG_OP_FS_BOOTSTRAP};boot.u.fs_volume=(struct RaftFsVolumeTxn){.request_length=4,.request="boot",.cluster_id=73,.mode=02775,.uid=56,.gid=57,.created={1,2}};
    assert(!apply(&boot).code);boot.op_type=HG_OP_FS_CREATE_VOLUME;boot.u.fs_volume.request[0]='v';assert(!apply(&boot).code);
    cmd=request("file",1,11,"a",HG_FS_REGULAR);cmd.u.fs_create.has_expected_generation=1;cmd.u.fs_create.expected_generation=1;
    struct hg_fs_object_result file=good(&cmd);assert(file.oid.origin_volume_id==1 && file.oid.inode_id==12 && file.parent_generation==2);
    struct hg_fs_inode root=read_inode(1,11),inode=read_inode(1,12);
    assert(root.generation==2 && root.ordinary_links==0 && root.subdirectories==0 && root.uid==56 && root.gid==57 && root.mode==02775);
    assert(root.atime.seconds==1 && root.mtime.seconds==3 && root.ctime.nanoseconds==4);
    assert(inode.type==HG_FS_REGULAR && inode.content==HG_FS_CONTENT_EMPTY && !inode.size && !inode.has_parent && inode.ordinary_links==1 && inode.generation==1 && inode.mode==0644 && !inode.uid && !inode.gid);
    struct RaftCmd dir=request("dir",1,11,"dir",HG_FS_DIRECTORY);dir.u.fs_create.created.seconds=5;
    assert(good(&dir).oid.inode_id==13);root=read_inode(1,11);assert(root.generation==3 && root.subdirectories==1 && root.mtime.seconds==5 && root.atime.seconds==1);
    inode=read_inode(1,13);assert(inode.has_parent && inode.parent.inode_id==11 && inode.ordinary_links==1 && !inode.subdirectories && inode.content==HG_FS_CONTENT_NONE && inode.mode==0755);
    struct RaftCmd nested=request("nested",1,13,"n",HG_FS_REGULAR);assert(good(&nested).oid.inode_id==14);
    struct RaftCmd other=request("other",2,11,"a",HG_FS_REGULAR);assert(good(&other).oid.inode_id==12);
    assert(read_inode(2,12).oid.origin_volume_id==2);
    struct hg_fs_record limit_parent={.kind=HG_FS_INODE,.u.inode=read_inode(2,11)};
    limit_parent.u.inode.generation=UINT64_MAX-1;raw(&limit_parent,false);
    struct RaftCmd boundary=request("last-generation",2,11,"max-generation",HG_FS_REGULAR);
    boundary.u.fs_create.has_expected_generation=1;boundary.u.fs_create.expected_generation=UINT64_MAX-1;
    boundary.u.fs_create.mode=07777;boundary.u.fs_create.uid=UINT32_MAX;boundary.u.fs_create.gid=UINT32_MAX;
    boundary.u.fs_create.created=(struct hg_fs_time){INT64_MIN,999999999};
    assert(good(&boundary).parent_generation==UINT64_MAX);
    inode=read_inode(2,13);assert(inode.uid==UINT32_MAX && inode.gid==UINT32_MAX && inode.mode==07777 && inode.ctime.seconds==INT64_MIN && inode.ctime.nanoseconds==999999999);
    assert(apply(&boundary).replayed && read_inode(2,11).generation==UINT64_MAX);
    struct RaftCmd no_wrap=request("no-generation-wrap",2,11,"no-wrap",HG_FS_REGULAR);
    assert(apply(&no_wrap).code==HG_FS_GENERATION_EXHAUSTED);
    struct hg_meta_result replay=apply(&cmd);assert(replay.replayed && !replay.code);assert(read_inode(1,11).generation==3);
    struct hg_fs_read_request page={.kind=HG_FS_READ_PAGE,.cluster_id=73,.oid={1,11},.limit=1,.byte_limit=2048};struct hg_fs_read_result entries;
    assert(!hg_fs_read_execute(&page,&entries) && entries.more);page.cursor_length=entries.cursor_length;memcpy(page.cursor,entries.cursor,entries.cursor_length);
    struct RaftCmd stale=request("stale",1,11,"x",HG_FS_REGULAR);stale.u.fs_create.has_expected_generation=1;stale.u.fs_create.expected_generation=2;
    assert(apply(&stale).code==HG_FS_PARENT_STALE);assert(!hg_fs_read_execute(&page,&entries));
    struct RaftCmd exists=request("exists",1,11,"a",HG_FS_REGULAR);assert(apply(&exists).code==HG_FS_NAME_EXISTS);
    assert(read_inode(1,11).generation==3 && read_inode(1,11).mtime.seconds==5);
    cmd.u.fs_create.name.bytes[0]='z';assert(apply(&cmd).code==HG_META_REQUEST_REUSED);
    struct RaftCmd fresh=request("fresh",1,11,"x",HG_FS_REGULAR);assert(good(&fresh).oid.inode_id==15);assert(hg_fs_read_execute(&page,&entries)==-ESTALE);
    struct RaftCmd missing=request("missing-origin",3,11,"x",HG_FS_REGULAR);assert(apply(&missing).code==HG_FS_ORIGIN_MISSING);
    missing=request("missing-parent",1,99,"x",HG_FS_REGULAR);assert(apply(&missing).code==HG_FS_PARENT_MISSING);
    missing=request("not-dir",1,12,"x",HG_FS_REGULAR);assert(apply(&missing).code==HG_FS_PARENT_NOT_DIRECTORY);
    /* Bounds fixtures are structurally codec-valid; huge subdir counts are not
     * claimed to be valid ready graphs. Restore before integrity validation. */
    root=read_inode(1,11);struct hg_fs_record saved={.kind=HG_FS_INODE,.u.inode=root},overflow=saved;
    overflow.u.inode.generation=UINT64_MAX;raw(&overflow,false);missing=request("gen-full",1,11,"g",HG_FS_REGULAR);
    assert(apply(&missing).code==HG_FS_GENERATION_EXHAUSTED);assert(read_inode(1,11).mtime.seconds==root.mtime.seconds);raw(&saved,false);
    overflow=saved;overflow.u.inode.subdirectories=UINT64_MAX;raw(&overflow,false);missing=request("count-full",1,11,"d",HG_FS_DIRECTORY);
    assert(apply(&missing).code==HG_FS_SUBDIRECTORIES_EXHAUSTED);raw(&saved,false);
    /* Force a late absence conflict after counter+inode+dentry were staged.
     * The orphan alias is only an isolated test fixture, removed before reopen. */
    struct hg_fs_record alias={.kind=HG_FS_ALIAS,.u.entry={.parent={1,11},.child={1,16},.child_type=HG_FS_REGULAR,.generation=1,.name={.length=4,.bytes="late"}}};raw(&alias,false);
    missing=request("late-conflict",1,11,"late",HG_FS_REGULAR);assert(apply(&missing).code==HG_META_EXPECT_ABSENT);raw(&alias,true);
    struct hg_fs_read_request absent={.kind=HG_FS_READ_OBJECT,.cluster_id=73,.oid={1,16}};assert(hg_fs_read_execute(&absent,&entries)==-ENOENT);
    assert(read_inode(1,11).generation==root.generation);missing=request("late-success",1,11,"late",HG_FS_REGULAR);assert(good(&missing).oid.inode_id==16);
    reserve(UINT64_MAX-16);missing=request("exhausted",1,11,"full",HG_FS_REGULAR);assert(apply(&missing).code==HG_META_COUNTER_EXHAUSTED);
    assert(!hg_snapshot_validate_store(73));hg_kv_shutdown();assert(!hg_kv_open_existing(argv[1]) && !hg_meta_store_open() && !hg_snapshot_validate_store(73));
    assert(apply(&missing).replayed);
    struct RaftCmd wire=request("x",1,11,"a",HG_FS_REGULAR);wire.u.fs_create.cluster_id=1;wire.u.fs_create.uid=2;wire.u.fs_create.gid=3;
    wire.u.fs_create.has_expected_generation=1;wire.u.fs_create.expected_generation=5;wire.u.fs_create.created=(struct hg_fs_time){-1,4};
    uint8_t *bytes;size_t n;assert(!hg_raft_command_encode(&wire,&bytes,&n));
    const char *golden="484752430001003a00000044000000000001000000017800000000000000010000000000000001000000000000000b01010000000000000005000161000001a40000000200000003ffffffffffffffff00000004";assert(n==strlen(golden)/2);
    for(size_t j=0;j<n;++j){unsigned value;assert(sscanf(golden+2*j,"%2x",&value)==1 && bytes[j]==value);}
    struct RaftCmd out;bytes[17]=2;assert(hg_raft_command_decode(bytes,n,&out)==-EPROTONOSUPPORT);free(bytes);
    wire.u.fs_create.has_expected_generation=0;assert(hg_raft_command_encode(&wire,&bytes,&n)<0);wire.u.fs_create.expected_generation=0;
    wire.u.fs_create.type=3;assert(hg_raft_command_encode(&wire,&bytes,&n)<0);
    uint8_t bad[32]={'H','G','O','R',0,1,0,0};struct hg_fs_object_result r;
    for(size_t j=0;j<=32;++j)assert(hg_fs_object_result_decode(bad,j,&r)<0);
    hg_kv_shutdown();puts("PASS atomic ordinary file/directory/nested creation, complete identities/aliases/attributes, parent/cursor updates, conflicts/rollback/gaps/exhaustion/overflow, reopen and golden command/result validation");return 0;
}
