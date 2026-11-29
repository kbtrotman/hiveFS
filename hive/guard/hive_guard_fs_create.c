#include "hive_guard_fs_create.h"
#include "hive_guard_fs_volume.h"
#include "hive_guard_fs_txn_internal.h"
#include "hive_guard_allocation.h"
#include <errno.h>
bool hg_fs_create_command_valid(const struct RaftFsCreateTxn *t,uint64_t cluster)
{
    return t && cluster && t->cluster_id==cluster && t->request_length && t->request_length<=sizeof(t->request) &&
        hg_fs_oid_valid(t->parent) && !hg_fs_name_validate(&t->name) && (t->type==HG_FS_REGULAR || t->type==HG_FS_DIRECTORY) &&
        t->has_expected_generation<=1 && (t->has_expected_generation?t->expected_generation!=0:t->expected_generation==0) &&
        !(t->mode & ~07777u) && t->created.nanoseconds<1000000000u;
}
static int business(struct hg_meta_txn *tx,uint32_t code)
{return hg_meta_txn_set_result(tx,code,NULL,0);}
int hg_fs_create_stage(const struct RaftCmd *cmd,struct hg_meta_txn *tx)
{
    if(!cmd || cmd->op_type!=HG_OP_FS_CREATE_OBJECT || !hg_fs_create_command_valid(&cmd->u.fs_create,cmd->u.fs_create.cluster_id))return -EINVAL;
    const struct RaftFsCreateTxn *t=&cmd->u.fs_create;int rc=hg_fs_volume_require_initialized(tx,t->cluster_id);if(rc)return rc<0?rc:0;
    struct hg_fs_key key={.kind=HG_FS_VOLUME,.u.volume_id=t->parent.origin_volume_id};struct hg_fs_record volume,parent,entry;
    rc=hg_meta_txn_fs_get(tx,&key,&volume);if(rc)return rc==-ENOENT?business(tx,HG_FS_ORIGIN_MISSING):rc;
    key=(struct hg_fs_key){.kind=HG_FS_INODE,.u.inode=t->parent};rc=hg_meta_txn_fs_get(tx,&key,&parent);
    if(rc)return rc==-ENOENT?business(tx,HG_FS_PARENT_MISSING):rc;
    if(parent.u.inode.type!=HG_FS_DIRECTORY)return business(tx,HG_FS_PARENT_NOT_DIRECTORY);
    if(t->has_expected_generation && t->expected_generation!=parent.u.inode.generation)return business(tx,HG_FS_PARENT_STALE);
    if(parent.u.inode.generation==UINT64_MAX)return business(tx,HG_FS_GENERATION_EXHAUSTED);
    if(t->type==HG_FS_DIRECTORY && parent.u.inode.subdirectories==UINT64_MAX)return business(tx,HG_FS_SUBDIRECTORIES_EXHAUSTED);
    key=(struct hg_fs_key){.kind=HG_FS_DENTRY,.u.dentry={t->parent,t->name}};
    rc=hg_meta_txn_fs_get(tx,&key,&entry);if(!rc)return business(tx,HG_FS_NAME_EXISTS);if(rc!=-ENOENT)return rc;
    struct hg_allocation_scope scope={HG_ALLOC_INODE,t->cluster_id,t->parent.origin_volume_id};struct hg_allocation_range range;
    rc=hg_allocation_reserve(tx,&scope,1,&range);if(rc)return rc<0?rc:0;
    struct hg_fs_inode child={.oid={t->parent.origin_volume_id,range.first},.type=t->type,.generation=1,.ordinary_links=1,
        .mode=t->mode,.uid=t->uid,.gid=t->gid,.atime=t->created,.mtime=t->created,.ctime=t->created};
    if(t->type==HG_FS_DIRECTORY){child.content=HG_FS_CONTENT_NONE;child.has_parent=true;child.parent=t->parent;}
    else child.content=HG_FS_CONTENT_EMPTY;
    rc=hg_meta_txn_fs_create_child(tx,&parent.u.inode,&child,&t->name,t->created);if(rc)return rc<0?rc:0;
    uint8_t result[HG_FS_OBJECT_RESULT_SIZE];memcpy(result,"HGOR\0\1\0\0",8);
    rc=hg_fs_oid_encode(child.oid,result+8,16);if(rc)return rc;
    uint64_t generation=parent.u.inode.generation+1;for(unsigned i=0;i<8;++i)result[24+i]=generation>>(56-8*i);
    return hg_meta_txn_set_result(tx,HG_META_OK,result,sizeof(result));
}
int hg_fs_object_result_decode(const void *bytes,size_t length,struct hg_fs_object_result *out)
{
    if(!bytes || !out || length!=HG_FS_OBJECT_RESULT_SIZE || memcmp(bytes,"HGOR\0\1\0\0",8))return -EBADMSG;
    const uint8_t *p=bytes;struct hg_fs_object_result r={0};int rc=hg_fs_oid_decode(p+8,16,&r.oid);
    for(unsigned i=0;i<8;++i)r.parent_generation=r.parent_generation<<8|p[24+i];
    if(rc || r.oid.inode_id<=HG_FS_ROOT_INODE || r.parent_generation<2)return -EBADMSG;
    *out=r;return 0;
}
