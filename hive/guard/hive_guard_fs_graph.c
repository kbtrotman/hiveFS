#include "hive_guard_fs_graph.h"
#include "hive_guard_fs_codec.h"
#include "hive_guard_allocation.h"
#include "hive_guard_txn_internal.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

struct node { size_t parent; uint64_t links, subdirs; unsigned char color; };
static uint64_t get64(const uint8_t *p)
{uint64_t n=0;for(unsigned i=0;i<8;++i)n=n<<8|p[i];return n;}
static int order(const void *a,size_t n,const void *b,size_t m)
{int c=memcmp(a,b,n<m?n:m);return c?c:(n>m)-(n<m);}
static size_t find(const struct hg_snapshot_record *r,size_t n,const void *key,size_t length)
{
    size_t lo=0,hi=n;
    while(lo<hi){size_t mid=lo+(hi-lo)/2;int c=order(r[mid].key,r[mid].key_length,key,length);if(c<0)lo=mid+1;else hi=mid;}
    return lo<n && !order(r[lo].key,r[lo].key_length,key,length)?lo:n;
}
static int lookup(const struct hg_snapshot_record *rows,size_t n,const struct hg_fs_key *key,
                  struct hg_fs_record *out,size_t *index)
{
    uint8_t bytes[HG_FS_MAX_KEY];size_t length;
    int rc=hg_fs_key_encode(key,bytes,sizeof(bytes),&length);if(rc)return rc;
    size_t i=find(rows,n,bytes,length);if(i==n)return -EUCLEAN;
    rc=hg_fs_record_decode(rows[i].key,rows[i].key_length,rows[i].value,rows[i].length,out);
    if(!rc && index)*index=i;
    return rc;
}
static int inode(const struct hg_snapshot_record *rows,size_t n,struct hg_fs_oid oid,
                 struct hg_fs_record *out,size_t *index)
{
    struct hg_fs_key k={.kind=HG_FS_INODE,.u.inode=oid};return lookup(rows,n,&k,out,index);
}
static int authority(const struct hg_snapshot_record *rows,size_t n,uint64_t cluster,
                     uint8_t kind,uint64_t origin,uint64_t identity)
{
    uint8_t key[9+HG_ALLOCATION_NAME_SIZE];memcpy(key,"\0HGTX\1\4\0\30",9);
    struct hg_allocation_scope s={kind,cluster,origin};
    int rc=hg_allocation_name(&s,key+9);if(rc)return rc;
    size_t i=find(rows,n,key,sizeof(key));if(i==n)return -EUCLEAN;
    rc=hg_meta_counter_record_validate(key,sizeof(key),rows[i].value,rows[i].length,cluster);
    return rc?rc:identity<=get64(rows[i].value+24)?0:-EUCLEAN;
}
static int counterpart(const struct hg_snapshot_record *rows,size_t n,const struct hg_fs_record *r)
{
    struct hg_fs_record other=*r;other.kind=r->kind==HG_FS_DENTRY?HG_FS_ALIAS:HG_FS_DENTRY;
    uint8_t k[HG_FS_MAX_KEY],v[HG_FS_MAX_VALUE];size_t kn,vn;
    int rc=hg_fs_record_encode(&other,k,sizeof(k),&kn,v,sizeof(v),&vn);if(rc)return rc;
    size_t i=find(rows,n,k,kn);
    return i<n && rows[i].length==vn && !memcmp(rows[i].value,v,vn)?0:-EUCLEAN;
}
int hg_fs_graph_validate(const struct hg_snapshot_record *rows,size_t n,uint64_t cluster,
                         struct hg_fs_graph_info *out)
{
    if(!rows || !cluster || n>HG_SNAPSHOT_MAX_RECORDS)return -EINVAL;
    struct node *nodes=calloc(n?n:1,sizeof(*nodes));if(!nodes)return -ENOMEM;
    struct hg_fs_graph_info info={0};size_t anchors=0;int rc=0;
    for(size_t i=0;i<n && !rc;++i) {
        const struct hg_snapshot_record *s=&rows[i];struct hg_fs_record r,found;
        if(!s->key || !s->key_length || s->key_length>HG_META_MAX_KEY ||
           (!s->value && s->length) || s->length>HG_META_MAX_VALUE ||
           (i && order(rows[i-1].key,rows[i-1].key_length,s->key,s->key_length)>=0)){rc=-EBADMSG;break;}
        if(s->key_length<5 || memcmp(s->key,"\0HGFS",5))continue;
        rc=hg_fs_record_decode(s->key,s->key_length,s->value,s->length,&r);if(rc)break;
        info.initialized=true;
        switch(r.kind) {
        case HG_FS_VOLUME: {
            ++info.volumes;
            rc=authority(rows,n,cluster,HG_ALLOC_VOLUME,0,r.u.volume.volume_id);
            if(!rc)rc=inode(rows,n,r.u.volume.root,&found,NULL);
            if(!rc && (found.u.inode.type!=HG_FS_DIRECTORY || found.u.inode.lifecycle!=HG_FS_ACTIVE))rc=-EUCLEAN;
            break;
        }
        case HG_FS_INODE: {
            struct hg_fs_inode *in=&r.u.inode;++info.inodes;
            struct hg_fs_key k={.kind=HG_FS_VOLUME,.u.volume_id=in->oid.origin_volume_id};
            rc=lookup(rows,n,&k,&found,NULL);
            if(!rc && in->oid.inode_id!=HG_FS_ROOT_INODE)
                rc=authority(rows,n,cluster,HG_ALLOC_INODE,in->oid.origin_volume_id,in->oid.inode_id);
            if(rc)break;
            if(in->lifecycle==HG_FS_RETAINED)break;
            if(in->type==HG_FS_DIRECTORY) {
                if(in->parent.origin_volume_id!=in->oid.origin_volume_id){rc=-EOPNOTSUPP;break;}
                size_t p;rc=inode(rows,n,in->parent,&found,&p);
                if(!rc && (found.u.inode.type!=HG_FS_DIRECTORY || found.u.inode.lifecycle!=HG_FS_ACTIVE))rc=-EUCLEAN;
                if(!rc)nodes[i].parent=p;
            } else if(!in->ordinary_links)rc=-EUCLEAN; /* An active orphan is corruption, not retained. */
            break;
        }
        case HG_FS_DENTRY: case HG_FS_ALIAS: {
            struct hg_fs_entry *e=&r.u.entry;
            if(e->parent.origin_volume_id!=e->child.origin_volume_id){rc=-EOPNOTSUPP;break;}
            if(e->child.inode_id==HG_FS_ROOT_INODE){rc=-EOPNOTSUPP;break;}
            rc=counterpart(rows,n,&r);if(rc)break;
            size_t p,ch;rc=inode(rows,n,e->parent,&found,&p);
            if(!rc && (found.u.inode.type!=HG_FS_DIRECTORY || found.u.inode.lifecycle!=HG_FS_ACTIVE))rc=-EUCLEAN;
            if(!rc)rc=inode(rows,n,e->child,&found,&ch);
            if(!rc && (found.u.inode.type!=e->child_type || found.u.inode.lifecycle!=HG_FS_ACTIVE))rc=-EUCLEAN;
            if(!rc && found.u.inode.type==HG_FS_DIRECTORY && !hg_fs_oid_equal(found.u.inode.parent,e->parent))rc=-EUCLEAN;
            if(rc)break;
            if(r.kind==HG_FS_DENTRY){++info.dentries;++nodes[ch].links;if(e->child_type==HG_FS_DIRECTORY)++nodes[p].subdirs;}
            else ++info.aliases;
            break;
        }
        case HG_FS_ANCHOR: {
            ++anchors;
            if(r.u.anchor.cluster_id!=cluster){rc=-EXDEV;break;}
            struct hg_fs_key k={.kind=HG_FS_VOLUME,.u.volume_id=r.u.anchor.root.origin_volume_id};
            rc=lookup(rows,n,&k,&found,NULL);
            if(!rc && !hg_fs_oid_equal(found.u.volume.root,r.u.anchor.root))rc=-EUCLEAN;
            break;
        }
        }
    }
    if(!rc && info.initialized && (anchors!=1 || !info.volumes || !info.inodes))rc=-EUCLEAN;
    /* Every active directory has at most one ordinary parent, and all chains end at
     * their self-parent volume root. Iterative tri-color traversal visits each
     * directory once; no depth cap, recursion or repeated ancestor walks. */
    for(size_t i=0;i<n && !rc;++i) {
        if(rows[i].key_length<7 || memcmp(rows[i].key,"\0HGFS\1\2",7))continue;
        struct hg_fs_record r;rc=hg_fs_record_decode(rows[i].key,rows[i].key_length,rows[i].value,rows[i].length,&r);if(rc)break;
        if(nodes[i].links!=r.u.inode.ordinary_links || nodes[i].subdirs!=r.u.inode.subdirectories){rc=-EUCLEAN;break;}
        if(r.u.inode.lifecycle==HG_FS_RETAINED || r.u.inode.type!=HG_FS_DIRECTORY || nodes[i].color==2)continue;
        size_t cur=i;
        while(nodes[cur].color==0) {
            nodes[cur].color=1;
            if(nodes[cur].parent==cur){nodes[cur].color=2;break;}
            cur=nodes[cur].parent;
        }
        if(nodes[cur].color==1){rc=-ELOOP;break;}
        cur=i;
        while(nodes[cur].color==1){nodes[cur].color=2;cur=nodes[cur].parent;}
    }
    free(nodes);if(!rc && out)*out=info;return rc;
}
