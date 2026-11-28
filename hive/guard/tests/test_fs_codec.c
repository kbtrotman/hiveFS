#include "hive_guard_fs_codec.h"
#include "fs_codec_vectors.h"
#include <assert.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

static struct hg_fs_record samples[7];
static size_t truncations, mutations, arbitrary;
static struct hg_fs_name name(const void *bytes, size_t n)
{
    struct hg_fs_name out = {0}; assert(n <= HG_FS_NAME_MAX);
    out.length = (uint16_t)n; memcpy(out.bytes, bytes, n); return out;
}
static void setup(void)
{
    samples[0] = (struct hg_fs_record){.kind=HG_FS_VOLUME,.u.volume={1,{1,11},1}};
    samples[1].kind = HG_FS_INODE;
    samples[1].u.inode = (struct hg_fs_inode){.oid={1,12},.type=HG_FS_REGULAR,
        .content=HG_FS_CONTENT_EMPTY,.mode=0644,.uid=0x01020304,.gid=UINT32_MAX,
        .generation=1,.ordinary_links=2,.atime={-1,999999999},.mtime={INT64_MIN,0},.ctime={INT64_MAX,1}};
    samples[2].kind = HG_FS_INODE;
    samples[2].u.inode = (struct hg_fs_inode){.oid={UINT64_MAX,11},.type=HG_FS_DIRECTORY,
        .has_parent=true,.parent={UINT64_MAX,11},.mode=0755,.uid=UINT32_MAX,
        .generation=UINT64_MAX,.subdirectories=UINT64_MAX,.mtime={1,2},.ctime={-2,3}};
    samples[3].kind = HG_FS_INODE;
    samples[3].u.inode = (struct hg_fs_inode){.oid={2,12},.type=HG_FS_DIRECTORY,
        .has_parent=true,.parent={1,11},.mode=0700,.uid=10,.gid=20,.generation=1,.ordinary_links=1};
    static const uint8_t raw[] = {'a',0x80,0xff};
    samples[4].kind = HG_FS_DENTRY;
    samples[4].u.entry = (struct hg_fs_entry){.parent={1,11},.child={2,12},
        .child_type=HG_FS_REGULAR,.generation=UINT64_C(0x0102030405060708),.name=name(raw,sizeof(raw))};
    samples[5] = samples[4]; samples[5].kind = HG_FS_ALIAS;
    samples[6] = (struct hg_fs_record){.kind=HG_FS_ANCHOR,
        .u.anchor={UINT64_C(0x1122334455667788),{7,11},1}};
}
static size_t unhex(const char *s, uint8_t *out)
{
    size_t n = strlen(s); assert(n % 2 == 0);
    for (size_t i = 0; i < n/2; ++i) {
        unsigned x; assert(sscanf(s+2*i,"%2x",&x)==1); out[i]=(uint8_t)x;
    }
    return n/2;
}
static void hex(const uint8_t *p, size_t n)
{ for(size_t i=0;i<n;++i)printf("%02x",p[i]);putchar('\n'); }
static void store(uint8_t *p, uint64_t x, unsigned n)
{ for(unsigned i=0;i<n;++i)p[i]=(uint8_t)(x>>(8*(n-i-1))); }
static int compare(const uint8_t *a,size_t an,const uint8_t *b,size_t bn)
{ int r=memcmp(a,b,an<bn?an:bn);return r?r:(an>bn)-(an<bn); }
static int decode_checked(const void *k,size_t kn,const void *v,size_t vn)
{
    struct hg_fs_record before,out;memset(&out,0xa5,sizeof(out));memcpy(&before,&out,sizeof(out));
    int rc=hg_fs_record_decode(k,kn,v,vn,&out);
    if(rc)assert(!memcmp(&before,&out,sizeof(out)));
    else {
        uint8_t key[HG_FS_MAX_KEY],value[HG_FS_MAX_VALUE];size_t kl=0,vl=0;
        assert(!hg_fs_record_encode(&out,key,sizeof(key),&kl,value,sizeof(value),&vl));
        assert(kl==kn && vl==vn && !memcmp(key,k,kn) && !memcmp(value,v,vn));
    }
    return rc;
}
static void failure(const void *k,size_t kn,const void *v,size_t vn)
{
    int rc=decode_checked(k,kn,v,vn);
    if(rc>=0) {
        fprintf(stderr,"Unexpected valid record: key bytes=%zu value bytes=%zu value=",kn,vn);
        for(size_t i=0;i<vn;++i)fprintf(stderr,"%02x",((const uint8_t *)v)[i]);
        fputc('\n',stderr);
    }
    assert(rc<0);
}
static void identity(void)
{
    struct hg_fs_oid ids[]={{1,11},{1,12},{UINT64_MAX,UINT64_MAX},{UINT64_C(0x0102030405060708),UINT64_MAX}};
    for(size_t n=0;n<sizeof(ids)/sizeof(ids[0]);++n) {
        uint8_t bytes[16];struct hg_fs_oid out={0};
        assert(!hg_fs_oid_encode(ids[n],bytes,sizeof(bytes)));
        assert(!hg_fs_oid_decode(bytes,sizeof(bytes),&out) && hg_fs_oid_equal(out,ids[n]));
        for(size_t i=0;i<16;++i) {
            struct hg_fs_oid saved=out;assert(hg_fs_oid_decode(bytes,i,&out)<0);assert(hg_fs_oid_equal(out,saved));
        }
    }
    uint8_t actual[16],expected[16];
    assert(!hg_fs_oid_encode(ids[3],actual,sizeof(actual)));
    unhex("0102030405060708ffffffffffffffff",expected);assert(!memcmp(actual,expected,16));
    for(uint64_t ino=0;ino<11;++ino) {
        struct hg_fs_oid id={1,ino};memset(actual,0xa5,16);
        assert(hg_fs_oid_encode(id,actual,16)==-EINVAL && actual[0]==0xa5);
        store(actual,1,8);store(actual+8,ino,8);struct hg_fs_oid out=ids[0];
        assert(hg_fs_oid_decode(actual,16,&out)==-EBADMSG && hg_fs_oid_equal(out,ids[0]));
    }
    assert(!hg_fs_oid_valid((struct hg_fs_oid){0,12}));
    assert(hg_fs_oid_encode(ids[0],actual,15)==-ENOSPC);
    assert(hg_fs_oid_decode(actual,17,&ids[0])==-EBADMSG);
}
static void vectors(bool print)
{
    for(size_t n=0;n<7;++n) {
        uint8_t k[512],v[512],gk[512],gv[512];size_t kn=0,vn=0;
        size_t gkn=unhex(golden_keys[n],gk),gvn=unhex(golden_values[n],gv);
        assert(!hg_fs_record_encode(&samples[n],k,sizeof(k),&kn,v,sizeof(v),&vn));
        assert(kn==gkn && vn==gvn && !memcmp(k,gk,kn) && !memcmp(v,gv,vn));
        assert(!decode_checked(k,kn,v,vn));
        struct hg_fs_key key;assert(!hg_fs_key_decode(k,kn,&key));
        uint8_t other[HG_FS_MAX_KEY];size_t length;
        assert(!hg_fs_key_encode(&key,other,sizeof(other),&length) && length==kn && !memcmp(k,other,kn));
        if(print){hex(k,kn);hex(v,vn);}
        for(size_t i=0;i<kn;++i){failure(k,i,v,vn);++truncations;}
        for(size_t i=0;i<vn;++i){failure(k,kn,v,i);++truncations;}
        struct hg_fs_record out;
        assert(!hg_fs_record_decode(k,kn,v,vn,&out));
        if(n==1)assert(out.u.inode.uid==0x01020304 && out.u.inode.gid==UINT32_MAX &&
            out.u.inode.mtime.seconds==INT64_MIN && out.u.inode.ctime.seconds==INT64_MAX);
        if(n==2)assert(out.u.inode.generation==UINT64_MAX && out.u.inode.subdirectories==UINT64_MAX &&
            hg_fs_oid_equal(out.u.inode.oid,out.u.inode.parent));
        if(n==3)assert(out.u.inode.parent.origin_volume_id==1 && out.u.inode.oid.origin_volume_id==2);
    }
}
static void errors(void)
{
    uint8_t k[512],v[512],a[512],b[512];size_t kn,vn;
    for(size_t n=0;n<7;++n) {
        assert(!hg_fs_record_encode(&samples[n],k,sizeof(k),&kn,v,sizeof(v),&vn));
        memcpy(a,k,kn);a[5]=2;assert(decode_checked(a,kn,v,vn)==-EPROTONOSUPPORT);
        memcpy(a,k,kn);a[6]=200;assert(decode_checked(a,kn,v,vn)==-EOPNOTSUPP);
        for(size_t i=0;i<5;++i){memcpy(a,k,kn);a[i]^=0x20;failure(a,kn,v,vn);}
        memcpy(b,v,vn);b[5]=2;assert(decode_checked(k,kn,b,vn)==-EPROTONOSUPPORT);
        memcpy(b,v,vn);b[6]=200;assert(decode_checked(k,kn,b,vn)==-EOPNOTSUPP);
        memcpy(b,v,vn);b[6]=v[6]==HG_FS_VOLUME?HG_FS_ANCHOR:HG_FS_VOLUME;failure(k,kn,b,vn);
        for(size_t i=7;i<12;++i){memcpy(b,v,vn);b[i]=1;failure(k,kn,b,vn);}
        memcpy(b,v,vn);store(b+12,UINT32_MAX,4);assert(decode_checked(k,kn,b,vn)==-E2BIG);
        memcpy(b,v,vn);store(b+12,vn-17,4);failure(k,kn,b,vn);
        memcpy(b,v,vn);b[vn]=0;failure(k,kn,b,vn+1);
        memcpy(a,k,kn);a[kn]=0;failure(a,kn+1,v,vn);
        failure(k,kn,v,HG_FS_MAX_VALUE+1);
        struct hg_fs_key before,key;memset(&key,0xa5,sizeof(key));memcpy(&before,&key,sizeof(key));
        for(size_t i=0;i<kn;++i) {
            assert(hg_fs_key_decode(k,i,&key)<0);assert(!memcmp(&key,&before,sizeof(key)));
        }
        size_t kl=999,vl=888;memset(a,0xa5,sizeof(a));memset(b,0x5a,sizeof(b));
        assert(hg_fs_record_encode(&samples[n],a,kn-1,&kl,b,sizeof(b),&vl)==-ENOSPC);
        assert(kl==999 && vl==888 && a[0]==0xa5 && b[0]==0x5a);
        assert(hg_fs_record_encode(&samples[n],a,sizeof(a),&kl,b,vn-1,&vl)==-ENOSPC);
        assert(kl==999 && vl==888 && a[0]==0xa5 && b[0]==0x5a);
    }
    assert(!hg_fs_record_encode(&samples[1],k,sizeof(k),&kn,v,sizeof(v),&vn));
    size_t offsets[]={32,33,34,35,36,56,72,88,100,112};
    for(size_t n=0;n<sizeof(offsets)/sizeof(offsets[0]);++n){memcpy(b,v,vn);b[offsets[n]]=0xff;failure(k,kn,b,vn);}
    memcpy(b,v,vn);store(b+88,1000000000,4);failure(k,kn,b,vn);
    memcpy(b,v,vn);store(b+48,0,8);failure(k,kn,b,vn);
    memcpy(b,v,vn);store(b+16,2,8);failure(k,kn,b,vn); /* Valid inode, wrong global key. */
    assert(!hg_fs_record_encode(&samples[4],k,sizeof(k),&kn,v,sizeof(v),&vn));
    for(size_t o=49;o<52;++o){memcpy(b,v,vn);b[o]=1;failure(k,kn,b,vn);}
    memcpy(b,v,vn);store(b+60,256,2);failure(k,kn,b,vn);
    memcpy(b,v,vn);store(b+16,3,8);failure(k,kn,b,vn);
    memcpy(b,v,vn);store(b+32,3,8);assert(!decode_checked(k,kn,b,vn)); /* Child is a value, not part of the parent/name key. */
    memcpy(b,v,vn);b[62]='b';failure(k,kn,b,vn);
    assert(!hg_fs_record_encode(&samples[5],k,sizeof(k),&kn,v,sizeof(v),&vn));
    memcpy(b,v,vn);store(b+32,3,8);failure(k,kn,b,vn);
    assert(!hg_fs_record_encode(&samples[0],k,sizeof(k),&kn,v,sizeof(v),&vn));
    memcpy(b,v,vn);store(b+16,2,8);store(b+24,2,8);failure(k,kn,b,vn);
    assert(!hg_fs_record_encode(&samples[6],k,sizeof(k),&kn,v,sizeof(v),&vn));
    memcpy(b,v,vn);store(b+16,3,8);failure(k,kn,b,vn);
}
static void validation(void)
{
    struct hg_fs_record r=samples[1];
    r.u.inode.type=3;assert(hg_fs_record_validate(&r)==-EOPNOTSUPP);
    r=samples[1];r.u.inode.size=UINT64_MAX;assert(hg_fs_record_validate(&r)==-EOPNOTSUPP);
    r=samples[1];r.u.inode.generation=0;assert(hg_fs_record_validate(&r)==-EINVAL);
    r=samples[1];r.u.inode.parent=(struct hg_fs_oid){1,11};assert(hg_fs_record_validate(&r)==-EINVAL);
    r=samples[1];r.u.inode.oid.inode_id=11;assert(hg_fs_record_validate(&r)==-EINVAL);
    r=samples[2];r.u.inode.parent.origin_volume_id=1;assert(hg_fs_record_validate(&r)==-EINVAL);
    r=samples[3];r.u.inode.parent=r.u.inode.oid;assert(hg_fs_record_validate(&r)==-EINVAL);
    r=samples[3];r.u.inode.ordinary_links=2;assert(hg_fs_record_validate(&r)==-EINVAL);
    r=samples[1];r.u.inode.mode=0100644;assert(hg_fs_record_validate(&r)==-EINVAL);
    r=samples[0];r.u.volume.root.origin_volume_id=2;assert(hg_fs_record_validate(&r)==-EINVAL);
    r=samples[6];r.u.anchor.root.inode_id=12;assert(hg_fs_record_validate(&r)==-EINVAL);
    const char *bad[]={"",".","..","a/b"};
    for(size_t n=0;n<4;++n){r=samples[4];r.u.entry.name=name(bad[n],strlen(bad[n]));assert(hg_fs_record_validate(&r)==-EINVAL);}
    r=samples[4];r.u.entry.name.bytes[1]=0;assert(hg_fs_record_validate(&r)==-EINVAL);
    r=samples[4];r.u.entry.name.length=256;assert(hg_fs_record_validate(&r)==-EINVAL);
    r=samples[4];r.u.entry.name.length=UINT16_MAX;assert(hg_fs_record_validate(&r)==-EINVAL);
    r=samples[4];r.u.entry.parent=r.u.entry.child;assert(hg_fs_record_validate(&r)==-EINVAL);
    r=samples[4];r.u.entry.generation=0;assert(hg_fs_record_validate(&r)==-EINVAL);
    r=samples[1];r.u.inode.oid=(struct hg_fs_oid){UINT64_MAX,UINT64_MAX};r.u.inode.uid=UINT32_MAX;
    r.u.inode.gid=UINT32_MAX;r.u.inode.mode=07777;r.u.inode.ordinary_links=UINT64_MAX;r.u.inode.generation=UINT64_MAX;
    uint8_t k[HG_FS_MAX_KEY],v[HG_FS_MAX_VALUE];size_t kn,vn;
    assert(!hg_fs_record_encode(&r,k,sizeof(k),&kn,v,sizeof(v),&vn));assert(!decode_checked(k,kn,v,vn));
    r=samples[0];r.u.volume.volume_id=UINT64_MAX;r.u.volume.root.origin_volume_id=UINT64_MAX;r.u.volume.generation=UINT64_MAX;
    assert(!hg_fs_record_encode(&r,k,sizeof(k),&kn,v,sizeof(v),&vn));assert(!decode_checked(k,kn,v,vn));
    r=samples[6];r.u.anchor.cluster_id=UINT64_MAX;r.u.anchor.generation=UINT64_MAX;
    assert(!hg_fs_record_encode(&r,k,sizeof(k),&kn,v,sizeof(v),&vn));assert(!decode_checked(k,kn,v,vn));
    r=samples[4];r.u.entry.name.length=HG_FS_NAME_MAX;memset(r.u.entry.name.bytes,0xff,HG_FS_NAME_MAX);
    assert(!hg_fs_record_encode(&r,k,sizeof(k),&kn,v,sizeof(v),&vn));assert(vn==HG_FS_MAX_VALUE && kn==279);
    assert(!decode_checked(k,kn,v,vn));r.kind=HG_FS_ALIAS;
    assert(!hg_fs_record_encode(&r,k,sizeof(k),&kn,v,sizeof(v),&vn));assert(kn==HG_FS_MAX_KEY);assert(!decode_checked(k,kn,v,vn));
    struct hg_fs_key valid_key={.kind=HG_FS_INODE,.u.inode={1,12}};
    memset(k,0xa5,sizeof(k));kn=123;
    assert(hg_fs_key_encode(&valid_key,k,22,&kn)==-ENOSPC && kn==123 && k[0]==0xa5);
    assert(hg_fs_prefix_encode(HG_FS_DENTRY,(struct hg_fs_oid){1,11},k,HG_FS_PARENT_PREFIX-1,&kn)==-ENOSPC && kn==123 && k[0]==0xa5);
    assert(hg_fs_prefix_encode(HG_FS_ALIAS,(struct hg_fs_oid){0,12},k,sizeof(k),&kn)==-EINVAL && kn==123 && k[0]==0xa5);
    r=samples[1];r.u.inode.generation=0;vn=456;memset(v,0x5a,sizeof(v));
    assert(hg_fs_record_encode(&r,k,sizeof(k),&kn,v,sizeof(v),&vn)==-EINVAL && kn==123 && vn==456 && k[0]==0xa5 && v[0]==0x5a);
    assert(hg_fs_key_encode(NULL,k,sizeof(k),&kn)==-EINVAL);
    assert(hg_fs_record_validate(NULL)==-EINVAL && hg_fs_key_validate(NULL)==-EINVAL);
    assert(hg_fs_record_decode(NULL,0,v,0,&r)==-EINVAL);
    assert(hg_fs_record_encode(NULL,k,sizeof(k),&kn,v,sizeof(v),&vn)==-EINVAL);
}
static void ordering(void)
{
    const uint8_t n0[]={'a'},n1[]={'a',1},n2[]={'a','a'},n3[]={'a',0x80},n4[]={0x80},n5[]={0xff};
    const uint8_t *names[]={n0,n1,n2,n3,n4,n5};size_t lengths[]={1,2,2,2,1,1};
    uint8_t previous[HG_FS_MAX_KEY],key[HG_FS_MAX_KEY],prefix[HG_FS_PARENT_PREFIX];size_t prev=0,kn,pn;
    for(unsigned kind=HG_FS_DENTRY;kind<=HG_FS_ALIAS;++kind) {
        prev=0;assert(!hg_fs_prefix_encode(kind,kind==HG_FS_DENTRY?(struct hg_fs_oid){1,11}:(struct hg_fs_oid){2,12},prefix,sizeof(prefix),&pn));
        assert(pn==HG_FS_PARENT_PREFIX);
        for(size_t n=0;n<6;++n) {
            struct hg_fs_record r=samples[4];r.kind=kind;r.u.entry.name=name(names[n],lengths[n]);
            uint8_t value[HG_FS_MAX_VALUE];size_t vn;
            assert(!hg_fs_record_encode(&r,key,sizeof(key),&kn,value,sizeof(value),&vn));
            assert(!memcmp(key,prefix,pn));if(prev)assert(compare(previous,prev,key,kn)<0);
            memcpy(previous,key,kn);prev=kn;
        }
    }
    struct hg_fs_key a={.kind=HG_FS_INODE,.u.inode={1,12}},b=a;b.u.inode.origin_volume_id=2;
    assert(!hg_fs_key_encode(&a,previous,sizeof(previous),&prev));assert(!hg_fs_key_encode(&b,key,sizeof(key),&kn));
    assert(compare(previous,prev,key,kn)<0); /* Same inode number, independent origin. */
    a.kind=HG_FS_DENTRY;a.u.dentry.parent=(struct hg_fs_oid){1,11};a.u.dentry.name=name("a",1);b=a;b.u.dentry.parent.origin_volume_id=2;
    assert(!hg_fs_key_encode(&a,previous,sizeof(previous),&prev));assert(!hg_fs_key_encode(&b,key,sizeof(key),&kn));
    assert(memcmp(previous,key,HG_FS_PARENT_PREFIX));
    assert(!hg_fs_prefix_encode(HG_FS_DENTRY,a.u.dentry.parent,prefix,sizeof(prefix),&pn));
    assert(!memcmp(previous,prefix,pn) && memcmp(key,prefix,pn));
    struct hg_fs_key ca={.kind=HG_FS_ALIAS};ca.u.alias.child=(struct hg_fs_oid){1,12};ca.u.alias.parent=(struct hg_fs_oid){1,11};ca.u.alias.name=name("same",4);
    struct hg_fs_key cb=ca;cb.u.alias.child.origin_volume_id=2;
    assert(!hg_fs_key_encode(&ca,previous,sizeof(previous),&prev));assert(!hg_fs_key_encode(&cb,key,sizeof(key),&kn));
    assert(!hg_fs_prefix_encode(HG_FS_ALIAS,ca.u.alias.child,prefix,sizeof(prefix),&pn));
    assert(!memcmp(previous,prefix,pn) && memcmp(key,prefix,pn));
    size_t saved=pn;assert(hg_fs_prefix_encode(HG_FS_INODE,(struct hg_fs_oid){1,12},prefix,sizeof(prefix),&pn)==-EINVAL && pn==saved);
    for(unsigned kind=HG_FS_DENTRY;kind<=HG_FS_ALIAS;++kind) {
        struct hg_fs_record r=samples[4];r.kind=kind;uint8_t value[HG_FS_MAX_VALUE];size_t vn;
        r.u.entry.name=name("one",3);assert(!hg_fs_record_encode(&r,previous,sizeof(previous),&prev,value,sizeof(value),&vn));
        r.u.entry.name=name("two",3);assert(!hg_fs_record_encode(&r,key,sizeof(key),&kn,value,sizeof(value),&vn));
        assert(compare(previous,prev,key,kn)<0 && r.u.entry.child.origin_volume_id==2 && r.u.entry.child.inode_id==12);
    }
    a=(struct hg_fs_key){.kind=HG_FS_INODE,.u.inode={7,11}};
    assert(!hg_fs_key_encode(&a,key,sizeof(key),&kn));assert(kn==23); /* Root globally addressable without anchor/path/placement. */
}
static uint32_t random_word(void)
{static uint32_t n=0xbadcafeu;n^=n<<13;n^=n>>17;n^=n<<5;return n;}
static void fuzz(void)
{
    uint8_t k[512],v[512],basek[512],basev[512];
    for(size_t n=0;n<5000;++n) {
        size_t kn=random_word()%sizeof(k),vn=random_word()%sizeof(v);
        for(size_t i=0;i<kn;++i)k[i]=(uint8_t)random_word();
        for(size_t i=0;i<vn;++i)v[i]=(uint8_t)random_word();
        assert(decode_checked(k,kn,v,vn)<0);++arbitrary;
    }
    for(size_t n=0;n<7;++n) {
        size_t kn,vn;assert(!hg_fs_record_encode(&samples[n],basek,sizeof(basek),&kn,basev,sizeof(basev),&vn));
        for(size_t j=0;j<1000;++j) {
            memcpy(k,basek,kn);memcpy(v,basev,vn);size_t i=random_word()%(kn+vn);
            if(i<kn)k[i]^=(uint8_t)(1u<<(random_word()%8));else v[i-kn]^=(uint8_t)(1u<<(random_word()%8));
            (void)decode_checked(k,kn,v,vn);++mutations;
        }
    }
}
int main(int argc,char **argv)
{
    setup();bool print=argc==2 && !strcmp(argv[1],"--vectors");
    if(print){vectors(true);return 0;}
    identity();vectors(false);errors();validation();ordering();fuzz();
    printf("PASS 7 independent golden record/key vectors; fixed-width integer/signed-time boundaries, all five families and global root lookup keys\n");
    puts("PASS same inode/different origins, foreign-parent directory representation, ordinary aliases, parent prefixes and raw-byte ordering");
    printf("PASS %zu truncated prefixes, %zu arbitrary frames and %zu valid-frame mutations; decode failures publish no partial output\n",truncations,arbitrary,mutations);
    puts("PASS reserved IDs/names/types/times/fields, key/value identity agreement, maximum names/attributes and explicit deferred content rejection");
    return 0;
}
