#include "hive_guard_fs_volume.h"
#include "hive_guard_fs_txn_internal.h"
#include "hive_guard_allocation.h"
#include <errno.h>
static void put(uint8_t *p,uint64_t x){for(unsigned i=0;i<8;++i)p[i]=x>>(56-8*i);}
static uint64_t get(const uint8_t *p){uint64_t x=0;for(unsigned i=0;i<8;++i)x=x<<8|p[i];return x;}
bool hg_fs_volume_command_valid(const struct RaftFsVolumeTxn *t,uint64_t cluster)
{
    return t && cluster && t->cluster_id==cluster && t->request_length &&
        t->request_length<=sizeof(t->request) && !(t->mode & ~07777u) && t->created.nanoseconds<1000000000u;
}
static struct hg_fs_record root_record(uint64_t volume,const struct RaftFsVolumeTxn *t)
{
    struct hg_fs_oid oid={volume,HG_FS_ROOT_INODE};
    struct hg_fs_record r={.kind=HG_FS_INODE};
    r.u.inode=(struct hg_fs_inode){.oid=oid,.parent=oid,.type=HG_FS_DIRECTORY,.content=HG_FS_CONTENT_NONE,
        .has_parent=true,.mode=t->mode,.uid=t->uid,.gid=t->gid,.generation=1,
        .atime=t->created,.mtime=t->created,.ctime=t->created};return r;
}
static int initialized(struct hg_meta_txn *tx,uint64_t cluster,bool bootstrap)
{
    struct hg_fs_key key={.kind=HG_FS_ANCHOR,.u.cluster_id=cluster};struct hg_fs_record anchor,volume,root;
    int rc=hg_meta_txn_fs_get(tx,&key,&anchor);
    if(rc==-ENOENT) {
        if(bootstrap)return 0;
        rc=hg_meta_txn_set_result(tx,HG_FS_NOT_INITIALIZED,NULL,0);return rc?rc:1;
    }
    if(rc)return rc;
    /* Startup/restore verified the complete graph; serialized typed mutations
     * preserve it. Check relevant governance records, not every volume/inode. */
    key=(struct hg_fs_key){.kind=HG_FS_VOLUME,.u.volume_id=anchor.u.anchor.root.origin_volume_id};
    rc=hg_meta_txn_fs_get(tx,&key,&volume);if(rc)return rc==-ENOENT?-EUCLEAN:rc;
    if(!hg_fs_oid_equal(volume.u.volume.root,anchor.u.anchor.root))return -EUCLEAN;
    key=(struct hg_fs_key){.kind=HG_FS_INODE,.u.inode=volume.u.volume.root};
    rc=hg_meta_txn_fs_get(tx,&key,&root);if(rc)return rc==-ENOENT?-EUCLEAN:rc;
    if(root.u.inode.type!=HG_FS_DIRECTORY)return -EUCLEAN;
    if(bootstrap){rc=hg_meta_txn_set_result(tx,HG_FS_ALREADY_INITIALIZED,NULL,0);return rc?rc:1;}
    return 0;
}
int hg_fs_volume_require_initialized(struct hg_meta_txn *tx,uint64_t cluster)
{return initialized(tx,cluster,false);}
int hg_fs_volume_stage(const struct RaftCmd *cmd,struct hg_meta_txn *tx)
{
    if(!cmd || (cmd->op_type!=HG_OP_FS_BOOTSTRAP && cmd->op_type!=HG_OP_FS_CREATE_VOLUME) ||
       !hg_fs_volume_command_valid(&cmd->u.fs_volume,cmd->u.fs_volume.cluster_id))return -EINVAL;
    const struct RaftFsVolumeTxn *t=&cmd->u.fs_volume;bool bootstrap=cmd->op_type==HG_OP_FS_BOOTSTRAP;
    int rc=initialized(tx,t->cluster_id,bootstrap);if(rc)return rc<0?rc:0;
    struct hg_allocation_scope scope={HG_ALLOC_VOLUME,t->cluster_id,0};struct hg_allocation_range range;
    rc=hg_allocation_reserve(tx,&scope,1,&range);if(rc)return rc<0?rc:0;
    struct hg_fs_record records[]={
        {.kind=HG_FS_VOLUME,.u.volume={range.first,{range.first,HG_FS_ROOT_INODE},1}},
        root_record(range.first,t),
        {.kind=HG_FS_ANCHOR,.u.anchor={t->cluster_id,{range.first,HG_FS_ROOT_INODE},1}}};
    for(unsigned i=0;i<(bootstrap?3u:2u);++i){rc=hg_meta_txn_fs_create(tx,&records[i]);if(rc)return rc<0?rc:0;}
    uint8_t result[HG_FS_VOLUME_RESULT_SIZE];memcpy(result,"HGVR\0\1\0\0",8);put(result+8,range.first);
    rc=hg_fs_oid_encode((struct hg_fs_oid){range.first,HG_FS_ROOT_INODE},result+16,16);
    return rc?rc:hg_meta_txn_set_result(tx,HG_META_OK,result,sizeof(result));
}
int hg_fs_volume_result_decode(const void *bytes,size_t length,struct hg_fs_volume_result *out)
{
    if(!bytes || !out || length!=HG_FS_VOLUME_RESULT_SIZE || memcmp(bytes,"HGVR\0\1\0\0",8))return -EBADMSG;
    const uint8_t *p=bytes;struct hg_fs_volume_result r={.volume_id=get(p+8)};
    int rc=hg_fs_oid_decode(p+16,16,&r.root);
    if(rc || !r.volume_id || r.root.origin_volume_id!=r.volume_id || r.root.inode_id!=HG_FS_ROOT_INODE)return -EBADMSG;
    *out=r;return 0;
}
