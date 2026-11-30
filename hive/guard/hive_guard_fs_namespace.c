#include "hive_guard_fs_namespace.h"
#include "hive_guard_fs_txn_internal.h"
#include "hive_guard_fs_volume.h"
#include "hive_guard_fs_create.h"
#include "hive_guard_snapshot_store.h"
#include <errno.h>
static bool expect(uint8_t flags,unsigned bit,uint64_t value)
{return (flags & bit)?value!=0:value==0;}
static bool zero_oid(struct hg_fs_oid a){return !a.origin_volume_id && !a.inode_id;}
bool hg_fs_namespace_operation(uint16_t op)
{return op==HG_OP_FS_LINK || op==HG_OP_FS_RENAME || op==HG_OP_FS_UNLINK || op==HG_OP_FS_RMDIR || op==HG_OP_FS_RENAME_REPLACE;}
void hg_fs_namespace_identity(const struct RaftCmd *c,uint64_t *cluster,const uint8_t **request,size_t *n)
{
    if(c->op_type==HG_OP_FS_LINK){*cluster=c->u.fs_link.cluster_id;*request=c->u.fs_link.request;*n=c->u.fs_link.request_length;}
    else if(c->op_type==HG_OP_FS_UNLINK || c->op_type==HG_OP_FS_RMDIR){*cluster=c->u.fs_remove.cluster_id;*request=c->u.fs_remove.request;*n=c->u.fs_remove.request_length;}
    else {const struct RaftFsRenameTxn *t=c->op_type==HG_OP_FS_RENAME?&c->u.fs_rename:&c->u.fs_replace.common;*cluster=t->cluster_id;*request=t->request;*n=t->request_length;}
}
bool hg_fs_namespace_valid(const struct RaftCmd *cmd,uint64_t cluster)
{
    if(!cmd || !cluster)return false;
    if(cmd->op_type==HG_OP_FS_UNLINK || cmd->op_type==HG_OP_FS_RMDIR) {
        const struct RaftFsRemoveTxn *t=&cmd->u.fs_remove;
        return t->cluster_id==cluster && t->request_length && t->request_length<=128 && hg_fs_oid_valid(t->parent) && !hg_fs_name_validate(&t->name) &&
            !(t->conditions & ~7u) && expect(t->conditions,1,t->expected_parent) &&
            ((t->conditions & 2)?hg_fs_oid_valid(t->expected_child):zero_oid(t->expected_child)) && expect(t->conditions,4,t->expected_child_generation) && t->changed.nanoseconds<1000000000u;
    }
    if(cmd->op_type==HG_OP_FS_RENAME_REPLACE) {
        const struct RaftFsReplaceTxn *z=&cmd->u.fs_replace;
        if(z->destination_presence>2 || (z->destination_conditions & ~3u) || (z->destination_conditions && z->destination_presence!=2) ||
           ((z->destination_conditions & 1)?!hg_fs_oid_valid(z->expected_destination):!zero_oid(z->expected_destination)) ||
           !expect(z->destination_conditions,2,z->expected_destination_generation))return false;
    }
    if(cmd->op_type==HG_OP_FS_LINK) {
        const struct RaftFsLinkTxn *t=&cmd->u.fs_link;
        return t->cluster_id==cluster && t->request_length && t->request_length<=128 && hg_fs_oid_valid(t->target) && hg_fs_oid_valid(t->parent) &&
            !hg_fs_name_validate(&t->name) && !(t->conditions & ~3u) && expect(t->conditions,1,t->expected_target) && expect(t->conditions,2,t->expected_parent) && t->changed.nanoseconds<1000000000u;
    }
    if(cmd->op_type!=HG_OP_FS_RENAME && cmd->op_type!=HG_OP_FS_RENAME_REPLACE)return false;
    const struct RaftFsRenameTxn *t=cmd->op_type==HG_OP_FS_RENAME?&cmd->u.fs_rename:&cmd->u.fs_replace.common;
    return t->cluster_id==cluster && t->request_length && t->request_length<=128 && hg_fs_oid_valid(t->source_parent) && hg_fs_oid_valid(t->destination_parent) &&
        !hg_fs_name_validate(&t->source_name) && !hg_fs_name_validate(&t->destination_name) && !(t->conditions & ~15u) &&
        expect(t->conditions,1,t->expected_source_parent) && expect(t->conditions,2,t->expected_destination_parent) &&
        ((t->conditions & 4)?hg_fs_oid_valid(t->expected_child):zero_oid(t->expected_child)) &&
        expect(t->conditions,8,t->expected_child_generation) && t->changed.nanoseconds<1000000000u;
}
static int business(struct hg_meta_txn *tx,uint32_t code)
{int rc=hg_meta_txn_set_result(tx,code,NULL,0);return rc?rc:1;}
static int get_inode(struct hg_meta_txn *tx,struct hg_fs_oid oid,struct hg_fs_record *r)
{struct hg_fs_key key={.kind=HG_FS_INODE,.u.inode=oid};return hg_meta_txn_fs_get(tx,&key,r);}
static int parent(struct hg_meta_txn *tx,struct hg_fs_oid oid,struct hg_fs_record *r)
{int rc=get_inode(tx,oid,r);if(rc)return rc==-ENOENT?business(tx,HG_FS_PARENT_MISSING):rc;
 if(r->u.inode.lifecycle!=HG_FS_ACTIVE)return business(tx,HG_FS_NS_RETAINED);
 return r->u.inode.type==HG_FS_DIRECTORY?0:business(tx,HG_FS_PARENT_NOT_DIRECTORY);}
static int dentry(struct hg_meta_txn *tx,struct hg_fs_oid oid,const struct hg_fs_name *name,struct hg_fs_record *r)
{struct hg_fs_key k={.kind=HG_FS_DENTRY,.u.dentry={oid,*name}};return hg_meta_txn_fs_get(tx,&k,r);}
static int relationship(struct hg_meta_txn *tx,const struct hg_fs_record *d,struct hg_fs_record *child)
{
    const struct hg_fs_entry *e=&d->u.entry;struct hg_fs_key k={.kind=HG_FS_ALIAS,.u.alias={e->child,e->parent,e->name}};struct hg_fs_record alias;
    int rc=hg_meta_txn_fs_get(tx,&k,&alias);if(rc)return rc==-ENOENT?-EUCLEAN:rc;
    uint8_t key[HG_FS_MAX_KEY],a[HG_FS_MAX_VALUE],b[HG_FS_MAX_VALUE];size_t kn,an,bn;struct hg_fs_record expected=*d;expected.kind=HG_FS_ALIAS;
    rc=hg_fs_record_encode(&expected,key,sizeof(key),&kn,a,sizeof(a),&an);if(rc)return rc;
    rc=hg_fs_record_encode(&alias,key,sizeof(key),&kn,b,sizeof(b),&bn);if(rc)return rc;
    if(an!=bn || memcmp(a,b,an))return -EUCLEAN;
    rc=get_inode(tx,e->child,child);if(rc)return rc==-ENOENT?-EUCLEAN:rc;
    const struct hg_fs_inode *i=&child->u.inode;
    if(i->lifecycle!=HG_FS_ACTIVE || i->type!=e->child_type || !i->ordinary_links || i->oid.origin_volume_id!=e->parent.origin_volume_id ||
       (i->type==HG_FS_DIRECTORY && !hg_fs_oid_equal(i->parent,e->parent)))return -EUCLEAN;
    return 0;
}
static void add(struct hg_fs_namespace_plan *p,const struct hg_fs_record *before,const struct hg_fs_record *after)
{
    struct hg_fs_namespace_row *r=&p->rows[p->count++];
    if(before){r->has_before=true;r->before=*before;}if(after){r->has_after=true;r->after=*after;}
}
static void touch(struct hg_fs_inode *i,struct hg_fs_time time,bool directory)
{++i->generation;i->ctime=time;if(directory)i->mtime=time;}
/* Brent cycle detection, one keyed get per advance, constant memory. Bound derives
 * from the existing accepted graph record ceiling, not a new directory-depth rule. */
static int ancestry(struct hg_meta_txn *tx,struct hg_fs_oid destination,struct hg_fs_oid moved,struct hg_fs_oid root)
{
    struct hg_fs_oid current=destination,checkpoint=current;size_t distance=0,power=1;bool contains=false;
    for(size_t steps=0;steps<4u*HG_SNAPSHOT_MAX_RECORDS;++steps) {
        struct hg_fs_record r;int rc=get_inode(tx,current,&r);if(rc)return rc==-ENOENT?-EUCLEAN:rc;
        const struct hg_fs_inode *i=&r.u.inode;
        if(i->lifecycle!=HG_FS_ACTIVE || i->type!=HG_FS_DIRECTORY || i->oid.origin_volume_id!=root.origin_volume_id || i->parent.origin_volume_id!=root.origin_volume_id)return -EUCLEAN;
        if(hg_fs_oid_equal(current,moved))contains=true;
        if(i->oid.inode_id==HG_FS_ROOT_INODE) {
            if(!hg_fs_oid_equal(current,root) || !hg_fs_oid_equal(i->parent,root))return -EUCLEAN;
            return contains?business(tx,HG_FS_NS_CYCLE):0;
        }
        struct hg_fs_oid next=i->parent;++distance;
        if(hg_fs_oid_equal(next,checkpoint))return -EUCLEAN;
        if(distance==power){checkpoint=next;distance=0;power*=2;}
        current=next;
    }
    return -EUCLEAN;
}
/* A single prefix probe establishes emptiness. Validate any observed first edge
 * before returning nonempty; a directory edge contradicting zero subdirs is corrupt.
 * The complete starting graph is certified at recovery, not rescanned per command. */
static int empty_directory(struct hg_meta_txn *tx,const struct hg_fs_record *dir)
{
    struct hg_fs_record edge,child;int rc=hg_meta_txn_fs_first_child(tx,dir->u.inode.oid,&edge);
    if(rc==-ENOENT)return dir->u.inode.subdirectories?-EUCLEAN:0;
    if(rc)return rc;
    rc=relationship(tx,&edge,&child);if(rc)return rc;
    if(child.u.inode.type==HG_FS_DIRECTORY && !dir->u.inode.subdirectories)return -EUCLEAN;
    return business(tx,HG_FS_NS_NOT_EMPTY);
}
static void lose_alias(struct hg_fs_inode *i,struct hg_fs_time time)
{
    --i->ordinary_links;touch(i,time,false);
    if(!i->ordinary_links){i->lifecycle=HG_FS_RETAINED;if(i->type==HG_FS_DIRECTORY){i->has_parent=false;i->parent=(struct hg_fs_oid){0};}}
}
static int remove_prepare(struct hg_meta_txn *tx,const struct RaftCmd *cmd,struct hg_fs_namespace_plan *plan)
{
    const struct RaftFsRemoveTxn *t=&cmd->u.fs_remove;bool directory=cmd->op_type==HG_OP_FS_RMDIR;
    int rc=hg_fs_volume_require_initialized(tx,t->cluster_id);if(rc)return rc;
    struct hg_fs_key key={.kind=HG_FS_VOLUME,.u.volume_id=t->parent.origin_volume_id};struct hg_fs_record volume,p,edge,child;
    rc=hg_meta_txn_fs_get(tx,&key,&volume);if(rc)return rc==-ENOENT?business(tx,HG_FS_ORIGIN_MISSING):rc;
    rc=parent(tx,t->parent,&p);if(rc)return rc;
    if((t->conditions & 1) && t->expected_parent!=p.u.inode.generation)return business(tx,HG_FS_PARENT_STALE);
    rc=dentry(tx,t->parent,&t->name,&edge);if(rc)return rc==-ENOENT?business(tx,HG_FS_NS_SOURCE_MISSING):rc;
    if(edge.u.entry.child.inode_id==HG_FS_ROOT_INODE)return business(tx,HG_FS_NS_ROOT);
    if(edge.u.entry.child.origin_volume_id!=t->parent.origin_volume_id)return business(tx,HG_FS_NS_CROSS_ORIGIN);
    rc=relationship(tx,&edge,&child);if(rc)return rc;
    if((t->conditions & 2) && !hg_fs_oid_equal(t->expected_child,child.u.inode.oid))return business(tx,HG_FS_NS_CHILD_CHANGED);
    if((t->conditions & 4) && t->expected_child_generation!=child.u.inode.generation)return business(tx,HG_FS_TARGET_STALE);
    if((child.u.inode.type==HG_FS_DIRECTORY)!=directory)return business(tx,HG_FS_NS_TYPE);
    if(directory){rc=empty_directory(tx,&child);if(rc)return rc;if(!p.u.inode.subdirectories)return -EUCLEAN;}
    if(p.u.inode.generation==UINT64_MAX || child.u.inode.generation==UINT64_MAX)return business(tx,HG_FS_GENERATION_EXHAUSTED);
    struct hg_fs_record after=child;lose_alias(&after.u.inode,t->changed);
    add(plan,&edge,NULL);edge.kind=HG_FS_ALIAS;add(plan,&edge,NULL);add(plan,&child,&after);
    struct hg_fs_record updated=p;touch(&updated.u.inode,t->changed,true);if(directory)--updated.u.inode.subdirectories;add(plan,&p,&updated);
    plan->result=(struct hg_fs_namespace_result){.oid=child.u.inode.oid,.generation=after.u.inode.generation,.source_generation=updated.u.inode.generation,
        .relationship_generation=edge.u.entry.generation,.changed=true,.removed=true,.lifecycle=after.u.inode.lifecycle};return 0;
}
int hg_fs_namespace_prepare(struct hg_meta_txn *tx,const struct RaftCmd *cmd,struct hg_fs_namespace_plan *plan)
{
    if(!cmd)return -EINVAL;
    uint64_t cluster;const uint8_t *request;size_t request_length;hg_fs_namespace_identity(cmd,&cluster,&request,&request_length);
    if(!plan || !hg_fs_namespace_valid(cmd,cluster))return -EINVAL;
    if(cmd->op_type==HG_OP_FS_UNLINK || cmd->op_type==HG_OP_FS_RMDIR)return remove_prepare(tx,cmd,plan);
    bool replace=cmd->op_type==HG_OP_FS_RENAME_REPLACE,rename=replace || cmd->op_type==HG_OP_FS_RENAME;
    const struct RaftFsLinkTxn *l=&cmd->u.fs_link;const struct RaftFsRenameTxn *r=replace?&cmd->u.fs_replace.common:&cmd->u.fs_rename;
    struct hg_fs_oid spid=rename?r->source_parent:l->parent,dpid=rename?r->destination_parent:l->parent;
    int rc=hg_fs_volume_require_initialized(tx,cluster);if(rc)return rc;
    if(spid.origin_volume_id!=dpid.origin_volume_id || (!rename && l->target.origin_volume_id!=dpid.origin_volume_id))return business(tx,HG_FS_NS_CROSS_ORIGIN);
    struct hg_fs_key vk={.kind=HG_FS_VOLUME,.u.volume_id=spid.origin_volume_id};struct hg_fs_record volume,sp,dp,child,source,destination,victim={0};bool occupied=false;
    rc=hg_meta_txn_fs_get(tx,&vk,&volume);if(rc)return rc==-ENOENT?business(tx,HG_FS_ORIGIN_MISSING):rc;
    rc=parent(tx,spid,&sp);if(rc)return rc;bool same=hg_fs_oid_equal(spid,dpid);
    if(same)dp=sp;else {rc=parent(tx,dpid,&dp);if(rc)return rc;}
    if(rename) {
        if(((r->conditions & 1) && r->expected_source_parent!=sp.u.inode.generation) || ((r->conditions & 2) && r->expected_destination_parent!=dp.u.inode.generation))return business(tx,HG_FS_PARENT_STALE);
        rc=dentry(tx,spid,&r->source_name,&source);if(rc)return rc==-ENOENT?business(tx,HG_FS_NS_SOURCE_MISSING):rc;
        if(source.u.entry.child.inode_id==HG_FS_ROOT_INODE)return business(tx,HG_FS_NS_ROOT);
        rc=relationship(tx,&source,&child);if(rc)return rc;
        if((r->conditions & 4) && !hg_fs_oid_equal(r->expected_child,child.u.inode.oid))return business(tx,HG_FS_NS_CHILD_CHANGED);
        if((r->conditions & 8) && r->expected_child_generation!=child.u.inode.generation)return business(tx,HG_FS_TARGET_STALE);
    } else {
        if((l->conditions & 2) && l->expected_parent!=dp.u.inode.generation)return business(tx,HG_FS_PARENT_STALE);
        rc=get_inode(tx,l->target,&child);if(rc)return rc==-ENOENT?business(tx,HG_FS_TARGET_MISSING):rc;
        if(child.u.inode.lifecycle!=HG_FS_ACTIVE)return business(tx,HG_FS_NS_RETAINED);
        if(child.u.inode.oid.inode_id==HG_FS_ROOT_INODE)return business(tx,HG_FS_NS_ROOT);
        if(child.u.inode.type==HG_FS_DIRECTORY)return business(tx,HG_FS_NS_DIRECTORY_LINK);
        if(!child.u.inode.ordinary_links)return -EUCLEAN;
        if((l->conditions & 1) && l->expected_target!=child.u.inode.generation)return business(tx,HG_FS_TARGET_STALE);
    }
    const struct hg_fs_name *name=rename?&r->destination_name:&l->name;bool no_op=false;
    if(rename && same && source.u.entry.name.length==name->length && !memcmp(source.u.entry.name.bytes,name->bytes,name->length)) {destination=source;victim=child;occupied=true;no_op=true;}
    else {
        rc=dentry(tx,dpid,name,&destination);
        if(!rc) {
            occupied=true;
            if(destination.u.entry.child.inode_id==HG_FS_ROOT_INODE)return business(tx,HG_FS_NS_ROOT);
            rc=relationship(tx,&destination,&victim);if(rc)return rc;
            if(rename && hg_fs_oid_equal(child.u.inode.oid,victim.u.inode.oid)) {
                if(child.u.inode.type==HG_FS_DIRECTORY)return -EUCLEAN;
                no_op=true;
            } else if(!replace)return business(tx,HG_FS_NAME_EXISTS);
        } else if(rc!=-ENOENT)return rc;
    }
    if(replace) {
        const struct RaftFsReplaceTxn *z=&cmd->u.fs_replace;
        if((z->destination_presence==1 && occupied) || (z->destination_presence==2 && !occupied))return business(tx,HG_FS_NS_DESTINATION_STALE);
        if(occupied && (((z->destination_conditions & 1) && !hg_fs_oid_equal(z->expected_destination,victim.u.inode.oid)) ||
           ((z->destination_conditions & 2) && z->expected_destination_generation!=victim.u.inode.generation)))return business(tx,HG_FS_NS_DESTINATION_STALE);
    }
    plan->result=(struct hg_fs_namespace_result){.oid=child.u.inode.oid,.generation=child.u.inode.generation,
        .source_generation=rename?sp.u.inode.generation:0,.destination_generation=dp.u.inode.generation,
        .relationship_generation=no_op?destination.u.entry.generation:rename?source.u.entry.generation:1,.changed=!no_op};
    if(no_op)return 0;
    if(replace && occupied) {
        if((child.u.inode.type==HG_FS_DIRECTORY)!=(victim.u.inode.type==HG_FS_DIRECTORY))return business(tx,HG_FS_NS_TYPE);
        if(victim.u.inode.type==HG_FS_DIRECTORY){rc=empty_directory(tx,&victim);if(rc)return rc;}
        if(victim.u.inode.generation==UINT64_MAX)return business(tx,HG_FS_GENERATION_EXHAUSTED);
    }
    if(child.u.inode.generation==UINT64_MAX || sp.u.inode.generation==UINT64_MAX || dp.u.inode.generation==UINT64_MAX)return business(tx,HG_FS_GENERATION_EXHAUSTED);
    if(!rename && child.u.inode.ordinary_links==UINT64_MAX)return business(tx,HG_FS_NS_LINKS_EXHAUSTED);
    if(rename && source.u.entry.generation==UINT64_MAX)return business(tx,HG_FS_NS_REL_EXHAUSTED);
    bool directory=child.u.inode.type==HG_FS_DIRECTORY;
    /* Known source/victim directory edges establish a prior count lower bound,
     * including net-zero destination effects. Never hide inconsistent counts. */
    if(rename && directory && (!sp.u.inode.subdirectories ||
       (occupied && (same?sp.u.inode.subdirectories<2:!dp.u.inode.subdirectories))))return -EUCLEAN;
    if(rename && directory && !same) {
        if(!sp.u.inode.subdirectories)return -EUCLEAN;
        if(!occupied && dp.u.inode.subdirectories==UINT64_MAX)return business(tx,HG_FS_SUBDIRECTORIES_EXHAUSTED);
        rc=ancestry(tx,dpid,child.u.inode.oid,volume.u.volume.root);if(rc)return rc;
    }
    struct hg_fs_time time=rename?r->changed:l->changed;
    struct hg_fs_record updated=child;touch(&updated.u.inode,time,false);
    if(rename && directory && !same)updated.u.inode.parent=dpid;
    if(!rename)++updated.u.inode.ordinary_links;
    struct hg_fs_record edge={.kind=HG_FS_DENTRY,.u.entry={.parent=dpid,.child=child.u.inode.oid,.child_type=child.u.inode.type,
        .generation=rename?source.u.entry.generation+1:1,.name=*name}};
    if(rename){add(plan,&source,NULL);source.kind=HG_FS_ALIAS;add(plan,&source,NULL);}
    add(plan,occupied?&destination:NULL,&edge);
    if(occupied){struct hg_fs_record old_alias=destination;old_alias.kind=HG_FS_ALIAS;add(plan,&old_alias,NULL);}
    edge.kind=HG_FS_ALIAS;add(plan,NULL,&edge);add(plan,&child,&updated);
    if(occupied){struct hg_fs_record retired=victim;lose_alias(&retired.u.inode,time);add(plan,&victim,&retired);
        plan->result.has_replaced=true;plan->result.replaced=victim.u.inode.oid;plan->result.replaced_generation=retired.u.inode.generation;plan->result.replaced_lifecycle=retired.u.inode.lifecycle;}
    struct hg_fs_record parent_after=sp;touch(&parent_after.u.inode,time,true);
    if(rename && directory && (!same || occupied)) {
        if(!parent_after.u.inode.subdirectories)return -EUCLEAN;
        --parent_after.u.inode.subdirectories;
    }
    add(plan,&sp,&parent_after);
    if(!same){parent_after=dp;touch(&parent_after.u.inode,time,true);if(directory && !occupied)++parent_after.u.inode.subdirectories;add(plan,&dp,&parent_after);}
    plan->result.generation++;if(rename)plan->result.source_generation++;plan->result.destination_generation++;
    plan->result.relationship_generation=edge.u.entry.generation;return 0;
}
static void put(uint8_t *p,uint64_t x){for(unsigned i=0;i<8;++i)p[i]=x>>(56-8*i);}
static uint64_t get(const uint8_t *p){uint64_t x=0;for(unsigned i=0;i<8;++i)x=x<<8|p[i];return x;}
int hg_fs_namespace_stage(const struct RaftCmd *cmd,struct hg_meta_txn *tx)
{
    struct hg_fs_namespace_result r;int rc=hg_meta_txn_fs_namespace(tx,cmd,&r);if(rc)return rc<0?rc:0;
    bool legacy=cmd->op_type==HG_OP_FS_LINK || cmd->op_type==HG_OP_FS_RENAME;
    uint8_t bytes[104]={0};memcpy(bytes,legacy?"HGNS\0\1\0\0":"HGLR\0\1\0\0",8);rc=hg_fs_oid_encode(r.oid,bytes+8,16);if(rc)return rc;
    put(bytes+24,r.generation);put(bytes+32,r.source_generation);put(bytes+40,r.destination_generation);put(bytes+48,r.relationship_generation);bytes[56]=r.changed;
    if(!legacy){bytes[57]=r.removed;bytes[58]=r.has_replaced;bytes[59]=r.lifecycle;bytes[60]=r.replaced_lifecycle;
        if(r.has_replaced){rc=hg_fs_oid_encode(r.replaced,bytes+64,16);if(rc)return rc;put(bytes+80,r.replaced_generation);}}
    return hg_meta_txn_set_result(tx,0,bytes,legacy?64:104);
}
int hg_fs_namespace_result_decode(const void *bytes,size_t n,struct hg_fs_namespace_result *out)
{
    if(!bytes || !out || n!=64 || memcmp(bytes,"HGNS\0\1\0\0",8))return -EBADMSG;
    const uint8_t *p=bytes;struct hg_fs_namespace_result r={0};if(hg_fs_oid_decode(p+8,16,&r.oid) || r.oid.inode_id==HG_FS_ROOT_INODE)return -EBADMSG;
    r.generation=get(p+24);r.source_generation=get(p+32);r.destination_generation=get(p+40);r.relationship_generation=get(p+48);
    if(!r.generation || !r.destination_generation || !r.relationship_generation || p[56]>1 || (p[56] && (r.generation<2 || r.destination_generation<2)))return -EBADMSG;
    for(unsigned i=57;i<64;++i)if(p[i])return -EBADMSG;
    r.changed=p[56];if(!r.source_generation && (!r.changed || r.relationship_generation!=1))return -EBADMSG;
    if(r.source_generation && r.changed && (r.source_generation<2 || r.relationship_generation<2))return -EBADMSG;
    *out=r;return 0;
}
void hg_fs_namespace_progress(unsigned staged){(void)staged;}

int hg_fs_lifecycle_result_decode(const void *bytes,size_t n,struct hg_fs_namespace_result *out)
{
    if(!bytes || !out || n!=104 || memcmp(bytes,"HGLR\0\1\0\0",8))return -EBADMSG;
    const uint8_t *p=bytes;struct hg_fs_namespace_result r={0};
    if(hg_fs_oid_decode(p+8,16,&r.oid) || r.oid.inode_id==HG_FS_ROOT_INODE)return -EBADMSG;
    r.generation=get(p+24);r.source_generation=get(p+32);r.destination_generation=get(p+40);r.relationship_generation=get(p+48);
    if(p[56]>1 || p[57]>1 || p[58]>1 || p[59]>HG_FS_RETAINED || p[60]>HG_FS_RETAINED)return -EBADMSG;
    r.changed=p[56];r.removed=p[57];r.has_replaced=p[58];r.lifecycle=p[59];r.replaced_lifecycle=p[60];
    for(unsigned i=61;i<64;++i)if(p[i])return -EBADMSG;
    for(unsigned i=88;i<104;++i)if(p[i])return -EBADMSG;
    if(!r.generation || !r.source_generation || !r.relationship_generation || (r.changed && (r.generation<2 || r.source_generation<2)))return -EBADMSG;
    if(r.removed){if(!r.changed || r.has_replaced || r.destination_generation)return -EBADMSG;}
    else if(r.lifecycle || !r.destination_generation || (r.changed && (r.destination_generation<2 || r.relationship_generation<2)))return -EBADMSG;
    if(r.has_replaced){if(!r.changed || hg_fs_oid_decode(p+64,16,&r.replaced) || r.replaced.inode_id==HG_FS_ROOT_INODE || hg_fs_oid_equal(r.oid,r.replaced))return -EBADMSG;
        r.replaced_generation=get(p+80);if(r.replaced_generation<2)return -EBADMSG;}
    else {for(unsigned i=64;i<88;++i)if(p[i])return -EBADMSG;if(r.replaced_lifecycle)return -EBADMSG;}
    *out=r;return 0;
}
