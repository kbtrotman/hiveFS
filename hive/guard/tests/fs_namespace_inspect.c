/* Read-only whole-store invariant observer for stopped isolated test guards. */
#include "../hive_guard_kv.h"
#include "../hive_guard_kv_internal.h"
#include "../hive_guard_snapshot_store.h"
#include "../hive_guard_fs_codec.h"
#include <assert.h>
#include <inttypes.h>
#include <openssl/evp.h>
int main(int argc,char **argv)
{
    assert(argc==3);uint64_t cluster=strtoull(argv[2],NULL,10);
    assert(!hg_kv_open_existing(argv[1]) && !hg_meta_store_open() && !hg_snapshot_validate_store(cluster));
    EVP_MD_CTX *counters=EVP_MD_CTX_new(),*local=EVP_MD_CTX_new();assert(counters && local && EVP_DigestInit_ex(counters,EVP_sha256(),NULL) && EVP_DigestInit_ex(local,EVP_sha256(),NULL));
    size_t inodes=0,dentries=0,aliases=0,physical=0;rocksdb_t *db=hg_kv_metadata_lock();
    rocksdb_readoptions_t *ro=rocksdb_readoptions_create();rocksdb_iterator_t *it=rocksdb_create_iterator(db,ro);
    for(rocksdb_iter_seek_to_first(it);rocksdb_iter_valid(it);rocksdb_iter_next(it)) {
        size_t kn,vn;const char *k=rocksdb_iter_key(it,&kn),*v=rocksdb_iter_value(it,&vn);struct hg_fs_record rec;
        bool physical_key=kn>=2 && (!memcmp(k,"ed",2) || !memcmp(k,"ea",2));if(physical_key)++physical;
        bool counter_key=kn>=7 && !memcmp(k,"\0HGTX\1\4",7);
        if(physical_key || counter_key){EVP_MD_CTX *ctx=physical_key?local:counters;uint8_t lengths[16];for(unsigned j=0;j<8;++j){lengths[j]=(uint64_t)kn>>(56-8*j);lengths[8+j]=(uint64_t)vn>>(56-8*j);}assert(EVP_DigestUpdate(ctx,lengths,16) && EVP_DigestUpdate(ctx,k,kn) && EVP_DigestUpdate(ctx,v,vn));}
        if(hg_fs_record_decode(k,kn,v,vn,&rec))continue;
        if(rec.kind==HG_FS_INODE)++inodes;
        if(rec.kind==HG_FS_DENTRY)++dentries;
        if(rec.kind==HG_FS_ALIAS)++aliases;
    }
    char *error=NULL;rocksdb_iter_get_error(it,&error);assert(!error);rocksdb_iter_destroy(it);rocksdb_readoptions_destroy(ro);hg_kv_metadata_unlock();hg_kv_shutdown();
    uint8_t c[32],l[32];unsigned n;assert(EVP_DigestFinal_ex(counters,c,&n) && n==32 && EVP_DigestFinal_ex(local,l,&n) && n==32);EVP_MD_CTX_free(counters);EVP_MD_CTX_free(local);
    char ch[65],lh[65];for(unsigned i=0;i<32;++i){sprintf(ch+2*i,"%02x",c[i]);sprintf(lh+2*i,"%02x",l[i]);}
    printf("{\"inodes\":%zu,\"dentries\":%zu,\"aliases\":%zu,\"physical_records\":%zu,\"counter_digest\":\"%s\",\"physical_digest\":\"%s\"}\n",inodes,dentries,aliases,physical,ch,lh);return 0;
}
