#include "hive_guard_fs_create.h"
#include "hive_guard_fs_volume.h"
#include "hive_guard_fs_txn_internal.h"
#include "hive_guard_allocation.h"
#include "hive_guard_fs_namespace.h"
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
static int create_stage(const struct RaftFsCreateTxn *t,const struct RaftFsSpecialTxn *special,struct hg_meta_txn *tx)
{
    int rc=hg_fs_volume_require_initialized(tx,t->cluster_id);if(rc)return rc<0?rc:0;
    struct hg_fs_key key={.kind=HG_FS_VOLUME,.u.volume_id=t->parent.origin_volume_id};struct hg_fs_record volume,parent,entry;
    rc=hg_meta_txn_fs_get(tx,&key,&volume);if(rc)return rc==-ENOENT?business(tx,HG_FS_ORIGIN_MISSING):rc;
    key=(struct hg_fs_key){.kind=HG_FS_INODE,.u.inode=t->parent};rc=hg_meta_txn_fs_get(tx,&key,&parent);
    if(rc)return rc==-ENOENT?business(tx,HG_FS_PARENT_MISSING):rc;
    if(parent.u.inode.lifecycle!=HG_FS_ACTIVE)return business(tx,HG_FS_NS_RETAINED);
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
    else child.content=t->type==HG_FS_REGULAR?HG_FS_CONTENT_EMPTY:HG_FS_CONTENT_NONE;
    if(special) {
        child.target_length=special->target_length;memcpy(child.target,special->target,child.target_length);
        child.device_major=special->device_major;child.device_minor=special->device_minor;
        if(t->type==HG_FS_SYMLINK){child.content=HG_FS_CONTENT_INLINE_TARGET;child.size=child.target_length;}
    }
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

bool hg_fs_special_command_valid(const struct RaftFsSpecialTxn *s,uint64_t cluster)
{
    if(!s || s->common.type<HG_FS_SYMLINK || s->common.type>HG_FS_BLOCK)return false;
    struct RaftFsCreateTxn ordinary=s->common;ordinary.type=HG_FS_REGULAR;
    if(!hg_fs_create_command_valid(&ordinary,cluster))return false;
    struct hg_fs_record r={.kind=HG_FS_INODE,.u.inode={.oid={1,12},.type=s->common.type,.mode=s->common.mode,
        .generation=1,.ordinary_links=1,.target_length=s->target_length,.device_major=s->device_major,.device_minor=s->device_minor}};
    if(s->target_length>HG_FS_TARGET_MAX)return false;
    memcpy(r.u.inode.target,s->target,s->target_length);
    if(s->common.type==HG_FS_SYMLINK){r.u.inode.content=HG_FS_CONTENT_INLINE_TARGET;r.u.inode.size=s->target_length;}
    return !hg_fs_record_validate(&r);
}
int hg_fs_create_stage(const struct RaftCmd *cmd,struct hg_meta_txn *tx)
{
    if(!cmd)return -EINVAL;
    if(cmd->op_type==HG_OP_FS_CREATE_OBJECT && hg_fs_create_command_valid(&cmd->u.fs_create,cmd->u.fs_create.cluster_id))
        return create_stage(&cmd->u.fs_create,NULL,tx);
    if(cmd->op_type==HG_OP_FS_CREATE_SPECIAL && hg_fs_special_command_valid(&cmd->u.fs_special,cmd->u.fs_special.common.cluster_id))
        return create_stage(&cmd->u.fs_special.common,&cmd->u.fs_special,tx);
    return -EINVAL;
}
bool hg_fs_attr_command_valid(const struct RaftFsAttrTxn *t,uint64_t cluster)
{
    return t && cluster && t->cluster_id==cluster && t->request_length && t->request_length<=sizeof(t->request) &&
        hg_fs_oid_valid(t->oid) && t->mask && !(t->mask & ~31u) && !(t->mode & ~07777u) &&
        t->has_expected_generation<=1 && (t->has_expected_generation?t->expected_generation!=0:t->expected_generation==0) &&
        ((t->mask & HG_FS_ATTR_MODE) || !t->mode) && ((t->mask & HG_FS_ATTR_UID) || !t->uid) && ((t->mask & HG_FS_ATTR_GID) || !t->gid) &&
        ((t->mask & HG_FS_ATTR_ATIME) || (!t->atime.seconds && !t->atime.nanoseconds)) &&
        ((t->mask & HG_FS_ATTR_MTIME) || (!t->mtime.seconds && !t->mtime.nanoseconds)) &&
        t->atime.nanoseconds<1000000000u && t->mtime.nanoseconds<1000000000u && t->changed.nanoseconds<1000000000u;
}
int hg_fs_attr_stage(const struct RaftFsAttrTxn *t,struct hg_meta_txn *tx)
{
    if(!t || !hg_fs_attr_command_valid(t,t->cluster_id))return -EINVAL;
    int rc=hg_fs_volume_require_initialized(tx,t->cluster_id);if(rc)return rc<0?rc:0;
    struct hg_fs_key key={.kind=HG_FS_VOLUME,.u.volume_id=t->oid.origin_volume_id};struct hg_fs_record r;
    rc=hg_meta_txn_fs_get(tx,&key,&r);if(rc)return rc==-ENOENT?business(tx,HG_FS_ORIGIN_MISSING):rc;
    key=(struct hg_fs_key){.kind=HG_FS_INODE,.u.inode=t->oid};rc=hg_meta_txn_fs_get(tx,&key,&r);
    if(rc)return rc==-ENOENT?business(tx,HG_FS_TARGET_MISSING):rc;
    if(r.u.inode.lifecycle!=HG_FS_ACTIVE)return business(tx,HG_FS_NS_RETAINED);
    if(t->has_expected_generation && t->expected_generation!=r.u.inode.generation)return business(tx,HG_FS_TARGET_STALE);
    bool changed=false;uint64_t generation=0;rc=hg_meta_txn_fs_setattr(tx,&r.u.inode,t,&changed,&generation);if(rc)return rc<0?rc:0;
    uint8_t bytes[40]={0};memcpy(bytes,"HGAT\0\1\0\0",8);rc=hg_fs_oid_encode(t->oid,bytes+8,16);if(rc)return rc;
    for(unsigned i=0;i<8;++i)bytes[24+i]=generation>>(56-8*i);
    bytes[32]=changed;return hg_meta_txn_set_result(tx,0,bytes,sizeof(bytes));
}
int hg_fs_attr_result_decode(const void *bytes,size_t n,struct hg_fs_attr_result *out)
{
    if(!bytes || !out || n!=40 || memcmp(bytes,"HGAT\0\1\0\0",8))return -EBADMSG;
    const uint8_t *p=bytes;struct hg_fs_attr_result r={0};if(hg_fs_oid_decode(p+8,16,&r.oid))return -EBADMSG;
    for(unsigned i=0;i<8;++i)r.generation=r.generation<<8|p[24+i];
    if(!r.generation || p[32]>1 || (p[32] && r.generation<2))return -EBADMSG;
    for(unsigned i=33;i<40;++i)if(p[i])return -EBADMSG;
    r.changed=p[32];*out=r;return 0;
}
