#include "../hive_guard_snapshot_store.h"
#include "../hive_guard_metadata.h"
#include "../hive_guard_kv_internal.h"
#include "../hive_guard_kv.h"
#include <assert.h>
#include <errno.h>
#include <openssl/evp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
static int inject;
void __real_rocksdb_write(rocksdb_t *,const rocksdb_writeoptions_t *,rocksdb_writebatch_t *,char **);
void __wrap_rocksdb_write(rocksdb_t *db,const rocksdb_writeoptions_t *o,rocksdb_writebatch_t *b,char **err)
{
    if(!inject || inject==2)__real_rocksdb_write(db,o,b,err);
    if(inject && !*err)*err=strdup("snapshot uncertain write failure");
}
static void open_new(const char *root,const char *name)
{char path[1024];snprintf(path,sizeof(path),"%s/%s",root,name);assert(!hg_kv_init(path));assert(!hg_meta_store_initialize());}
static void mutate(unsigned index,const char *id,const char *value)
{
    struct RaftCmd c={.op_type=HG_OP_PUT_SETTING_TXN};c.u.setting_txn.request_length=strlen(id);
    memcpy(c.u.setting_txn.request,id,strlen(id));c.u.setting_txn.setting.cluster_id=73;
    strcpy(c.u.setting_txn.setting.key,"test.key");strcpy(c.u.setting_txn.setting.value,value);
    struct hg_meta_txn *tx=NULL;assert(hg_mutation_begin(&c,(struct hg_meta_position){2,index},id,strlen(id),&tx)==HG_META_NEW);
    assert(!hg_mutation_stage(&c,tx));uint64_t first;
    assert(!hg_meta_txn_reserve_counter(tx,"future",6,2,10,1,&first));
    assert(first==(index==3?2:index==8?3:4));
    struct hg_meta_result result;assert(!hg_meta_txn_commit(&tx,&result));
}
static void checksum(uint8_t *b,size_t n)
{unsigned size;assert(EVP_Digest(b,n-32,b+n-32,&size,EVP_sha256(),NULL) && size==32);}
static void raw(const void *key,size_t k,const void *value,size_t n)
{
    rocksdb_t *db=hg_kv_metadata_lock();rocksdb_writeoptions_t *o=rocksdb_writeoptions_create();char *err=NULL;
    rocksdb_put(db,o,key,k,value,n,&err);assert(!err);rocksdb_writeoptions_destroy(o);hg_kv_metadata_unlock();
}
static void *concurrent_writer(void *unused)
{
    (void)unused;
    for(unsigned i=1;i<=40;++i) {
        struct RaftCmd c={.op_type=HG_OP_SETTINGS_TXN};struct RaftSettingsTxn *t=&c.u.settings_txn;
        t->cluster_id=73;t->count=2;t->request_length=snprintf((char *)t->request,sizeof(t->request),"parallel-%u",i);
        for(unsigned j=0;j<2;++j){t->edits[j].action=HG_SETTING_PUT;snprintf(t->edits[j].key,64,"pair.%c",'a'+j);snprintf(t->edits[j].value,256,"%u",i);}
        struct hg_meta_txn *tx=NULL;assert(hg_mutation_begin(&c,(struct hg_meta_position){2,i},t->request,t->request_length,&tx)==HG_META_NEW);
        assert(!hg_mutation_stage(&c,tx));struct hg_meta_result r;assert(!hg_meta_txn_commit(&tx,&r));
    }
    return NULL;
}
int main(int argc,char **argv)
{
    assert(argc==2);uint8_t group[32]={7},*a=NULL,*b=NULL;size_t na=0,nb=0;
    open_new(argv[1],"source");mutate(3,"first","one");mutate(8,"second","two");
    uint64_t physical;assert(!hg_kv_alloc_estripe_id(1,&physical));assert(!hg_kv_put_estripe_chunk(physical,(const uint8_t *)"source",6));
    assert(!hg_snapshot_export(73,group,(struct hg_meta_position){2,11},&a,&na));
    assert(!hg_snapshot_export(73,group,(struct hg_meta_position){2,11},&b,&nb));assert(na==nb && !memcmp(a,b,na));free(b);
    struct hg_snapshot_view view={0};assert(!hg_snapshot_decode(a,na,73,group,&view));assert(view.metadata.index==8);
    assert(!hg_snapshot_store_matches(&view,false));
    for(size_t n=0;n<na;++n){struct hg_snapshot_view bad={0};assert(hg_snapshot_decode(a,n,73,group,&bad)<0);}
    b=malloc(na+1);assert(b);
    for(size_t i=0;i<na;++i){memcpy(b,a,na);b[i]^=0x80;struct hg_snapshot_view bad={0};assert(hg_snapshot_decode(b,na,73,group,&bad)<0);}
    memcpy(b,a,na);b[5]=99;checksum(b,na);struct hg_snapshot_view bad={0};assert(hg_snapshot_decode(b,na,73,group,&bad)==-EPROTONOSUPPORT);
    memcpy(b,a,na);b[HG_SNAPSHOT_HEADER+8]='?';checksum(b,na);assert(hg_snapshot_decode(b,na,73,group,&bad)<0);
    memcpy(b,a,na);b[HG_SNAPSHOT_HEADER+14]=2;checksum(b,na);assert(hg_snapshot_decode(b,na,73,group,&bad)<0);
    memcpy(b,a,na);memset(b+24,255,8);checksum(b,na);assert(hg_snapshot_decode(b,na,73,group,&bad)<0);
    memcpy(b,a,na);b[51]=255;checksum(b,na);assert(hg_snapshot_decode(b,na,73,group,&bad)<0);
    for(size_t i=0;i<view.count;++i)if(view.records[i].key[0]==0) {
        memcpy(b,a,na);b[view.records[i].value-a]^=1;checksum(b,na);
        assert(hg_snapshot_decode(b,na,73,group,&bad)<0);
    }
    memcpy(b,a,na);memset(b+HG_SNAPSHOT_HEADER,255,8);checksum(b,na);assert(hg_snapshot_decode(b,na,73,group,&bad)<0);
    memcpy(b,a,na);b[na]=0;assert(hg_snapshot_decode(b,na+1,73,group,&bad)<0);
    assert(hg_snapshot_decode(a,na,74,group,&bad)==-EXDEV);group[0]^=1;assert(hg_snapshot_decode(a,na,73,group,&bad)==-EXDEV);group[0]^=1;
    assert(hg_snapshot_record_class("edbad",5,"x",1,73)<0);
    assert(hg_snapshot_record_class("ea1234",6,"x",1,73)<0);
    for(const char **p=(const char *[]){"dp","di","iw","su","rd","h2","vb","es","vif","mb","ms","sb","vr","de","in","ip","vp","next_id_counter","unknown",NULL};*p;++p)
        assert(hg_snapshot_record_class(*p,strlen(*p),"x",1,73)<0);
    free(b);b=NULL;
    raw("unknown",7,"retained",8);assert(hg_snapshot_export(73,group,(struct hg_meta_position){2,11},&b,&nb)==-EOPNOTSUPP);
    hg_kv_shutdown();
    for(int failure=0;failure<=2;++failure) {
        char name[40];snprintf(name,sizeof(name),"target-%d",failure);open_new(argv[1],name);
        uint64_t local;assert(!hg_kv_alloc_estripe_id(2,&local));assert(!hg_kv_put_estripe_chunk(local,(const uint8_t *)"target",6));
        inject=failure;int rc=hg_snapshot_install(&view);inject=0;assert(rc==(failure?-EIO:0));
        if(failure) {hg_kv_shutdown();char path[1024];snprintf(path,sizeof(path),"%s/%s",argv[1],name);assert(!hg_kv_open_existing(path));assert(!hg_meta_store_open());}
        struct hg_meta_position position;assert(!hg_meta_store_applied(&position));assert(position.index==(failure==1?0:8));
        uint8_t *bytes;size_t n;assert(!hg_kv_get_estripe_chunk(local,&bytes,&n));assert(n==6 && !memcmp(bytes,"target",6));free(bytes);
        assert(hg_kv_get_estripe_chunk(physical,&bytes,&n)<0);
        uint64_t next;assert(!hg_kv_alloc_estripe_id(2,&next));assert(next==local+1);
        if(failure==1)assert(!hg_snapshot_install(&view));
        assert(!hg_snapshot_store_matches(&view,false));
        struct RaftCmd retry={.op_type=HG_OP_PUT_SETTING_TXN};retry.u.setting_txn.setting.cluster_id=73;
        strcpy(retry.u.setting_txn.setting.key,"test.key");strcpy(retry.u.setting_txn.setting.value,"one");
        retry.u.setting_txn.request_length=5;memcpy(retry.u.setting_txn.request,"first",5);
        struct hg_meta_txn *replay=NULL;assert(hg_mutation_begin(&retry,(struct hg_meta_position){2,10},"first",5,&replay)==HG_META_REPLAY);
        struct hg_meta_result result;assert(!hg_meta_txn_commit(&replay,&result));assert(result.replayed && result.original_position.index==3);
        mutate(12,"third","three");assert(!hg_snapshot_store_matches(&view,true));assert(hg_snapshot_install(&view)<0);
        hg_kv_shutdown();
    }
    hg_snapshot_view_close(&view);free(a);free(b);
    open_new(argv[1],"parallel");pthread_t writer;assert(!pthread_create(&writer,NULL,concurrent_writer,NULL));
    for(unsigned pass=0;pass<30;++pass) {
        a=NULL;na=0;assert(!hg_snapshot_export(73,group,(struct hg_meta_position){2,100},&a,&na));
        assert(!hg_snapshot_decode(a,na,73,group,&view));
        const struct hg_snapshot_record *left=NULL,*right=NULL;
        for(size_t i=0;i<view.count;++i)if(view.records[i].key_length>=2 && !memcmp(view.records[i].key,"gs",2)) {
            if(!left)left=&view.records[i];else right=&view.records[i];
        }
        if(view.metadata.index) {
            assert(left && right && left->length==right->length && !memcmp(left->value,right->value,left->length));
            char number[30];snprintf(number,sizeof(number),"%llu",(unsigned long long)view.metadata.index);
            assert(left->length==8+strlen(number) && !memcmp(left->value+8,number,strlen(number)));
        } else assert(!left && !right);
        hg_snapshot_view_close(&view);free(a);
    }
    assert(!pthread_join(writer,NULL));hg_kv_shutdown();
    puts("PASS deterministic portable encoding, strict integrity/format/prefix/control validation, atomic installation, uncertain writes/reopen, idempotency controls/counters and physical isolation");return 0;
}
