#include "hive_guard_fs_read.h"
#include "hive_guard_kv_internal.h"
#include <errno.h>
#include <inttypes.h>
#include <openssl/evp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct cursor {uint64_t cluster,generation;struct hg_fs_oid directory;struct hg_fs_name name;};
static uint64_t get(const uint8_t *p,unsigned n){uint64_t x=0;for(unsigned i=0;i<n;++i)x=x<<8|p[i];return x;}
static void put(uint8_t *p,uint64_t x,unsigned n){for(unsigned i=0;i<n;++i)p[i]=x>>(8*(n-i-1));}
static int sha(const void *b,size_t n,uint8_t out[32])
{unsigned size;return EVP_Digest(b,n,out,&size,EVP_sha256(),NULL) && size==32?0:-EIO;}
static int decode_cursor(const struct hg_fs_read_request *q,struct cursor *out)
{
    const uint8_t *p=q->cursor;size_t n=q->cursor_length;
    if(n<107 || n>HG_FS_READ_CURSOR_MAX || memcmp(p,"HGFC",4) || get(p+6,2))return -EBADMSG;
    if(get(p+4,2)!=1)return -EPROTONOSUPPORT;
    size_t name=get(p+40,2);if(!name || name>HG_FS_NAME_MAX || n!=106+name)return -EBADMSG;
    uint8_t hash[32];int rc=sha(p,n-32,hash);if(rc)return rc;
    if(memcmp(hash,p+n-32,32))return -EBADMSG;
    struct cursor c={.cluster=get(p+8,8),.generation=get(p+32,8)};
    if(!c.generation || hg_fs_oid_decode(p+16,16,&c.directory))return -EBADMSG;
    c.name.length=name;memcpy(c.name.bytes,p+74,name);if(hg_fs_name_validate(&c.name))return -EBADMSG;
    if(c.cluster!=q->cluster_id || !hg_fs_oid_equal(c.directory,q->oid) || memcmp(p+42,q->context,32))return -EXDEV;
    *out=c;return 0;
}
static int encode_cursor(const struct hg_fs_read_request *q,struct hg_fs_read_result *out)
{
    const struct hg_fs_name *name=&out->entries[out->count-1].name;size_t n=106+name->length;uint8_t *p=out->cursor;
    memcpy(p,"HGFC\0\1\0\0",8);put(p+8,q->cluster_id,8);
    int rc=hg_fs_oid_encode(q->oid,p+16,16);if(rc)return rc;
    put(p+32,out->generation,8);put(p+40,name->length,2);memcpy(p+42,q->context,32);memcpy(p+74,name->bytes,name->length);
    rc=sha(p,n-32,p+n-32);if(!rc)out->cursor_length=n;return rc;
}
int hg_fs_read_validate(const struct hg_fs_read_request *q)
{
    if(!q || !q->cluster_id)return -EINVAL;
    switch(q->kind) {
    case HG_FS_READ_LINK:case HG_FS_READ_OBJECT:return hg_fs_oid_valid(q->oid)?0:-EINVAL;
    case HG_FS_READ_VOLUME:return q->volume_id?0:-EINVAL;
    case HG_FS_READ_ANCHOR:return 0;
    case HG_FS_READ_CHILD:return hg_fs_oid_valid(q->oid)?hg_fs_name_validate(&q->name):-EINVAL;
    case HG_FS_READ_PAGE:
        if(q->extended)return -EOPNOTSUPP;
        if(!hg_fs_oid_valid(q->oid))return -EINVAL;
        if(!q->limit || q->limit>HG_FS_READ_ENTRIES || q->byte_limit<HG_FS_READ_ENTRY_JSON || q->byte_limit>HG_FS_READ_PAGE_JSON)return -E2BIG;
        if(q->cursor_length){struct cursor c;return decode_cursor(q,&c);}
        return 0;
    default:return -EOPNOTSUPP;
    }
}
int hg_fs_read_entry_json(const struct hg_fs_basic_entry *e,char *out,size_t capacity)
{
    if(!e || !out || hg_fs_name_validate(&e->name) || !hg_fs_oid_valid(e->child) ||
       !hg_fs_type_valid(e->type))return -EINVAL;
    char hex[2*HG_FS_NAME_MAX+1];
    for(unsigned i=0;i<e->name.length;++i)sprintf(hex+2*i,"%02x",e->name.bytes[i]);
    hex[2*e->name.length]=0;
    int n=snprintf(out,capacity,"{\"name_hex\":\"%s\",\"child\":{\"origin_volume_id\":%"PRIu64",\"inode_id\":%"PRIu64"},\"type\":%u}",
        hex,e->child.origin_volume_id,e->child.inode_id,e->type);
    return n<0 || (size_t)n>=capacity?-E2BIG:n;
}
static int record(rocksdb_t *db,rocksdb_readoptions_t *ro,const struct hg_fs_key *key,struct hg_fs_record *out)
{
    uint8_t bytes[HG_FS_MAX_KEY];size_t length;
    int rc=hg_fs_key_encode(key,bytes,sizeof(bytes),&length);if(rc)return rc;
    char *error=NULL;rocksdb_pinnableslice_t *v=rocksdb_get_pinned(db,ro,(const char *)bytes,length,&error);
    if(error){rocksdb_free(error);if(v)rocksdb_pinnableslice_destroy(v);return -EIO;}
    if(!v)return -ENOENT;
    size_t n;const char *value=rocksdb_pinnableslice_value(v,&n);
    rc=hg_fs_record_decode(bytes,length,value,n,out);rocksdb_pinnableslice_destroy(v);return rc?-EUCLEAN:0;
}
static int inode(rocksdb_t *db,rocksdb_readoptions_t *ro,struct hg_fs_oid oid,struct hg_fs_record *out)
{struct hg_fs_key k={.kind=HG_FS_INODE,.u.inode=oid};return record(db,ro,&k,out);}
static bool same_prefix(rocksdb_iterator_t *it,const uint8_t *prefix,size_t length)
{
    if(!rocksdb_iter_valid(it))return false;
    size_t n;const char *k=rocksdb_iter_key(it,&n);return n>=length && !memcmp(k,prefix,length);
}
static int iterator_error(rocksdb_iterator_t *it)
{char *error=NULL;rocksdb_iter_get_error(it,&error);if(!error)return 0;rocksdb_free(error);return -EIO;}
static int anchor(rocksdb_t *db,rocksdb_readoptions_t *ro,uint64_t cluster,struct hg_fs_record *out)
{
    struct hg_fs_key k={.kind=HG_FS_ANCHOR,.u.cluster_id=cluster};int rc=record(db,ro,&k,out);
    if(rc==-ENOENT) {
        rocksdb_iterator_t *it=rocksdb_create_iterator(db,ro);if(!it)return -ENOMEM;
        rocksdb_iter_seek(it,"\0HGFS",5);
        bool initialized=same_prefix(it,(const uint8_t *)"\0HGFS",5);rc=iterator_error(it);rocksdb_iter_destroy(it);
        return rc?rc:initialized?-EUCLEAN:-ENODATA;
    }
    if(rc)return rc;
    struct hg_fs_record volume,root;k=(struct hg_fs_key){.kind=HG_FS_VOLUME,.u.volume_id=out->u.anchor.root.origin_volume_id};
    rc=record(db,ro,&k,&volume);if(rc)return rc==-ENOENT?-EUCLEAN:rc;
    if(!hg_fs_oid_equal(volume.u.volume.root,out->u.anchor.root))return -EUCLEAN;
    rc=inode(db,ro,out->u.anchor.root,&root);if(rc)return rc==-ENOENT?-EUCLEAN:rc;
    return root.u.inode.type==HG_FS_DIRECTORY?0:-EUCLEAN;
}
static int page(rocksdb_t *db,rocksdb_readoptions_t *ro,const struct hg_fs_read_request *q,struct hg_fs_read_result *out)
{
    struct hg_fs_record parent;int rc=inode(db,ro,q->oid,&parent);if(rc)return rc;
    if(parent.u.inode.lifecycle!=HG_FS_ACTIVE)return -ESTALE;
    if(parent.u.inode.type!=HG_FS_DIRECTORY)return -ENOTDIR;
    out->generation=parent.u.inode.generation;
    uint8_t prefix[HG_FS_PARENT_PREFIX],key[HG_FS_MAX_KEY];size_t prefix_length,key_length;
    rc=hg_fs_prefix_encode(HG_FS_DENTRY,q->oid,prefix,sizeof(prefix),&prefix_length);if(rc)return rc;
    memcpy(key,prefix,prefix_length);key_length=prefix_length;
    if(q->cursor_length) {
        struct cursor c;rc=decode_cursor(q,&c);if(rc)return rc;
        if(c.generation!=out->generation)return -ESTALE;
        struct hg_fs_key k={.kind=HG_FS_DENTRY,.u.dentry={q->oid,c.name}};
        rc=hg_fs_key_encode(&k,key,sizeof(key),&key_length);if(rc)return rc;
    }
    rocksdb_iterator_t *it=rocksdb_create_iterator(db,ro);if(!it)return -ENOMEM;
    rocksdb_iter_seek(it,(const char *)key,key_length);
    if(q->cursor_length && rocksdb_iter_valid(it)) {
        size_t n;const char *current=rocksdb_iter_key(it,&n);
        if(n==key_length && !memcmp(current,key,n))rocksdb_iter_next(it);
    }
    out->entries_bytes=2; /* JSON array brackets */
    while(!rc && same_prefix(it,prefix,prefix_length)) {
        size_t kn,vn;const char *k=rocksdb_iter_key(it,&kn),*v=rocksdb_iter_value(it,&vn);struct hg_fs_record r;
        if(hg_fs_record_decode(k,kn,v,vn,&r) || r.kind!=HG_FS_DENTRY ||
           r.u.entry.child.origin_volume_id!=q->oid.origin_volume_id || r.u.entry.child.inode_id==HG_FS_ROOT_INODE){rc=-EUCLEAN;break;}
        struct hg_fs_basic_entry e={r.u.entry.name,r.u.entry.child,r.u.entry.child_type};char json[HG_FS_READ_ENTRY_JSON];
        int bytes=hg_fs_read_entry_json(&e,json,sizeof(json));if(bytes<0){rc=bytes;break;}
        size_t needed=(size_t)bytes+(out->count?1:0);
        if(out->count==q->limit || needed>q->byte_limit-out->entries_bytes){out->more=true;break;}
        out->entries[out->count++]=e;out->entries_bytes+=needed;rocksdb_iter_next(it);
    }
    if(!rc)rc=iterator_error(it);
    rocksdb_iter_destroy(it);
    if(!rc && out->more)rc=out->count?encode_cursor(q,out):-E2BIG;
    return rc;
}
int hg_fs_read_execute(const struct hg_fs_read_request *q,struct hg_fs_read_result *out)
{
    if(!out)return -EINVAL;
    int rc=hg_fs_read_validate(q);if(rc)return rc;
    if(hg_kv_metadata_owned())return -EDEADLK;
    rocksdb_t *db=hg_kv_metadata_lock();
    rc=!db?-ENODEV:hg_kv_metadata_state()!=HG_KV_META_READY?-EUCLEAN:0;
    const rocksdb_snapshot_t *snapshot=rc?NULL:rocksdb_create_snapshot(db);if(!rc && !snapshot)rc=-ENOMEM;
    hg_kv_metadata_unlock();if(rc)return rc;
    rocksdb_readoptions_t *ro=rocksdb_readoptions_create();if(!ro){rocksdb_release_snapshot(db,snapshot);return -ENOMEM;}
    rocksdb_readoptions_set_snapshot(ro,snapshot);struct hg_fs_read_result result={0};
    switch(q->kind) {
    case HG_FS_READ_LINK:
        rc=inode(db,ro,q->oid,&result.record);if(!rc && result.record.u.inode.type!=HG_FS_SYMLINK)rc=-ENOLINK;break;
    case HG_FS_READ_OBJECT:rc=inode(db,ro,q->oid,&result.record);break;
    case HG_FS_READ_VOLUME: {
        struct hg_fs_key k={.kind=HG_FS_VOLUME,.u.volume_id=q->volume_id};rc=record(db,ro,&k,&result.record);
        if(!rc){struct hg_fs_record root;rc=inode(db,ro,result.record.u.volume.root,&root);
            if(rc==-ENOENT)rc=-EUCLEAN;
            if(!rc && (root.u.inode.type!=HG_FS_DIRECTORY || root.u.inode.lifecycle!=HG_FS_ACTIVE))rc=-EUCLEAN;}
        break;
    }
    case HG_FS_READ_ANCHOR:rc=anchor(db,ro,q->cluster_id,&result.record);break;
    case HG_FS_READ_CHILD: {
        struct hg_fs_record parent;rc=inode(db,ro,q->oid,&parent);if(rc)break;
        if(parent.u.inode.lifecycle!=HG_FS_ACTIVE){rc=-ESTALE;break;}
        if(parent.u.inode.type!=HG_FS_DIRECTORY){rc=-ENOTDIR;break;}
        struct hg_fs_key k={.kind=HG_FS_DENTRY,.u.dentry={q->oid,q->name}};struct hg_fs_record entry;
        rc=record(db,ro,&k,&entry);if(rc)break;
        result.dentry=entry.u.entry;
        if(entry.u.entry.child.origin_volume_id!=q->oid.origin_volume_id || entry.u.entry.child.inode_id==HG_FS_ROOT_INODE){rc=-EUCLEAN;break;}
        rc=inode(db,ro,entry.u.entry.child,&result.record);if(rc==-ENOENT)rc=-EUCLEAN;
        if(!rc && entry.u.entry.child_type!=result.record.u.inode.type)rc=-EUCLEAN;
        if(!rc && result.record.u.inode.lifecycle!=HG_FS_ACTIVE)rc=-EUCLEAN;
        if(!rc && result.record.u.inode.type==HG_FS_DIRECTORY && !hg_fs_oid_equal(result.record.u.inode.parent,q->oid))rc=-EUCLEAN;
        break;
    }
    case HG_FS_READ_PAGE:rc=page(db,ro,q,&result);break;
    }
    rocksdb_readoptions_destroy(ro);rocksdb_release_snapshot(db,snapshot);
    if(!rc)*out=result;
    return rc;
}
