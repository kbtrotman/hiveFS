/* Accepted namespace helpers remain test-only. No fixture writer in the daemon. */
#define main accepted_namespace_main
#include "test_fs_namespace.c"
#undef main
#define REMOVE_GOLDEN "484752430001003f0000004f000000000001000000017800000000000000490000000000000001000000000000000b000166000000000000000000000000000000000000000000000000000000000000000000000000000000000700000008"
#define REPLACE_GOLDEN "484752430001004100000084000000000001000000017800000000000000490000000000000001000000000000000b0001660000000000000001000000000000000d00016400000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000007000000080000000000000000000000000000000000000000000000000000"
static struct RaftCmd removal(const char *id,uint64_t parent,const char *text,bool directory)
{
    struct RaftCmd c={.op_type=directory?HG_OP_FS_RMDIR:HG_OP_FS_UNLINK};
    c.u.fs_remove=(struct RaftFsRemoveTxn){.cluster_id=73,.request_length=strlen(id),.parent={1,parent},.name=name(text),.changed={7,8}};
    memcpy(c.u.fs_remove.request,id,strlen(id));return c;
}
static struct RaftCmd replacement(const char *id,uint64_t sp,const char *sn,uint64_t dp,const char *dn)
{
    struct RaftCmd old=rename_request(id,sp,sn,dp,dn),c={.op_type=HG_OP_FS_RENAME_REPLACE};c.u.fs_replace.common=old.u.fs_rename;c.u.fs_replace.common.changed=(struct hg_fs_time){7,8};return c;
}
static struct hg_fs_namespace_result life_good(struct RaftCmd *c)
{struct hg_meta_result r=apply(c);struct hg_fs_namespace_result out;assert(!r.code && !hg_fs_lifecycle_result_decode(r.data,r.length,&out));return out;}
static size_t seeks_,advances_;
void __real_rocksdb_iter_seek(rocksdb_iterator_t *,const char *,size_t);
void __wrap_rocksdb_iter_seek(rocksdb_iterator_t *it,const char *k,size_t n){++seeks_;__real_rocksdb_iter_seek(it,k,n);}
void __real_rocksdb_iter_next(rocksdb_iterator_t *);
void __wrap_rocksdb_iter_next(rocksdb_iterator_t *it){++advances_;__real_rocksdb_iter_next(it);}
static void lifecycle_codecs(void)
{
    struct RaftCmd c[3]={removal("x",11,"f",false),removal("x",11,"f",true),replacement("x",11,"f",13,"d")};
    for(unsigned i=0;i<3;++i){uint8_t *b;size_t n;struct RaftCmd out;assert(!hg_raft_command_encode(&c[i],&b,&n));if(i!=1)golden(b,n,i==0?REMOVE_GOLDEN:REPLACE_GOLDEN);
        for(size_t j=0;j<n;++j){assert(hg_raft_command_decode(b,j,&out));}
        assert(!hg_raft_command_decode(b,n,&out));b[19]=1;assert(hg_raft_command_decode(b,n,&out));free(b);}
    c[0].u.fs_remove.conditions=8;assert(!hg_fs_namespace_valid(&c[0],73));c[2].u.fs_replace.destination_presence=1;c[2].u.fs_replace.destination_conditions=1;c[2].u.fs_replace.expected_destination=oid(12);assert(!hg_fs_namespace_valid(&c[2],73));
    for(unsigned type=1;type<=6;++type){struct hg_fs_record record={.kind=HG_FS_INODE,.u.inode={.oid={1,12},.type=type,.mode=type==3?0777:0755,.generation=2,.lifecycle=HG_FS_RETAINED}};
        if(type==1)record.u.inode.content=HG_FS_CONTENT_EMPTY;
        if(type==3){record.u.inode.content=HG_FS_CONTENT_INLINE_TARGET;record.u.inode.size=HG_FS_TARGET_MAX;record.u.inode.target_length=HG_FS_TARGET_MAX;memset(record.u.inode.target,255,HG_FS_TARGET_MAX);}
        if(type>=5){record.u.inode.device_major=UINT32_MAX;record.u.inode.device_minor=UINT32_MAX;}
        uint8_t k[HG_FS_MAX_KEY],v[HG_FS_MAX_VALUE];size_t kn,vn;struct hg_fs_record out,sentinel;memset(&sentinel,0x55,sizeof(sentinel));
        assert(!hg_fs_record_encode(&record,k,sizeof(k),&kn,v,sizeof(v),&vn));assert(v[4]==0 && v[5]==2 && v[vn-1]==1);if(type==HG_FS_REGULAR)golden(v,vn,"484746520002020000000000000000650000000000000001000000000000000c01010000000001ed0000000000000000000000000000000200000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000001");
        assert(vn==(type==3?4214:type>=5?125:117));
        for(size_t j=0;j<vn;++j){out=sentinel;assert(hg_fs_record_decode(k,kn,v,j,&out));assert(!memcmp(&out,&sentinel,sizeof(out)));}
        assert(!hg_fs_record_decode(k,kn,v,vn,&out) && out.u.inode.lifecycle==HG_FS_RETAINED);
        v[vn-1]=0;assert(hg_fs_record_decode(k,kn,v,vn,&out));v[vn-1]=2;assert(hg_fs_record_decode(k,kn,v,vn,&out));v[vn-1]=1;
        v[5]=1;assert(hg_fs_record_decode(k,kn,v,vn,&out));record.u.inode.ordinary_links=1;assert(hg_fs_record_validate(&record));record.u.inode.ordinary_links=0;
        if(type==HG_FS_DIRECTORY){record.u.inode.has_parent=true;record.u.inode.parent=oid(11);assert(hg_fs_record_validate(&record));record.u.inode.parent=record.u.inode.oid;assert(hg_fs_record_validate(&record));record.u.inode.has_parent=false;record.u.inode.parent=(struct hg_fs_oid){0};record.u.inode.lifecycle=HG_FS_ACTIVE;assert(hg_fs_record_validate(&record));record.u.inode.lifecycle=HG_FS_RETAINED;}
        record.u.inode.oid.inode_id=11;assert(hg_fs_record_validate(&record));
    }
    const char *result_golden="48474c52000100000000000000000001000000000000000c0000000000000002000000000000000300000000000000000000000000000001010100010000000000000000000000000000000000000000000000000000000000000000000000000000000000000000";uint8_t result_bytes[104];
    for(unsigned j=0;j<104;++j){unsigned x;assert(sscanf(result_golden+2*j,"%2x",&x)==1);result_bytes[j]=x;}
    struct hg_fs_namespace_result result;assert(!hg_fs_lifecycle_result_decode(result_bytes,104,&result) && result.removed && result.lifecycle==HG_FS_RETAINED);
    for(unsigned j=0;j<104;++j)assert(hg_fs_lifecycle_result_decode(result_bytes,j,&result));
    result_bytes[103]=1;assert(hg_fs_lifecycle_result_decode(result_bytes,104,&result));result_bytes[103]=0;result_bytes[59]=2;assert(hg_fs_lifecycle_result_decode(result_bytes,104,&result));
    puts("PASS independent remove/replace BE goldens, packed/native, truncation and all retained inode payloads including 4214-byte symlink; no partial decode");
}
int main(int argc,char **argv)
{
    assert(argc==2);lifecycle_codecs();
#ifdef HG_NAMESPACE_CODEC_ONLY
    return 0;
#endif
    assert(!hg_kv_init(argv[1]) && !hg_meta_store_initialize());boot();create("a",11,"a",2);create("b",11,"b",2);
    struct hg_fs_read_result q;struct RaftCmd c;struct hg_fs_namespace_result result;
    for(unsigned type=1;type<=6;++type){if(type==2)continue;char id[32],text[32];snprintf(id,sizeof(id),"type-%u",type);snprintf(text,sizeof(text),"t%u",type);uint64_t id_=create(id,11,text,type);
        struct hg_fs_record before=inode(id_);snprintf(id,sizeof(id),"alias-%u",type);c=link_request(id,id_,12,text);good(&c);
        snprintf(id,sizeof(id),"unlink-%u",type);c=removal(id,11,text,false);result=life_good(&c);assert(result.removed && result.lifecycle==HG_FS_ACTIVE && inode(id_).u.inode.ordinary_links==1);
        assert(apply(&c).replayed);snprintf(id,sizeof(id),"last-%u",type);c=removal(id,12,text,false);result=life_good(&c);assert(result.lifecycle==HG_FS_RETAINED && child(12,text,&q)==-ENOENT);
        struct hg_fs_record after=inode(id_);assert(after.u.inode.generation==4 && after.u.inode.lifecycle==HG_FS_RETAINED && after.u.inode.ordinary_links==0 && after.u.inode.type==type && after.u.inode.target_length==before.u.inode.target_length && !memcmp(after.u.inode.target,before.u.inode.target,before.u.inode.target_length) && after.u.inode.device_major==before.u.inode.device_major);
        snprintf(id,sizeof(id),"retained-%u",type);c=link_request(id,id_,11,"resurrect");assert(apply(&c).code==HG_FS_NS_RETAINED);
        c=(struct RaftCmd){.op_type=HG_OP_FS_SETATTR,.u.fs_attr={.request_length=1,.request={(uint8_t)(32+type)},.cluster_id=73,.oid={1,id_},.mask=2,.uid=3,.changed={4,5}}};assert(apply(&c).code==HG_FS_NS_RETAINED);

    }
    /* Empty removal, bounded prefix proof and detached directory policy. */
    uint64_t d=create("empty",11,"empty",2);c=removal("rmdir",11,"empty",true);gets_=0;seeks_=advances_=0;result=life_good(&c);assert(result.lifecycle==HG_FS_RETAINED && gets_<=20 && seeks_==1 && advances_==0);
    struct hg_fs_record detached=inode(d);assert(!detached.u.inode.has_parent && !detached.u.inode.parent.inode_id && !detached.u.inode.subdirectories);
    struct hg_fs_read_request pageq={.kind=HG_FS_READ_PAGE,.cluster_id=73,.oid={1,d},.limit=8,.byte_limit=2048};assert(hg_fs_read_execute(&pageq,&q)==-ESTALE);
    c=link_request("retained-parent",14,d,"no");assert(apply(&c).code==HG_FS_NS_RETAINED);
    c=rename_request("retained-dest",11,"a",d,"no");assert(apply(&c).code==HG_FS_NS_RETAINED);
    for(unsigned type=1;type<=6;++type){char id[32],text[32];snprintf(id,sizeof(id),"nonempty%u",type);snprintf(text,sizeof(text),"e%u",type);create(id,12,text,type);c=removal(id,11,"a",true);assert(apply(&c).code==HG_FS_NS_NOT_EMPTY);}
    c=removal("wrong-type",11,"a",false);assert(apply(&c).code==HG_FS_NS_TYPE);c=removal("missing",11,"missing",false);assert(apply(&c).code==HG_FS_NS_SOURCE_MISSING);
    uint64_t f=create("source",11,"source",1),v=create("victim",13,"victim",3);struct hg_fs_record beforef=inode(f),beforev=inode(v),sp=inode(11),dp=inode(13);
    for(unsigned phase=1;phase<=9;++phase){char id[32];snprintf(id,sizeof(id),"replace-rollback%u",phase);c=replacement(id,11,"source",13,"victim");abort_phase=phase;max_phase=0;assert(apply(&c).code==HG_FS_NS_CYCLE && max_phase==phase);assert(!child(11,"source",&q) && !child(13,"victim",&q));assert(inode(f).u.inode.generation==beforef.u.inode.generation && inode(v).u.inode.lifecycle==HG_FS_ACTIVE && inode(11).u.inode.generation==sp.u.inode.generation && inode(13).u.inode.generation==dp.u.inode.generation);}
    c=replacement("replace",11,"source",13,"victim");result=life_good(&c);assert(result.has_replaced && result.replaced.inode_id==v && result.replaced_lifecycle==HG_FS_RETAINED && inode(f).u.inode.ordinary_links==1 && inode(v).u.inode.target_length==beforev.u.inode.target_length);
    for(unsigned phase=1;phase<=4;++phase){char id[32];snprintf(id,sizeof(id),"remove-rollback%u",phase);c=removal(id,13,"victim",false);abort_phase=phase;assert(apply(&c).code==HG_FS_NS_CYCLE);assert(inode(f).u.inode.lifecycle==HG_FS_ACTIVE && !child(13,"victim",&q));}
    struct hg_fs_record full=inode(f),original=full;full.u.inode.generation=UINT64_MAX;raw(&full);c=removal("exhausted",13,"victim",false);assert(apply(&c).code==HG_FS_GENERATION_EXHAUSTED);
    c=replacement("exhausted-noop",13,"victim",13,"victim");assert(!life_good(&c).changed);raw(&original);
    /* Corrupt count with real child prefix refuses; it cannot be mistaken for empty. */
    full=inode(12);struct hg_fs_record old=full;full.u.inode.subdirectories=0;raw(&full);c=removal("count",11,"a",true);assert(apply(&c).code==HG_FS_NS_NOT_EMPTY);raw(&old);
    /* All actual mutation arithmetic remains checked; no-op ignores exhausted capacity. */
    original=inode(f);
    full=original;full.u.inode.generation=UINT64_MAX;raw(&full);
    c=replacement("victim-full",13,"victim",11,"a");assert(apply(&c).code==HG_FS_NS_TYPE);raw(&original);
    uint64_t victim2=create("victim2",11,"victim2",1);struct hg_fs_record victim2_before=inode(victim2);full=victim2_before;full.u.inode.generation=UINT64_MAX;raw(&full);
    c=replacement("victim-gen-full",13,"victim",11,"victim2");assert(apply(&c).code==HG_FS_GENERATION_EXHAUSTED);raw(&victim2_before);
    struct hg_fs_record root_before=inode(11);full=root_before;full.u.inode.generation=UINT64_MAX;raw(&full);c=removal("parent-gen-full",11,"victim2",false);assert(apply(&c).code==HG_FS_GENERATION_EXHAUSTED);raw(&root_before);
    uint64_t empty2=create("empty2",11,"empty2",2);
    for(unsigned phase=1;phase<=4;++phase){char id[32];snprintf(id,sizeof(id),"rmdir-rollback%u",phase);c=removal(id,11,"empty2",true);abort_phase=phase;assert(apply(&c).code==HG_FS_NS_CYCLE && inode(empty2).u.inode.lifecycle==HG_FS_ACTIVE && inode(empty2).u.inode.has_parent && !child(11,"empty2",&q));}
    uint64_t dir_s=create("net-source",11,"net-source",2),dir_v=create("net-victim",11,"net-victim",2);
    root_before=inode(11);full=root_before;full.u.inode.subdirectories=1;raw(&full);c=replacement("net-corruption",11,"net-source",11,"net-victim");struct hg_meta_result net_result;assert(run(&c,&net_result)==-EUCLEAN);raw(&root_before);
    assert(inode(dir_s).u.inode.lifecycle==HG_FS_ACTIVE && inode(dir_v).u.inode.lifecycle==HG_FS_ACTIVE);
    /* Isolated invalid authoritative graphs: retained is explicit, not orphan tolerance. */
    struct hg_fs_record retained=inode(v),corrupt=retained;corrupt.u.inode.lifecycle=HG_FS_ACTIVE;raw(&corrupt);assert(hg_snapshot_validate_store(73));raw(&retained);
    original=inode(f);corrupt=original;corrupt.u.inode.lifecycle=HG_FS_RETAINED;corrupt.u.inode.ordinary_links=0;raw(&corrupt);assert(hg_snapshot_validate_store(73));raw(&original);
    uint64_t ed=create("empty-parent",11,"empty-parent",2);create("only-dir",ed,"only-dir",2);struct hg_fs_record parent_before=inode(ed);corrupt=parent_before;corrupt.u.inode.subdirectories=0;raw(&corrupt);
    c=removal("corrupt-count",11,"empty-parent",true);struct hg_meta_result rr;assert(run(&c,&rr)==-EUCLEAN);raw(&parent_before);
    /* A retained-bearing artifact must never be relabelled as the old capability. */
    assert(!hg_snapshot_validate_store(73));uint8_t group[32]={0},*snapshot=NULL;size_t sn;
    assert(!hg_snapshot_export(73,group,(struct hg_meta_position){1,position_},&snapshot,&sn));struct hg_snapshot_view view={0};assert(!hg_snapshot_decode(snapshot,sn,73,group,&view));
    snapshot[5]=6;unsigned digest_n;assert(EVP_Digest(snapshot,sn-32,snapshot+sn-32,&digest_n,EVP_sha256(),NULL) && digest_n==32);struct hg_snapshot_view rejected={0};assert(hg_snapshot_decode(snapshot,sn,73,group,&rejected)==-EPROTONOSUPPORT);snapshot[5]=7;assert(EVP_Digest(snapshot,sn-32,snapshot+sn-32,&digest_n,EVP_sha256(),NULL));
    hg_snapshot_view_close(&view);assert(!hg_snapshot_decode(snapshot,sn,73,group,&view));
    assert(!hg_snapshot_validate_store(73));hg_kv_shutdown();assert(!hg_kv_open_existing(argv[1]) && !hg_meta_store_open() && !hg_snapshot_validate_store(73));assert(inode(v).u.inode.lifecycle==HG_FS_RETAINED);hg_kv_shutdown();
    char install_path[1024];snprintf(install_path,sizeof(install_path),"%s-install",argv[1]);assert(!hg_kv_init(install_path) && !hg_meta_store_initialize());uint64_t handle;assert(!hg_kv_alloc_estripe_id(9,&handle) && !hg_kv_put_estripe_chunk(handle,(const uint8_t *)"local",5));
    assert(!hg_snapshot_install(&view) && !hg_snapshot_validate_store(73) && inode(v).u.inode.lifecycle==HG_FS_RETAINED);uint8_t *physical;size_t physical_n;assert(!hg_kv_get_estripe_chunk(handle,&physical,&physical_n) && physical_n==5 && !memcmp(physical,"local",5));free(physical);hg_kv_shutdown();
    /* Same committed prefix cannot silently rewrite immutable retained metadata. */
    assert(!hg_kv_open_existing(install_path) && !hg_meta_store_open());
    size_t ri=view.count;struct hg_fs_record changed_retained;
    for(size_t j=0;j<view.count;++j){struct hg_snapshot_record *row=&view.records[j];struct hg_fs_record rec;
        if(!hg_fs_record_decode(row->key,row->key_length,row->value,row->length,&rec) && rec.kind==HG_FS_INODE && rec.u.inode.lifecycle==HG_FS_RETAINED){ri=j;changed_retained=rec;break;}}
    assert(ri<view.count);changed_retained.u.inode.uid^=1;
    uint8_t changed_key[HG_FS_MAX_KEY],changed_value[HG_FS_MAX_VALUE];size_t ckn,cvn;assert(!hg_fs_record_encode(&changed_retained,changed_key,sizeof(changed_key),&ckn,changed_value,sizeof(changed_value),&cvn));
    const uint8_t *saved_value=view.records[ri].value;view.records[ri].value=changed_value;
    assert(hg_snapshot_install(&view)==-EUCLEAN && hg_snapshot_store_matches(&view,true)==-EUCLEAN);
    view.records[ri].value=saved_value;assert(!hg_snapshot_store_matches(&view,false));hg_kv_shutdown();hg_snapshot_view_close(&view);free(snapshot);
    printf("PASS real RocksDB retained lifecycle, every nondirectory, detachment, active fences, empty probes, nine replacement/four removal rollback stages; inode=%zu plan=%zu command=%zu result=%zu\n",sizeof(struct hg_fs_inode),sizeof(struct hg_fs_namespace_plan),sizeof(struct RaftCmd),sizeof(struct hg_fs_namespace_result));return 0;
}
