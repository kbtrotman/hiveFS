#define _GNU_SOURCE
#include "hive_guard_cluster.h"
#include <openssl/evp.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>
#include <stdlib.h>
#include <dirent.h>
#include <inttypes.h>
#include <raft/uv.h>
#define MANIFEST_MAX 65536u
#define GENESIS_FILE_MAX 32768u
const struct hg_storage_member_config *hg_storage_self(const struct hg_runtime_config *cfg)
{
    for (size_t i=0;i<cfg->storage_count;++i) if (cfg->storage[i].id==cfg->node_id) return &cfg->storage[i];
    return NULL;
}
const struct hg_raft_member_config *hg_raft_self(const struct hg_runtime_config *cfg)
{
    for (size_t i=0;i<cfg->raft_count;++i) if (cfg->raft[i].id==cfg->node_id) return &cfg->raft[i];
    return NULL;
}
static void integer(uint8_t *buf,size_t *pos,uint64_t v,unsigned width)
{ for(unsigned i=0;i<width;++i) buf[(*pos)++]=(uint8_t)(v>>(8*(width-1-i))); }
static void text(uint8_t *buf,size_t *pos,const char *value)
{
    size_t n=strlen(value); integer(buf,pos,n,2); memcpy(buf+*pos,value,n); *pos+=n;
}
static int raft_order(const void *a,const void *b)
{
    uint64_t x=((const struct hg_raft_member_config *)a)->id,y=((const struct hg_raft_member_config *)b)->id;
    return (x>y)-(x<y);
}
static int storage_order(const void *a,const void *b)
{
    uint32_t x=((const struct hg_storage_member_config *)a)->id,y=((const struct hg_storage_member_config *)b)->id;
    return (x>y)-(x<y);
}
/* The configuration parser has already bounded/count-checked all fields. Sort by
 * identity so differently ordered JSON lists yield exactly the same genesis. */
static size_t canonical(const struct hg_runtime_config *cfg,uint8_t buf[MANIFEST_MAX],uint64_t *seed)
{
    struct hg_raft_member_config raft[HG_CONFIG_MAX_MEMBERS];
    struct hg_storage_member_config storage[HG_CONFIG_MAX_MEMBERS];
    memcpy(raft,cfg->raft,cfg->raft_count*sizeof(*raft));
    memcpy(storage,cfg->storage,cfg->storage_count*sizeof(*storage));
    qsort(raft,cfg->raft_count,sizeof(*raft),raft_order);
    qsort(storage,cfg->storage_count,sizeof(*storage),storage_order);
    *seed=0;
    for(size_t i=0;i<cfg->raft_count;++i) if(raft[i].voter) { *seed=raft[i].id; break; }
    size_t p=0; memcpy(buf,"HGCM\0\1\0\0",8);p=8;
    integer(buf,&p,cfg->cluster_id,8);integer(buf,&p,*seed,8);
    integer(buf,&p,cfg->raft_count,2);integer(buf,&p,cfg->storage_count,2);
    for(size_t i=0;i<cfg->raft_count;++i) {
        integer(buf,&p,raft[i].id,8);integer(buf,&p,raft[i].voter,1);text(buf,&p,raft[i].address);
    }
    for(size_t i=0;i<cfg->storage_count;++i) {
        integer(buf,&p,storage[i].id,4);text(buf,&p,storage[i].address);
        integer(buf,&p,storage[i].guard_port,2);integer(buf,&p,storage[i].stripe_port,2);
        integer(buf,&p,storage[i].capacity_bytes,8);
    }
    return p;
}
static uint64_t get_integer(const uint8_t *p,unsigned width)
{uint64_t n=0;for(unsigned i=0;i<width;++i)n=n<<8|p[i];return n;}
static bool genesis_name(const char *name,bool *segment)
{
    if(!strcmp(name,"metadata1") || !strcmp(name,"metadata2")){*segment=false;return true;}
    uint64_t first,last;int consumed=0;
    *segment=true;
    return sscanf(name,"%"SCNu64"-%"SCNu64"%n",&first,&last,&consumed)==2 &&
        consumed==(int)strlen(name) && first==1 && last==1 && name[0]>='0' && name[0]<='9';
}
/* Native libraft creates the sole genesis configuration/log once. We archive
 * these actual disk bytes, not a reimplementation of libraft's persisted format. */
static int create_genesis(const struct hg_runtime_config *cfg,uint64_t seed,
                          uint8_t bytes[MANIFEST_MAX],size_t *length)
{
    char temp[HG_CONFIG_PATH_SIZE+32];snprintf(temp,sizeof(temp),"%s.genesis-XXXXXX",cfg->cluster_manifest);
    if(!mkdtemp(temp))return -errno;
    struct raft_uv_transport transport={.version=1};struct raft_io io={0};
    struct raft_fsm fsm={.version=1};struct raft raft;uv_loop_t loop;
    bool transport_open=false,io_open=false,raft_open=false;
    int rc=uv_loop_init(&loop);
    if(rc)goto remove_dir;
    rc=raft_uv_tcp_init(&transport,&loop);
    if(rc)goto close_loop;
    transport_open=true;
    rc=raft_uv_init(&io,&loop,temp,&transport);
    if(rc)goto cleanup;
    io_open=true;
    const char *address=NULL;
    for(size_t i=0;i<cfg->raft_count;++i)if(cfg->raft[i].id==seed)address=cfg->raft[i].address;
    rc=raft_init(&raft,&io,&fsm,seed,address);
    if(rc)goto cleanup;
    raft_open=true;
    struct hg_raft_member_config members[HG_CONFIG_MAX_MEMBERS];
    memcpy(members,cfg->raft,cfg->raft_count*sizeof(*members));
    qsort(members,cfg->raft_count,sizeof(*members),raft_order);
    struct raft_configuration conf;raft_configuration_init(&conf);
    for(size_t i=0;!rc && i<cfg->raft_count;++i)
        rc=raft_configuration_add(&conf,members[i].id,members[i].address,members[i].voter?RAFT_VOTER:RAFT_STANDBY);
    if(!rc)rc=raft_bootstrap(&raft,&conf);
    raft_configuration_close(&conf);
cleanup:
    if(raft_open){raft_close(&raft,NULL);uv_run(&loop,UV_RUN_DEFAULT);}
    if(io_open)raft_uv_close(&io);
    if(transport_open)raft_uv_tcp_close(&transport);
close_loop:
    if(uv_loop_close(&loop) && !rc)rc=-EIO;
    if(!rc) {
        struct dirent **names=NULL;int count=scandir(temp,&names,NULL,alphasort);
        if(count<0)rc=-errno;
        size_t count_at=*length;integer(bytes,length,0,2);unsigned files=0;
        for(int i=0;i<count;++i) {
            const char *name=names[i]->d_name;
            if(strcmp(name,".") && strcmp(name,"..") && !rc) {
                bool segment;char path[768];snprintf(path,sizeof(path),"%s/%s",temp,name);
                int fd=open(path,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);struct stat st;
                if(!genesis_name(name,&segment) || fd<0 || fstat(fd,&st) || !S_ISREG(st.st_mode) ||
                   st.st_size<=0 || st.st_size>GENESIS_FILE_MAX ||
                   *length+2+strlen(name)+4+(size_t)st.st_size>MANIFEST_MAX)rc=-EBADMSG;
                else {
                    text(bytes,length,name);integer(bytes,length,st.st_size,4);
                    if(read(fd,bytes+*length,st.st_size)!=st.st_size)rc=-EIO;
                    else {*length+=(size_t)st.st_size;++files;}
                }
                if(fd>=0)close(fd);
            }
            free(names[i]);
        }
        free(names);
        if(files<2 || files>3)rc=-EBADMSG;
        bytes[count_at]=files>>8;bytes[count_at+1]=files;
    }
remove_dir:
    {
        DIR *d=opendir(temp);struct dirent *e;
        if(d){while((e=readdir(d)))if(strcmp(e->d_name,".") && strcmp(e->d_name,"..")) {
            char path[768];snprintf(path,sizeof(path),"%s/%s",temp,e->d_name);unlink(path);
        }closedir(d);}
        rmdir(temp);
    }
    return rc;
}
static int manifest_read(const struct hg_runtime_config *cfg,uint8_t bytes[MANIFEST_MAX],
                          size_t *length,uint64_t *seed)
{
    uint8_t expected[MANIFEST_MAX];size_t prefix=canonical(cfg,expected,seed);
    int fd=open(cfg->cluster_manifest,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);
    if(fd<0)return -errno;
    struct stat st;int rc=fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size<(off_t)(prefix+34) ||
        st.st_size>MANIFEST_MAX ? -EBADMSG:0;
    if(!rc){*length=st.st_size;if(read(fd,bytes,*length)!=(ssize_t)*length)rc=-EIO;}
    close(fd);
    if(!rc && memcmp(expected,bytes,prefix))rc=-EUCLEAN;
    return rc;
}
/* Validate every archive boundary/name before opening a destination. */
static int archive(const struct hg_runtime_config *cfg,const uint8_t *bytes,size_t length,bool install)
{
    uint8_t expected[MANIFEST_MAX];uint64_t seed;size_t pos=canonical(cfg,expected,&seed)+32;
    if(pos+2>length)return -EBADMSG;
    unsigned count=get_integer(bytes+pos,2);pos+=2;
    if(count<2 || count>3)return -EBADMSG;
    struct {char name[64];const uint8_t *value;size_t length;} files[3];
    unsigned segments=0,metadata=0;
    for(unsigned i=0;i<count;++i) {
        if(pos+2>length)return -EBADMSG;
        size_t n=get_integer(bytes+pos,2);pos+=2;
        if(!n || n>=sizeof(files[i].name) || n>length-pos || memchr(bytes+pos,0,n))return -EBADMSG;
        memcpy(files[i].name,bytes+pos,n);files[i].name[n]=0;pos+=n;
        bool segment;
        if(!genesis_name(files[i].name,&segment) || pos+4>length)return -EBADMSG;
        if(i && strcmp(files[i-1].name,files[i].name)>=0)return -EBADMSG;
        segments+=segment;metadata+=!segment;
        files[i].length=get_integer(bytes+pos,4);pos+=4;
        if(!files[i].length || files[i].length>GENESIS_FILE_MAX || files[i].length>length-pos)return -EBADMSG;
        files[i].value=bytes+pos;pos+=files[i].length;
    }
    if(pos!=length || segments!=1 || !metadata)return -EBADMSG;
    if(!install)return 0;
    for(unsigned i=0;i<count;++i) {
        char path[768];snprintf(path,sizeof(path),"%s/%s",cfg->raft_dir,files[i].name);
        int fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
        if(fd<0)return -errno;
        int rc=write(fd,files[i].value,files[i].length)==(ssize_t)files[i].length && !fsync(fd)?0:-EIO;
        close(fd);if(rc)return rc;
    }
    int fd=open(cfg->raft_dir,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(fd<0)return -errno;
    int rc=fsync(fd)?-errno:0;close(fd);return rc;
}
int hg_cluster_prepare(const struct hg_runtime_config *cfg)
{
    if(cfg->mode!=HG_MODE_CLUSTER_TEST || !cfg->cluster_manifest[0])return -EINVAL;
    /* Check without overwriting an existing artifact, then create exclusively. */
    struct stat exists;if(!lstat(cfg->cluster_manifest,&exists))return -EEXIST;
    if(errno!=ENOENT)return -errno;
    uint8_t bytes[MANIFEST_MAX];uint64_t seed;size_t n=canonical(cfg,bytes,&seed);
    if(getrandom(bytes+n,32,0)!=32)return -EIO;
    n+=32;int rc=create_genesis(cfg,seed,bytes,&n);
    if(rc)return rc;
    rc=archive(cfg,bytes,n,false);if(rc)return rc;
    int fd=open(cfg->cluster_manifest,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
    if(fd<0)return -errno;
    rc=write(fd,bytes,n)==(ssize_t)n && !fsync(fd)?0:-EIO;close(fd);
    char parent[HG_CONFIG_PATH_SIZE];strcpy(parent,cfg->cluster_manifest);
    char *slash=strrchr(parent,'/');if(slash==parent)slash[1]=0;else *slash=0;
    fd=open(parent,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(fd<0)return -errno;
    if(fsync(fd))rc=-errno;
    close(fd);
    if(!rc)fprintf(stderr,"hive_guard: shared cluster genesis prepared ONCE through libraft; initialize every fresh member from this exact manifest\n");
    return rc;
}
int hg_cluster_load(const struct hg_runtime_config *cfg,struct hg_cluster_bootstrap *out)
{
    if(!cfg->cluster_manifest[0])return -EINVAL;
    uint8_t bytes[MANIFEST_MAX];size_t n=0;uint64_t seed;
    int rc=manifest_read(cfg,bytes,&n,&seed);
    if(!rc)rc=archive(cfg,bytes,n,false);
    unsigned length=0;
    if(!rc && (!EVP_Digest(bytes,n,out->digest,&length,EVP_sha256(),NULL) || length!=32))rc=-EIO;
    if(!rc)out->seed=seed;
    return rc;
}
int hg_cluster_install_genesis(const struct hg_runtime_config *cfg,const struct hg_cluster_bootstrap *bootstrap)
{
    if(!cfg->initialize || cfg->mode!=HG_MODE_CLUSTER_TEST)return -EPERM;
    uint8_t bytes[MANIFEST_MAX],hash[32];size_t n=0;uint64_t seed;unsigned width=0;
    int rc=manifest_read(cfg,bytes,&n,&seed);
    if(!rc && (!EVP_Digest(bytes,n,hash,&width,EVP_sha256(),NULL) || width!=32))rc=-EIO;
    if(!rc && (seed!=bootstrap->seed || memcmp(hash,bootstrap->digest,32)))rc=-EUCLEAN;
    return rc?rc:archive(cfg,bytes,n,true);
}
