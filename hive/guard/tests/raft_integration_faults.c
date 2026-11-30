#define _GNU_SOURCE
/* Link-time fault injection for real-library integration tests only. This file
 * is outside the daemon source glob; no fault environment is read in production. */
#include "../hive_guard_consensus.h"
#include "../hive_guard_kv_internal.h"
#include <rocksdb/c.h>
#include <signal.h>
#include <unistd.h>
static bool armed,fs_read_active;
static const char *file_setting(const char *environment,char *value,size_t capacity)
{
    const char *path=getenv(environment);if(!path)return NULL;
    FILE *file=fopen(path,"r");if(!file)return NULL;
    char *found=fgets(value,capacity,file);fclose(file);
    if(found)value[strcspn(value,"\r\n")]=0;
    return found;
}
void __real_hg_consensus_event(const char *, uint64_t, uint64_t, uint64_t, uint64_t);
void __wrap_hg_consensus_event(const char *phase, uint64_t index, uint64_t stored,
                              uint64_t committed, uint64_t applied)
{
    __real_hg_consensus_event(phase,index,stored,committed,applied);
    if(!strcmp(phase,"fs_read_barrier")) {
        fs_read_active=true;
        if(getenv("HG_TEST_FS_READ_DELAY"))usleep(500000);
    }
    if(!strcmp(phase,"fs_read_complete"))fs_read_active=false;
    if (!strcmp(phase,"before_proposal") || !strcmp(phase,"committed_before_apply") ||
        !strcmp(phase,"snapshot_before_capture") || !strcmp(phase,"snapshot_before_install")) armed = true;
    char setting[80];const char *fail=file_setting("HG_TEST_CRASH_PHASE_FILE",setting,sizeof(setting));
    if(!fail)fail=getenv("HG_TEST_CRASH_PHASE");
    if (armed && fail && !strcmp(phase,fail)) {
        fprintf(stderr,"TEST kill at %s\n",phase); fflush(stderr); kill(getpid(),SIGKILL);
    }
}
void __real_rocksdb_write(rocksdb_t *, const rocksdb_writeoptions_t *, rocksdb_writebatch_t *, char **);
void __wrap_rocksdb_write(rocksdb_t *db, const rocksdb_writeoptions_t *opt,
                          rocksdb_writebatch_t *batch, char **error)
{
    char setting[80];const char *fail=file_setting("HG_TEST_WRITE_FAILURE_FILE",setting,sizeof(setting));
    if(!fail)fail=getenv("HG_TEST_WRITE_FAILURE");
    if (armed && fail && hg_kv_metadata_state() == HG_KV_META_READY) {
        if (!strcmp(fail,"after")) __real_rocksdb_write(db,opt,batch,error);
        if (!*error) *error = strdup("injected uncertain RocksDB write outcome");
        return;
    }
    __real_rocksdb_write(db,opt,batch,error);
}

/* Interpose the real libraft -> libuv unlink boundary in the fault executable.
 * This kills during native segment reclamation, not a mocked compaction. */
#include <dlfcn.h>
#include <uv.h>
#include <ctype.h>
int uv_fs_unlink(uv_loop_t *loop,uv_fs_t *request,const char *path,uv_fs_cb callback)
{
    int (*real_unlink)(uv_loop_t *,uv_fs_t *,const char *,uv_fs_cb)=dlsym(RTLD_NEXT,"uv_fs_unlink");
    if(!real_unlink)_exit(99);
    const char *name=strrchr(path,'/');name=name?name+1:path;
    bool segment=*name!=0;unsigned separators=0;
    for(const char *p=name;*p;++p)if(*p=='-')++separators;else if(!isdigit((unsigned char)*p))segment=false;
    segment=segment && separators==1;
    char setting[80];const char *phase=file_setting("HG_TEST_CRASH_PHASE_FILE",setting,sizeof(setting));
    if(segment && phase && !strcmp(phase,"native_compaction_before_unlink"))kill(getpid(),SIGKILL);
    int rc=real_unlink(loop,request,path,callback);
    if(segment && phase && !strcmp(phase,"native_compaction_after_unlink"))kill(getpid(),SIGKILL);
    return rc;
}

/* Some filesystems use libraft's real libuv worker fallback instead of AIO.
 * Keep its work function/request intact and delay only completion delivery. */
struct delayed_work {uv_timer_t timer;uv_work_t *request;uv_after_work_cb callback;int status;unsigned delay;struct delayed_work *next;};
static struct delayed_work *delayed_work_head;
static void work_delay_closed(uv_handle_t *h){free(h->data);}
static void work_delay_fire(uv_timer_t *timer)
{struct delayed_work *d=timer->data;uv_timer_stop(timer);d->callback(d->request,d->status);uv_close((uv_handle_t *)timer,work_delay_closed);}
static void work_delay_done(uv_work_t *request,int status)
{
    struct delayed_work **at=&delayed_work_head;while(*at && (*at)->request!=request)at=&(*at)->next;
    if(!*at)_exit(99);
    struct delayed_work *d=*at;*at=d->next;d->status=status;
    if(status){d->callback(request,status);free(d);return;}
    if(uv_timer_init(request->loop,&d->timer))_exit(99);
    d->timer.data=d;if(uv_timer_start(&d->timer,work_delay_fire,d->delay,0))_exit(99);
}
int uv_queue_work(uv_loop_t *loop,uv_work_t *request,uv_work_cb work,uv_after_work_cb after)
{
    int (*real_queue)(uv_loop_t *,uv_work_t *,uv_work_cb,uv_after_work_cb)=dlsym(RTLD_NEXT,"uv_queue_work");if(!real_queue)_exit(99);
    char setting[16];if(!after || !file_setting("HG_TEST_RAFT_DELAY_FILE",setting,sizeof(setting)))return real_queue(loop,request,work,after);
    struct delayed_work *d=calloc(1,sizeof(*d));if(!d)_exit(99);d->request=request;d->callback=after;d->delay=150;
    char *end=NULL;unsigned long requested=strtoul(setting,&end,10);if(end && !*end && requested>=10 && requested<=2000)d->delay=(unsigned)requested;
    d->next=delayed_work_head;delayed_work_head=d;
    fprintf(stderr,"TEST real libuv worker completion delayed\n");
    int rc=real_queue(loop,request,work,work_delay_done);if(rc){delayed_work_head=d->next;free(d);}return rc;
}

int uv_fs_write(uv_loop_t *loop,uv_fs_t *request,uv_file fd,const uv_buf_t buffers[],unsigned count,int64_t offset,uv_fs_cb callback)
{
    int (*real_write)(uv_loop_t *,uv_fs_t *,uv_file,const uv_buf_t *,unsigned,int64_t,uv_fs_cb)=dlsym(RTLD_NEXT,"uv_fs_write");
    if(!real_write)_exit(99);
    char setting[80];const char *phase=file_setting("HG_TEST_CRASH_PHASE_FILE",setting,sizeof(setting));
    if(!callback && count==1 && buffers[0].len>=4 && !memcmp(buffers[0].base,"HGRS",4) &&
       phase && !strcmp(phase,"native_snapshot_partial_write")) {
        uv_buf_t half=buffers[0];half.len/=2;
        (void)real_write(loop,request,fd,&half,1,offset,NULL);
        kill(getpid(),SIGKILL);
    }
    return real_write(loop,request,fd,buffers,count,offset,callback);
}

/* Read-only failure injection; no test switch exists in the normal guard. */
rocksdb_pinnableslice_t *__real_rocksdb_get_pinned(rocksdb_t *,const rocksdb_readoptions_t *,const char *,size_t,char **);
rocksdb_pinnableslice_t *__wrap_rocksdb_get_pinned(rocksdb_t *db,const rocksdb_readoptions_t *ro,const char *key,size_t n,char **error)
{
    const char *fault=getenv("HG_TEST_FS_READ_FAILURE");
    if(fs_read_active && fault && !strcmp(fault,"io")){*error=strdup("injected RocksDB read I/O failure");return NULL;}
    return __real_rocksdb_get_pinned(db,ro,key,n,error);
}
const char *__real_rocksdb_pinnableslice_value(const rocksdb_pinnableslice_t *,size_t *);
const char *__wrap_rocksdb_pinnableslice_value(const rocksdb_pinnableslice_t *slice,size_t *length)
{
    const char *fault=getenv("HG_TEST_FS_READ_FAILURE");
    if(fs_read_active && fault && !strcmp(fault,"corrupt")){*length=3;return "bad";}
    return __real_rocksdb_pinnableslice_value(slice,length);
}
