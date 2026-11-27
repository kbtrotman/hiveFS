#include "../hive_guard_allocation.h"
#include "../hive_guard_metadata.h"
#include "../hive_guard_snapshot_store.h"
#include "../hive_guard_txn_internal.h"
#include "../hive_guard_kv_internal.h"
#include "../hive_guard_kv.h"
#include <assert.h>
#include <errno.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
static uint64_t index_value;
static struct hg_meta_txn *begin(const char *request)
{
    struct hg_meta_identity id={"allocation-unit",15,request,strlen(request)};struct hg_meta_txn *tx=NULL;
    assert(hg_meta_txn_begin((struct hg_meta_position){2,++index_value},&id,request,strlen(request),&tx)==HG_META_NEW);return tx;
}
static void commit(struct hg_meta_txn **tx,uint32_t outcome)
{struct hg_meta_result r;assert(!hg_meta_txn_commit(tx,&r));assert(r.code==outcome);}
static uint64_t reserve(uint8_t kind,uint64_t cluster,uint64_t volume,uint64_t count,const char *request)
{
    struct hg_meta_txn *tx=begin(request);struct hg_allocation_scope scope={kind,cluster,volume};struct hg_allocation_range r;
    assert(!hg_allocation_reserve(tx,&scope,count,&r));commit(&tx,0);return r.first;
}
static void check_record(uint8_t kind,uint64_t volume,uint64_t expected)
{
    uint8_t name[24],key[33];struct hg_allocation_scope scope={kind,73,volume};assert(!hg_allocation_name(&scope,name));
    memcpy(key,"\0HGTX\1\4\0\30",9);memcpy(key+9,name,24);
    rocksdb_t *db=hg_kv_metadata_lock();rocksdb_readoptions_t *ro=rocksdb_readoptions_create();char *err=NULL;size_t n;
    char *v=rocksdb_get(db,ro,(char *)key,33,&n,&err);assert(!err && v && n==32 && !memcmp(v,"HGCT\0\1\0\0",8));
    uint64_t got=0;for(unsigned i=0;i<8;++i)got=got<<8|(unsigned char)v[24+i];assert(got==expected);
    assert(!hg_meta_counter_record_validate(key,33,v,32,73));assert(hg_meta_counter_record_validate(key,33,v,32,74)<0);
    for(unsigned i=4;i<8;++i){uint8_t bad[33];memcpy(bad,key,33);bad[9+i]^=0x80;assert(hg_meta_counter_record_validate(bad,33,v,32,73)<0);}
    assert(hg_meta_counter_record_validate(key,32,v,32,73)<0);
    if(getenv("HG_ALLOCATION_MODE_FIXTURE")) {
        for(size_t i=0;i<sizeof(key);++i)printf("%02x",key[i]);
        for(size_t i=0;i<n;++i)printf("%02x",(unsigned char)v[i]);
        putchar('\n');
    }
    v[15]^=1;assert(hg_meta_counter_record_validate(key,33,v,32,73)<0);
    rocksdb_free(v);rocksdb_readoptions_destroy(ro);hg_kv_metadata_unlock();
}
int main(int argc,char **argv)
{
    assert(argc==2);char path[1024];snprintf(path,sizeof(path),"%s/source",argv[1]);assert(!hg_kv_init(path));assert(!hg_meta_store_initialize());
    assert(reserve(HG_ALLOC_VOLUME,73,0,1,"volume-1")==1);
    assert(reserve(HG_ALLOC_INODE,73,1,3,"inode-1")==12);
    assert(reserve(HG_ALLOC_INODE,73,2,1,"inode-2")==12);
    assert(reserve(HG_ALLOC_INODE,73,1,1,"inode-3")==15);
    check_record(HG_ALLOC_VOLUME,0,1);check_record(HG_ALLOC_INODE,1,15);
    uint8_t group[32]={0},*snapshot=NULL;size_t size=0;
    assert(!hg_snapshot_export(73,group,(struct hg_meta_position){2,index_value},&snapshot,&size));
    struct hg_snapshot_view view={0};assert(!hg_snapshot_decode(snapshot,size,73,group,&view));
    uint8_t name[24];struct hg_allocation_scope existing={HG_ALLOC_INODE,73,1};assert(!hg_allocation_name(&existing,name));
    bool checked=false;
    for(size_t i=0;i<view.count;++i)if(view.records[i].key_length==33 && !memcmp(view.records[i].key+9,name,24)) {
        uint8_t lower[32];const uint8_t *original=view.records[i].value;memcpy(lower,original,32);lower[31]=14;view.records[i].value=lower;
        assert(hg_snapshot_install(&view)<0);view.records[i].value=original;
        rocksdb_t *active=hg_kv_metadata_lock();rocksdb_writeoptions_t *options=rocksdb_writeoptions_create();char *error=NULL;
        rocksdb_put(active,options,(const char *)view.records[i].key,33,(const char *)lower,32,&error);assert(!error);hg_kv_metadata_unlock();
        assert(hg_snapshot_store_matches(&view,true)<0); /* ahead-state recovery cannot accept a lower high-water */
        active=hg_kv_metadata_lock();rocksdb_put(active,options,(const char *)view.records[i].key,33,(const char *)original,32,&error);assert(!error);
        rocksdb_writeoptions_destroy(options);hg_kv_metadata_unlock();checked=true;
    }
    assert(checked && !hg_snapshot_store_matches(&view,false));hg_snapshot_view_close(&view);free(snapshot);
    struct hg_allocation_scope scope={HG_ALLOC_INODE,73,3};struct hg_allocation_range range;
    struct hg_meta_txn *tx=begin("failed-pair");assert(!hg_allocation_reserve(tx,&scope,4,&range));
    assert(!hg_meta_txn_put(tx,"representative-inode",20,"inode",5));
    assert(!hg_meta_txn_put(tx,"representative-dentry",21,"dentry",6));
    assert(hg_meta_txn_expect(tx,"absent",6,HG_META_EXISTS,NULL,0)==1);commit(&tx,HG_META_EXPECT_EXISTS);
    assert(reserve(HG_ALLOC_INODE,73,3,1,"after-failed")==12);
    uint8_t *v;size_t n;assert(hg_meta_store_read("representative-inode",20,&v,&n)==-ENOENT);
    assert(hg_meta_store_read("representative-dentry",21,&v,&n)==-ENOENT);
    scope.origin_volume_id=88;tx=begin("positive-pair");assert(!hg_allocation_reserve(tx,&scope,2,&range));assert(range.first==12);
    assert(!hg_meta_txn_put(tx,"representative-inode",20,"12",2));assert(!hg_meta_txn_put(tx,"representative-dentry",21,"12",2));commit(&tx,0);
    assert(!hg_meta_store_read("representative-inode",20,&v,&n));assert(n==2 && !memcmp(v,"12",2));free(v);
    assert(!hg_meta_store_read("representative-dentry",21,&v,&n));assert(n==2 && !memcmp(v,"12",2));free(v);
    tx=begin("conflicting-pair");assert(!hg_allocation_reserve(tx,&scope,2,&range));assert(range.first==14);
    assert(!hg_meta_txn_put(tx,"representative-dentry",21,"bad",3));
    assert(hg_meta_txn_expect(tx,"representative-inode",20,HG_META_ABSENT,NULL,0)==1);commit(&tx,HG_META_EXPECT_ABSENT);
    assert(reserve(HG_ALLOC_INODE,73,88,1,"after-pair-conflict")==14);
    assert(!hg_meta_store_read("representative-dentry",21,&v,&n));assert(n==2 && !memcmp(v,"12",2));free(v);
    scope.origin_volume_id=4;tx=begin("aborted");assert(!hg_allocation_reserve(tx,&scope,1,&range));hg_meta_txn_abort(&tx);
    assert(reserve(HG_ALLOC_INODE,73,4,1,"after-abort")==12);
    assert(reserve(HG_ALLOC_INODE,73,5,UINT64_C(1)<<63,"unsigned")==12);
    assert(reserve(HG_ALLOC_INODE,73,5,1,"unsigned-next")==12+(UINT64_C(1)<<63));check_record(HG_ALLOC_INODE,5,12+(UINT64_C(1)<<63));
    assert(reserve(HG_ALLOC_INODE,73,6,UINT64_MAX-11,"exhaust")==12);
    scope.origin_volume_id=6;tx=begin("overflow");assert(hg_allocation_reserve(tx,&scope,1,&range)==1);commit(&tx,HG_META_COUNTER_EXHAUSTED);
    check_record(HG_ALLOC_INODE,6,UINT64_MAX);
    assert(!hg_meta_store_validate_counters(73));assert(hg_meta_store_validate_counters(74)<0);
    hg_kv_shutdown();assert(!hg_kv_open_existing(path));assert(!hg_meta_store_open());assert(!hg_meta_store_validate_counters(73));
    assert(reserve(HG_ALLOC_INODE,73,1,1,"after-restart")==16);
    hg_kv_shutdown();snprintf(path,sizeof(path),"%s/legacy",argv[1]);assert(!hg_kv_init(path));
    rocksdb_t *db=hg_kv_metadata_lock();rocksdb_writeoptions_t *wo=rocksdb_writeoptions_create();char *err=NULL;
    rocksdb_put(db,wo,"next_id_counter",15,"123456",6,&err);assert(!err);hg_kv_metadata_unlock();
    assert(hg_meta_store_initialize()==-ENOTEMPTY);assert(hg_meta_store_open()==-ENODATA);
    db=hg_kv_metadata_lock();rocksdb_readoptions_t *ro=rocksdb_readoptions_create();char *old=rocksdb_get(db,ro,"next_id_counter",15,&n,&err);
    assert(!err && n==6 && !memcmp(old,"123456",6));rocksdb_free(old);rocksdb_readoptions_destroy(ro);rocksdb_writeoptions_destroy(wo);hg_kv_metadata_unlock();hg_kv_shutdown();
    puts("PASS typed BE u64 counters, independent scopes, reserved IDs, atomic failed representative pairs, abort, unsigned boundary/exhaustion, reopen, strict policy/cluster validation and untouched legacy counter");
}
