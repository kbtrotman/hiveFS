/* Stopped private-store observer and rejected-install check; never daemon linked. */
#include "../hive_guard_kv.h"
#include "../hive_guard_kv_internal.h"
#include "../hive_guard_snapshot_store.h"
#include "../hive_guard_fs_codec.h"
#include <assert.h>
#include <inttypes.h>
#include <openssl/evp.h>
static uint64_t be(const void *p_){const uint8_t *p=p_;uint64_t v=0;for(unsigned i=0;i<8;++i)v=v<<8|p[i];return v;}
static void oid(struct hg_fs_oid id){printf("[%"PRIu64",%"PRIu64"]",id.origin_volume_id,id.inode_id);}
static void time_(struct hg_fs_time t){printf("[%"PRId64",%u]",t.seconds,t.nanoseconds);}
static void hex(const void *p_,size_t n){const uint8_t *p=p_;putchar('"');for(size_t i=0;i<n;++i)printf("%02x",p[i]);putchar('"');}
static void record(const struct hg_fs_record *r,const uint8_t digest[32])
{
    printf("{\"encoded_sha256\":");hex(digest,32);printf(",\"kind\":%u",r->kind);
    if(r->kind==HG_FS_VOLUME){printf(",\"volume\":%"PRIu64",\"generation\":%"PRIu64",\"root\":",r->u.volume.volume_id,r->u.volume.generation);oid(r->u.volume.root);}
    if(r->kind==HG_FS_ANCHOR){printf(",\"cluster\":%"PRIu64",\"generation\":%"PRIu64",\"root\":",r->u.anchor.cluster_id,r->u.anchor.generation);oid(r->u.anchor.root);}
    if(r->kind==HG_FS_INODE){const struct hg_fs_inode *i=&r->u.inode;printf(",\"oid\":");oid(i->oid);
        printf(",\"type\":%u,\"content\":%u,\"lifecycle\":%u,\"mode\":%u,\"uid\":%u,\"gid\":%u,\"generation\":%"PRIu64",\"size\":%"PRIu64",\"links\":%"PRIu64",\"subdirs\":%"PRIu64",\"parent\":",i->type,i->content,i->lifecycle,i->mode,i->uid,i->gid,i->generation,i->size,i->ordinary_links,i->subdirectories);
        if(i->has_parent)oid(i->parent);else printf("null");printf(",\"atime\":");time_(i->atime);printf(",\"mtime\":");time_(i->mtime);printf(",\"ctime\":");time_(i->ctime);
        printf(",\"target\":");hex(i->target,i->target_length);printf(",\"device\":[%u,%u]",i->device_major,i->device_minor);}
    if(r->kind==HG_FS_DENTRY || r->kind==HG_FS_ALIAS){const struct hg_fs_entry *e=&r->u.entry;printf(",\"parent\":");oid(e->parent);printf(",\"child\":");oid(e->child);printf(",\"name\":");hex(e->name.bytes,e->name.length);printf(",\"type\":%u,\"generation\":%"PRIu64,e->child_type,e->generation);}
    putchar('}');
}
static void reject_install(uint64_t cluster)
{
    uint8_t before[32],after[32],group[32]={0},*bytes;size_t length;struct hg_meta_position p,q;
    assert(!hg_meta_store_digest(before,&p));assert(!hg_snapshot_export(cluster,group,(struct hg_meta_position){p.term,p.index+1},&bytes,&length));
    struct hg_snapshot_view v={0};assert(!hg_snapshot_decode(bytes,length,cluster,group,&v));size_t remove=v.count;
    for(size_t i=0;i<v.count;++i){struct hg_fs_record r;if(!hg_fs_record_decode(v.records[i].key,v.records[i].key_length,v.records[i].value,v.records[i].length,&r) && r.kind==HG_FS_VOLUME){remove=i;break;}}
    assert(remove<v.count);memmove(v.records+remove,v.records+remove+1,(v.count-remove-1)*sizeof(*v.records));--v.count;
    assert(hg_snapshot_install(&v)<0);assert(!hg_meta_store_digest(after,&q) && p.term==q.term && p.index==q.index && !memcmp(before,after,32));
    hg_snapshot_view_close(&v);free(bytes);
}
int main(int argc,char **argv)
{
    assert(argc==3 || argc==4);uint64_t cluster=strtoull(argv[2],NULL,10);
    assert(!hg_kv_open_existing(argv[1]) && !hg_meta_store_open() && !hg_snapshot_validate_store(cluster));
    if(argc==4){assert(!strcmp(argv[3],"--reject-invalid-install"));reject_install(cluster);}
    struct hg_meta_position position;assert(!hg_meta_store_applied(&position));printf("{\"position\":[%"PRIu64",%"PRIu64"],\"invalid_install_refused\":%s,\"records\":[",position.term,position.index,argc==4?"true":"false");
    rocksdb_t *db=hg_kv_metadata_lock();rocksdb_readoptions_t *ro=rocksdb_readoptions_create();rocksdb_iterator_t *it=rocksdb_create_iterator(db,ro);bool first=true;
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();assert(ctx && EVP_DigestInit_ex(ctx,EVP_sha256(),NULL));size_t physical=0,settings=0;
    for(rocksdb_iter_seek_to_first(it);rocksdb_iter_valid(it);rocksdb_iter_next(it)){
        size_t kn,vn;const char *k=rocksdb_iter_key(it,&kn),*v=rocksdb_iter_value(it,&vn);struct hg_fs_record r;
        if(kn>=2 && (!memcmp(k,"ed",2) || !memcmp(k,"ea",2))){uint8_t sizes[16];for(unsigned j=0;j<8;++j){sizes[j]=(uint64_t)kn>>(56-8*j);sizes[8+j]=(uint64_t)vn>>(56-8*j);}assert(EVP_DigestUpdate(ctx,sizes,16) && EVP_DigestUpdate(ctx,k,kn) && EVP_DigestUpdate(ctx,v,vn));++physical;}
        if(kn>=2 && !memcmp(k,"gs",2))++settings;
        if(hg_fs_record_decode(k,kn,v,vn,&r))continue;
        printf("%s",first?"":",");first=false;uint8_t encoded[HG_FS_MAX_KEY+HG_FS_MAX_VALUE],hash[32];unsigned hn;assert(kn+vn<=sizeof(encoded));memcpy(encoded,k,kn);memcpy(encoded+kn,v,vn);assert(EVP_Digest(encoded,kn+vn,hash,&hn,EVP_sha256(),NULL) && hn==32);record(&r,hash);
    }
    printf("],\"counters\":[");first=true;
    for(rocksdb_iter_seek(it,"\0HGTX\1\4",7);rocksdb_iter_valid(it);rocksdb_iter_next(it)){
        size_t kn,vn;const uint8_t *k=(const uint8_t *)rocksdb_iter_key(it,&kn),*v=(const uint8_t *)rocksdb_iter_value(it,&vn);
        if(kn<7 || memcmp(k,"\0HGTX\1\4",7))break;
        assert(kn==33 && vn==32 && !memcmp(k+9,"HGAC\0\1",6));
        printf("%s{\"kind\":%u,\"cluster\":%"PRIu64",\"origin\":%"PRIu64",\"minimum\":%"PRIu64",\"maximum\":%"PRIu64",\"last\":%"PRIu64"}",first?"":",",k[15],be(k+17),be(k+25),be(v+8),be(v+16),be(v+24));first=false;
    }
    char *error=NULL;rocksdb_iter_get_error(it,&error);assert(!error);rocksdb_iter_destroy(it);rocksdb_readoptions_destroy(ro);hg_kv_metadata_unlock();hg_kv_shutdown();
    uint8_t digest[32];unsigned n;assert(EVP_DigestFinal_ex(ctx,digest,&n) && n==32);EVP_MD_CTX_free(ctx);printf("],\"physical_records\":%zu,\"settings\":%zu,\"physical_digest\":",physical,settings);hex(digest,32);printf("}\n");return 0;
}
