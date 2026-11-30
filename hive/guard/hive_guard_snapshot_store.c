#include "hive_guard_snapshot_store.h"
#include "hive_guard_txn_internal.h"
#include "hive_guard_kv_internal.h"
#include "hive_guard_metadata.h"
#include "hive_guard_fs_codec.h"
#include "hive_guard_fs_graph.h"
#include <errno.h>
#include <openssl/evp.h>
#include <stdlib.h>
#include <string.h>

static uint64_t get(const uint8_t *p,unsigned n)
{uint64_t x=0;for(unsigned i=0;i<n;++i)x=x<<8|p[i];return x;}
static void put(uint8_t *p,uint64_t x,unsigned n)
{for(unsigned i=0;i<n;++i)p[i]=x>>(8*(n-i-1));}
static int sha(const void *p,size_t n,uint8_t out[32])
{unsigned size=0;return EVP_Digest(p,n,out,&size,EVP_sha256(),NULL) && size==32?0:-EIO;}
static int order(const void *a,size_t na,const void *b,size_t nb)
{int rc=memcmp(a,b,na<nb?na:nb);return rc?rc:(na>nb)-(na<nb);}
int hg_snapshot_record_class(const void *key,size_t n,const void *value,size_t length,uint64_t cluster)
{
    const uint8_t *k=key,*v=value;
    if(!k || !n || n>HG_META_MAX_KEY || (!v && length))return -EBADMSG;
    if(n>=2 && !memcmp(k,"ed",2))return n==10 && length && length<=4u*1024u*1024u?0:-EBADMSG;
    if(n>=2 && !memcmp(k,"ea",2))return n==6 && length==4?0:-EBADMSG;
    if(length>HG_META_MAX_VALUE)return -E2BIG;
    if(n>=5 && !memcmp(k,"\0HGFS",5)) {
        struct hg_fs_record record;
        int rc=hg_fs_record_decode(key,n,value,length,&record);
        if(!rc && record.kind==HG_FS_ANCHOR && record.u.anchor.cluster_id!=cluster)rc=-EXDEV;
        return rc?rc:1;
    }
    if(n>=5 && !memcmp(k,HG_META_CONTROL_PREFIX,5)) {
        if(n<7 || k[5]!=1 || k[6]<1 || k[6]>5)return -EPROTONOSUPPORT;
        if(k[6]==4){int rc=hg_meta_counter_record_validate(key,n,value,length,cluster);if(rc)return rc;}
        return 1;
    }
    if(n>=2 && !memcmp(k,"gs",2)) {
        if(n<15 || memcmp(k,"gs\0\1",4) || get(k+4,8)!=cluster || get(k+12,2)!=n-14 || n-14>=64 ||
           length<8 || memcmp(v,"HGSV\0\1",6) || get(v+6,2)!=length-8 || length-8>=256 ||
           memchr(k+14,0,n-14) || memchr(v+8,0,length-8))return -EBADMSG;
        char name[64]={0},text[256]={0};memcpy(name,k+14,n-14);memcpy(text,v+8,length-8);
        return hg_guard_setting_key_is_valid(name) && hg_guard_setting_value_is_valid(text)?1:-EBADMSG;
    }
    return -EOPNOTSUPP;
}
void hg_snapshot_view_close(struct hg_snapshot_view *v)
{free(v->records);memset(v,0,sizeof(*v));}
int hg_snapshot_decode(const void *bytes,size_t length,uint64_t cluster,const uint8_t group[32],struct hg_snapshot_view *out)
{
    if(!bytes || !group || !out || !cluster || length<HG_SNAPSHOT_HEADER+32 || length>HG_SNAPSHOT_MAX_BYTES)return -EMSGSIZE;
    const uint8_t *b=bytes;uint8_t hash[32];struct hg_snapshot_view v={0};
    if(memcmp(b,"HGRS",4) || get(b+6,2))return -EBADMSG;
    if(get(b+4,2)!=1 && get(b+4,2)!=2 && get(b+4,2)!=3 && get(b+4,2)!=4 && get(b+4,2)!=5 && get(b+4,2)!=6 && get(b+4,2)!=7)return -EPROTONOSUPPORT;
    if(get(b+8,8)!=cluster || memcmp(b+56,group,32))return -EXDEV;
    v.cluster=cluster;memcpy(v.group,group,32);
    v.checkpoint=(struct hg_meta_position){get(b+16,8),get(b+24,8)};
    v.metadata=(struct hg_meta_position){get(b+32,8),get(b+40,8)};
    v.count=get(b+48,4);
    if(!v.checkpoint.term || !v.checkpoint.index || v.checkpoint.index==UINT64_MAX || (!v.metadata.term!=!v.metadata.index) ||
       v.metadata.term>v.checkpoint.term || v.metadata.index>v.checkpoint.index ||
       v.count<2 || v.count>HG_SNAPSHOT_MAX_RECORDS || get(b+52,4)!=length-HG_SNAPSHOT_HEADER-32)return -EBADMSG;
    int rc=sha(b,length-32,hash);
    if(rc || memcmp(hash,b+length-32,32))return rc?rc:-EBADMSG;
    v.records=calloc(v.count,sizeof(*v.records));if(!v.records)return -ENOMEM;
    size_t cursor=HG_SNAPSHOT_HEADER,end=length-32;
    for(size_t i=0;i<v.count;++i) {
        if(end-cursor<8){rc=-EMSGSIZE;break;}
        struct hg_snapshot_record *r=&v.records[i];r->key_length=get(b+cursor,4);r->length=get(b+cursor+4,4);cursor+=8;
        if(r->key_length>end-cursor || r->length>end-cursor-r->key_length){rc=-EMSGSIZE;break;}
        r->key=b+cursor;r->value=r->key+r->key_length;cursor+=r->key_length+r->length;
        rc=hg_snapshot_record_class(r->key,r->key_length,r->value,r->length,cluster);
        if(rc!=1){rc=rc<0?rc:-EBADMSG;break;}rc=0;
        if(get(b+4,2)<7 && r->key_length>=7 && !memcmp(r->key,"\0HGFS\1\2",7) && r->length>6 && r->value[5]==2){rc=-EPROTONOSUPPORT;break;}
        if(get(b+4,2)<5 && r->key_length>=7 && !memcmp(r->key,"\0HGFS\1\2",7) && r->length>32 && r->value[32]>=HG_FS_SYMLINK){rc=-EPROTONOSUPPORT;break;}
        if(i && order(v.records[i-1].key,v.records[i-1].key_length,r->key,r->key_length)>=0){rc=-EBADMSG;break;}
    }
    if(!rc && cursor!=end)rc=-EBADMSG;
    struct hg_fs_graph_info graph={0};
    if(!rc)rc=hg_meta_snapshot_controls(v.records,v.count,v.metadata);
    if(!rc)rc=hg_fs_graph_validate(v.records,v.count,cluster,&graph);
    if(!rc && graph.initialized && (!v.metadata.index || get(b+4,2)<2))rc=-EPROTONOSUPPORT;
    if(rc){hg_snapshot_view_close(&v);return rc;}*out=v;return 0;
}
/* Shared consistent sequence capture. No invented Raft position is needed to
 * validate a live store; the checkpoint envelope is added only by export. */
static int capture(uint64_t cluster,bool graph_only,uint8_t **out,size_t *length,size_t *records)
{
    if(!out || !length || !records || !cluster)return -EINVAL;
    *out=NULL;*length=0;
    if(hg_kv_metadata_owned())return -EDEADLK;
    rocksdb_t *db=hg_kv_metadata_lock();
    int rc=!db?-ENODEV:hg_kv_metadata_state()!=HG_KV_META_READY?-EUCLEAN:0;
    const rocksdb_snapshot_t *snapshot=rc?NULL:rocksdb_create_snapshot(db);
    if(!rc && !snapshot)rc=-ENOMEM;
    hg_kv_metadata_unlock();if(rc)return rc;
    /* The lifetime guard owns db; shutdown follows the Raft thread. Physical
     * writes may continue while this pinned sequence is streamed into the buffer. */
    rocksdb_readoptions_t *ro=rocksdb_readoptions_create();
    if(!ro){rocksdb_release_snapshot(db,snapshot);return -ENOMEM;}
    rocksdb_readoptions_set_snapshot(ro,snapshot);
    rocksdb_iterator_t *it=rocksdb_create_iterator(db,ro);
    if(!it){rocksdb_readoptions_destroy(ro);rocksdb_release_snapshot(db,snapshot);return -ENOMEM;}
    /* Large valid Stage 0 receipt histories must still reopen when checkpoint
     * export is capped. A live graph scan retains only HGFS and typed allocation
     * authorities, and retains none when no namespace exists. Store_open already
     * verifies the complete control chain; install/decode verifies incoming ones. */
    rocksdb_iter_seek(it,"\0HGFS",5);
    size_t first_length=0;const char *first=rocksdb_iter_valid(it)?rocksdb_iter_key(it,&first_length):NULL;
    bool has_fs=first && first_length>=5 && !memcmp(first,"\0HGFS",5);
    size_t used=HG_SNAPSHOT_HEADER,capacity=4096,count=0;uint8_t *b=calloc(1,capacity);
    if(!b)rc=-ENOMEM;
    for(rocksdb_iter_seek_to_first(it);!rc && rocksdb_iter_valid(it);rocksdb_iter_next(it)) {
        size_t n,m;const char *key=rocksdb_iter_key(it,&n),*value=rocksdb_iter_value(it,&m);
        int kind=hg_snapshot_record_class(key,n,value,m,cluster);
        if(kind<0){rc=kind;break;}if(!kind)continue;
        if(graph_only && n==7 && !memcmp(key,"\0HGTX\1\2",7) && m==56)memcpy(b+32,value+8,16);
        if(graph_only && (!has_fs || !((n>=5 && !memcmp(key,"\0HGFS",5)) ||
           (n==33 && !memcmp(key,"\0HGTX\1\4\0\30HGAC",13)))))continue;
        if(++count>HG_SNAPSHOT_MAX_RECORDS || n+m+8>HG_SNAPSHOT_MAX_BYTES-32-used){rc=-E2BIG;break;}
        size_t need=used+8+n+m+32;
        if(need>capacity) {
            size_t next=capacity*2;if(next<need)next=need;if(next>HG_SNAPSHOT_MAX_BYTES)next=HG_SNAPSHOT_MAX_BYTES;
            uint8_t *p=realloc(b,next);if(!p){rc=-ENOMEM;break;}b=p;capacity=next;
        }
        put(b+used,n,4);put(b+used+4,m,4);used+=8;memcpy(b+used,key,n);used+=n;memcpy(b+used,value,m);used+=m;
        if(n==7 && !memcmp(key,"\0HGTX\1\2",7) && m==56)memcpy(b+32,value+8,16);
    }
    char *error=NULL;rocksdb_iter_get_error(it,&error);if(error){rocksdb_free(error);rc=-EIO;}
    rocksdb_iter_destroy(it);rocksdb_readoptions_destroy(ro);rocksdb_release_snapshot(db,snapshot);
    if(rc){free(b);return rc;}*out=b;*length=used;*records=count;return 0;
}
int hg_snapshot_validate_store(uint64_t cluster)
{
    uint8_t *b=NULL;size_t used=0,count=0;
    int rc=capture(cluster,true,&b,&used,&count);if(rc)return rc;
    struct hg_snapshot_record *rows=calloc(count?count:1,sizeof(*rows));
    if(!rows){free(b);return -ENOMEM;}
    size_t pos=HG_SNAPSHOT_HEADER;
    for(size_t i=0;i<count;++i) {
        size_t kn=get(b+pos,4),vn=get(b+pos+4,4);pos+=8;
        rows[i]=(struct hg_snapshot_record){b+pos,b+pos+kn,kn,vn};pos+=kn+vn;
    }
    struct hg_meta_position metadata={get(b+32,8),get(b+40,8)};
    struct hg_fs_graph_info graph={0};
    rc=hg_fs_graph_validate(rows,count,cluster,&graph);
    if(!rc && graph.initialized && !metadata.index)rc=-EUCLEAN;
    free(rows);free(b);return rc;
}
int hg_snapshot_export(uint64_t cluster,const uint8_t group[32],struct hg_meta_position checkpoint,uint8_t **out,size_t *length)
{
    if(!out || !length || !group || !cluster)return -EINVAL;
    *out=NULL;*length=0;uint8_t *b=NULL;size_t used=0,count=0;
    int rc=capture(cluster,false,&b,&used,&count);if(rc)return rc;
    /* V7 marks retained removal/replacement capability: old snapshot decoders reject even an empty
     * graph written by this implementation. V1/no-HGFS and V2/V3/V4 remain read-only compatible for their original record types. */
    memcpy(b,"HGRS\0\7\0\0",8);put(b+8,cluster,8);put(b+16,checkpoint.term,8);put(b+24,checkpoint.index,8);
    put(b+48,count,4);put(b+52,used-HG_SNAPSHOT_HEADER,4);memcpy(b+56,group,32);rc=sha(b,used,b+used);
    struct hg_snapshot_view view={0};
    if(!rc)rc=hg_snapshot_decode(b,used+32,cluster,group,&view);
    hg_snapshot_view_close(&view);
    if(rc){free(b);return rc;}*out=b;*length=used+32;return 0;
}
/* Retained inodes are immutable and never disappear in this stage. All callers
 * have already classified the record; schema 2 is exclusively retained INODE. */
static bool retained_inode(const void *key,size_t kn,const void *value,size_t vn)
{return kn==HG_FS_KEY_HEADER+HG_FS_OID_BYTES && !memcmp(key,"\0HGFS\1\2",7) && vn>=HG_FS_VALUE_HEADER && ((const uint8_t *)value)[5]==2;}
int hg_snapshot_store_matches(const struct hg_snapshot_view *v,bool prefix_only)
{
    if(hg_kv_metadata_owned())return -EDEADLK;
    rocksdb_t *db=hg_kv_metadata_lock();int rc=!db?-ENODEV:hg_kv_metadata_state()!=HG_KV_META_READY?-EUCLEAN:0;
    rocksdb_readoptions_t *ro=rocksdb_readoptions_create();
    if(!ro){hg_kv_metadata_unlock();return -ENOMEM;}
    for(size_t i=0;!rc && i<v->count;++i) {
        const struct hg_snapshot_record *r=&v->records[i];
        if(prefix_only && !retained_inode(r->key,r->key_length,r->value,r->length) && !(r->key_length>=7 && !memcmp(r->key,HG_META_CONTROL_PREFIX,5) &&
            (r->key[6]==1 || r->key[6]==3 || r->key[6]==4 || r->key[6]==5)))continue;
        size_t n=0;char *error=NULL;char *value=rocksdb_get(db,ro,(const char *)r->key,r->key_length,&n,&error);
        bool counter=prefix_only && r->key_length>=7 && !memcmp(r->key,HG_META_CONTROL_PREFIX,5) && r->key[6]==4;
        if(counter) {
            if(error || !value || n!=32 || r->length!=32 || memcmp(value+8,r->value+8,16) ||
               get((const uint8_t *)value+24,8)<get(r->value+24,8))rc=-EUCLEAN;
        } else if(error || !value || n!=r->length || memcmp(value,r->value,n))rc=-EUCLEAN;
        rocksdb_free(value);rocksdb_free(error);
    }
    if(!rc) {
        rocksdb_iterator_t *it=rocksdb_create_iterator(db,ro);size_t count=0;
        for(rocksdb_iter_seek_to_first(it);!rc && rocksdb_iter_valid(it);rocksdb_iter_next(it)) {
            size_t n,m;const char *key=rocksdb_iter_key(it,&n),*value=rocksdb_iter_value(it,&m);
            int kind=hg_snapshot_record_class(key,n,value,m,v->cluster);if(kind<0)rc=kind;else count+=kind;
        }
        char *error=NULL;rocksdb_iter_get_error(it,&error);if(error)rc=-EIO;rocksdb_free(error);rocksdb_iter_destroy(it);
        if(!rc && !prefix_only && count!=v->count)rc=-EUCLEAN;
    }
    rocksdb_readoptions_destroy(ro);hg_kv_metadata_unlock();return rc;
}
static const struct hg_snapshot_record *find_record(const struct hg_snapshot_view *v,const void *key,size_t length)
{
    size_t lo=0,hi=v->count;
    while(lo<hi){size_t mid=lo+(hi-lo)/2;int c=order(v->records[mid].key,v->records[mid].key_length,key,length);if(c<0)lo=mid+1;else hi=mid;}
    return lo<v->count && !order(v->records[lo].key,v->records[lo].key_length,key,length)?&v->records[lo]:NULL;
}
int hg_snapshot_install(const struct hg_snapshot_view *v)
{
    if(!v || !v->records || v->count<2 || v->count>HG_SNAPSHOT_MAX_RECORDS ||
       !v->checkpoint.term || !v->checkpoint.index || v->metadata.index>v->checkpoint.index ||
       v->metadata.term>v->checkpoint.term)return -EINVAL;
    size_t total=HG_SNAPSHOT_HEADER+32;
    for(size_t i=0;i<v->count;++i) {
        const struct hg_snapshot_record *r=&v->records[i];
        if(r->key_length>HG_META_MAX_KEY || r->length>HG_META_MAX_VALUE ||
           r->key_length+r->length+8>HG_SNAPSHOT_MAX_BYTES-total)return -E2BIG;
        total+=r->key_length+r->length+8;
        if(hg_snapshot_record_class(r->key,r->key_length,r->value,r->length,v->cluster)!=1 ||
           (i && order(v->records[i-1].key,v->records[i-1].key_length,r->key,r->key_length)>=0))return -EBADMSG;
    }
    if(hg_kv_metadata_owned())return -EDEADLK;
    int validation=hg_meta_snapshot_controls(v->records,v->count,v->metadata);if(validation)return validation;
    struct hg_fs_graph_info graph={0};
    validation=hg_fs_graph_validate(v->records,v->count,v->cluster,&graph);if(validation)return validation;
    if(graph.initialized && !v->metadata.index)return -EUCLEAN;
    rocksdb_t *db=hg_kv_metadata_lock();int rc=!db?-ENODEV:hg_kv_metadata_state()!=HG_KV_META_READY?-EUCLEAN:0;
    rocksdb_writebatch_t *batch=rocksdb_writebatch_create();rocksdb_readoptions_t *ro=rocksdb_readoptions_create();
    if(!batch || !ro){if(batch)rocksdb_writebatch_destroy(batch);if(ro)rocksdb_readoptions_destroy(ro);hg_kv_metadata_unlock();return -ENOMEM;}
    rocksdb_iterator_t *it=rc?NULL:rocksdb_create_iterator(db,ro);
    if(!rc && !it)rc=-ENOMEM;
    if(!rc)for(rocksdb_iter_seek_to_first(it);!rc && rocksdb_iter_valid(it);rocksdb_iter_next(it)) {
        size_t n,m;const char *key=rocksdb_iter_key(it,&n),*value=rocksdb_iter_value(it,&m);
        int kind=hg_snapshot_record_class(key,n,value,m,v->cluster);
        if(kind<0)rc=kind;
        else if(kind) {
            /* A received checkpoint must extend every locally committed
             * receipt/request, never erase a conflicting committed prefix. */
            if(n>=7 && !memcmp(key,HG_META_CONTROL_PREFIX,5) && (key[6]==1 || key[6]==3 || key[6]==5)) {
                const struct hg_snapshot_record *r=find_record(v,key,n);
                if(!r || r->length!=m || memcmp(r->value,value,m)){rc=-EUCLEAN;break;}
            }
            if(retained_inode(key,n,value,m)) {
                const struct hg_snapshot_record *r=find_record(v,key,n);
                if(!r || r->length!=m || memcmp(r->value,value,m)){rc=-EUCLEAN;break;}
            }
            if(n>=7 && !memcmp(key,"\0HGTX\1\4",7)) {
                const struct hg_snapshot_record *r=find_record(v,key,n);
                if(!r || r->length!=32 || m!=32 || memcmp(r->value+8,value+8,16) ||
                   get(r->value+24,8)<get((const uint8_t *)value+24,8)){rc=-EUCLEAN;break;}
            }
            if(n==7 && !memcmp(key,"\0HGTX\1\2",7) && (m!=56 || get((const uint8_t *)value+16,8)>v->metadata.index)) {rc=-ESTALE;break;}
            rocksdb_writebatch_delete(batch,key,n);
        }
    }
    char *error=NULL;if(it)rocksdb_iter_get_error(it,&error);if(error){rocksdb_free(error);rc=-EIO;}
    if(it)rocksdb_iter_destroy(it);
    rocksdb_readoptions_destroy(ro);
    for(size_t i=0;!rc && i<v->count;++i) {
        const struct hg_snapshot_record *r=&v->records[i];
        rocksdb_writebatch_put(batch,(const char *)r->key,r->key_length,(const char *)r->value,r->length);
    }
    if(!rc) {
        rocksdb_writeoptions_t *wo=rocksdb_writeoptions_create();
        if(!wo){rocksdb_writebatch_destroy(batch);hg_kv_metadata_unlock();return -ENOMEM;}
        rocksdb_writeoptions_set_sync(wo,1);rocksdb_writeoptions_disable_WAL(wo,0);
        error=NULL;rocksdb_write(db,wo,batch,&error);rocksdb_writeoptions_destroy(wo);
        if(error){rocksdb_free(error);rc=-EIO;hg_kv_metadata_set_state(HG_KV_META_UNCERTAIN);}
    }
    rocksdb_writebatch_destroy(batch);hg_kv_metadata_unlock();return rc;
}
