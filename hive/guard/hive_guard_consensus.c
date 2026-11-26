/* libraft 0.22.1 legacy FSM adapter; no alternate consensus implementation. */
#include "hive_guard_consensus.h"
#include "hive_guard_raft_codec.h"
#include "hive_guard_kv.h"
#include <raft.h>
#include <raft/uv.h>
#include <pthread.h>
#include <limits.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "hive_guard_raft_transport.h"
_Static_assert(RAFT_VERSION_NUMBER == 2201, "adapter requires libraft 0.22.1");

struct job {
    struct raft_apply proposal;
    struct raft_barrier barrier;
    struct hg_meta_result result;
    uint8_t *command;size_t command_length;
    char key[HG_CLUSTER_SETTING_KEY_MAX],value[HG_CLUSTER_SETTING_VALUE_MAX];
    bool submitted,done,result_ready;int status;unsigned references;
};
static struct {
    struct raft raft;struct raft_io io;struct raft_fsm fsm;
    struct raft_uv_transport transport;uv_loop_t loop;uv_timer_t timer;
    pthread_t thread;pthread_mutex_t mutex;pthread_cond_t changed;
    struct hg_consensus_status status;
    uint64_t cluster,node,recovery_index,leader_ready_term,barrier_term;
    struct raft_barrier startup_barrier;
    struct hg_raft_member_config members[HG_CONFIG_MAX_MEMBERS];size_t member_count;
    char address[HG_CONFIG_ADDRESS_SIZE],data_dir[HG_CONFIG_PATH_SIZE];
    uint32_t request_timeout;
    bool running,stopping,startup_pending,ready;
    bool raft_initialized,uv_initialized,transport_initialized,timer_initialized;
    struct job *active;
    uint64_t failures,failed_index,failed_term;
    raft_io_recv_cb receive;
    int (*start)(struct raft_io *,unsigned,raft_io_tick_cb,raft_io_recv_cb);
    int (*append)(struct raft_io *, struct raft_io_append *, const struct raft_entry *, unsigned, raft_io_append_cb);
    int (*load)(struct raft_io *,raft_term *,raft_id *,struct raft_snapshot **,raft_index *,struct raft_entry **,size_t *);
} c={.mutex=PTHREAD_MUTEX_INITIALIZER,.changed=PTHREAD_COND_INITIALIZER};
static uint64_t entry_term(uint64_t index);
static void be64(uint8_t *p,uint64_t value)
{for(unsigned i=0;i<8;++i)p[i]=(uint8_t)(value>>(56-8*i));}
static uint64_t u64(const uint8_t *p)
{uint64_t n=0;for(unsigned i=0;i<8;++i)n=n<<8|p[i];return n;}
static int failure_record(bool write_record,uint64_t index)
{
    char path[512];snprintf(path,sizeof(path),"%s/hivefs-application-failure-v1",c.data_dir);
    uint8_t record[32];
    if(!write_record) {
        int fd=open(path,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);
        if(fd<0)return errno==ENOENT?0:-errno;
        struct stat st;int rc=fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size!=32 ? -EBADMSG:0;
        if(!rc && read(fd,record,32)!=32)rc=-EIO;
        close(fd);
        if(!rc && memcmp(record,"HGAF\0\1\0\0",8))rc=-EBADMSG;
        if(!rc) {
            c.failures=u64(record+8);c.failed_term=u64(record+16);c.failed_index=u64(record+24);
            if(!c.failures || !c.failed_term || !c.failed_index) return -EBADMSG;
            fprintf(stderr,"hive_guard: previous application fail-stops=%llu; verifying recovery of term=%llu index=%llu before readiness\n",
                (unsigned long long)c.failures,(unsigned long long)c.failed_term,(unsigned long long)c.failed_index);
        }
        return rc;
    }
    uint64_t term=entry_term(index);
    if(!term || !index)return -EINVAL;
    if(c.failures!=UINT64_MAX)++c.failures;
    memcpy(record,"HGAF\0\1\0\0",8);be64(record+8,c.failures);be64(record+16,term);be64(record+24,index);
    char temp[560];snprintf(temp,sizeof(temp),"%s.tmp-%ld",path,(long)getpid());
    int fd=open(temp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
    if(fd<0)return -errno;
    int rc=write(fd,record,32)==32 && !fsync(fd)?0:-EIO;close(fd);
    if(!rc && rename(temp,path))rc=-errno;
    if(rc)unlink(temp);
    fd=open(c.data_dir,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(fd<0)return -errno;
    if(fsync(fd))rc=-errno;
    close(fd);return rc;
}

static void event(const char *phase, uint64_t index)
{ hg_consensus_event(phase, index, c.raft.last_stored, c.raft.commit_index, c.raft.last_applied); }

static _Noreturn void fatal(const char *reason, int rc, uint64_t index)
{
    fprintf(stderr, "hive_guard: unrecoverable metadata application: %s (%d); "
            "stopping without success; restart must recover the committed Raft log\n", reason, rc);
    event("application_failed", index);
    if(index<=c.raft.commit_index && index<=c.raft.last_stored && failure_record(true,index)) fprintf(stderr,"hive_guard: could not persist local application failure diagnostic; exit 74 must remain visible to supervisor\n");
    /* 0.22.1's legacy I/O callbacks do not consistently propagate FSM errors.
     * Fail-stop before returning: libraft cannot advance last_applied or invoke
     * a success callback. The durable log is retained and re-applied on restart. */
    _exit(74);
}

static bool supported(const struct RaftCmd *cmd)
{
    return cmd->op_type == HG_OP_PUT_SETTING_TXN &&
        cmd->u.setting_txn.setting.cluster_id == c.cluster &&
        hg_guard_setting_key_is_valid(cmd->u.setting_txn.setting.key) &&
        hg_guard_setting_value_is_valid(cmd->u.setting_txn.setting.value);
}

static size_t setting_key(const char *name, uint8_t key[80])
{
    /* New namespace only: gs, schema u16=1, cluster u64, name u16+bytes. */
    size_t n = strlen(name);
    key[0] = 'g'; key[1] = 's'; key[2] = 0; key[3] = 1;
    for (unsigned i = 0; i < 8; ++i) key[4+i] = c.cluster >> (56-8*i);
    key[12] = 0; key[13] = n;
    memcpy(key+14, name, n);
    return n+14;
}

static int begin(const struct RaftCmd *cmd, struct hg_meta_position pos,
                 const void *bytes, size_t length, struct hg_meta_txn **tx)
{
    uint8_t scope[10] = {'g', 's'};
    for (unsigned i = 0; i < 8; ++i) scope[2+i] = c.cluster >> (56-8*i);
    const struct RaftSettingTxn *s = &cmd->u.setting_txn;
    struct hg_meta_identity identity = {scope, sizeof(scope), s->request, s->request_length};
    return hg_meta_txn_begin(pos, &identity, bytes, length, tx);
}

/* Public libraft trail records map actual entry indexes to their terms. This
 * adapter is version-pinned; no synthetic mutation counter or current-term guess. */
static uint64_t entry_term(uint64_t index)
{
    const struct raft_trail *t = &c.raft.trail;
    if (!t->size || index <= t->offset) return 0;
    for (unsigned i = t->front; i != t->back; i = (i+1) % t->size)
        if (t->records[i].index >= index) return t->records[i].term;
    return 0;
}

/* libraft UV requires 8-byte entry alignment. HGRC already carries the exact
 * payload length. Only zero transport padding is accepted; canonical request
 * fingerprints exclude it. The codec itself continues to reject trailing bytes. */
static int decode_entry(const struct raft_buffer *buf, struct RaftCmd *cmd, size_t *length)
{
    const uint8_t *p = buf->base;
    if (buf->len < HG_RAFT_COMMAND_HEADER_SIZE) return -EMSGSIZE;
    size_t payload = ((size_t)p[8]<<24) | ((size_t)p[9]<<16) | ((size_t)p[10]<<8) | p[11];
    if (payload > HG_RAFT_COMMAND_MAX_PAYLOAD) return -EMSGSIZE;
    *length = HG_RAFT_COMMAND_HEADER_SIZE+payload;
    if (((*length+7)&~(size_t)7) != buf->len) return -EMSGSIZE;
    for (size_t i = *length; i < buf->len; ++i) if (p[i]) return -EBADMSG;
    return hg_raft_command_decode(p,*length,cmd);
}

static int apply(struct raft_fsm *fsm, const struct raft_buffer *buf, void **out)
{
    (void)fsm;
    *out = NULL;
    /* Legacy libraft invokes FSM apply strictly at last_applied+1, including
     * gaps caused by configuration and barrier entries. */
    struct hg_meta_position pos = {entry_term(c.raft.last_applied+1), c.raft.last_applied+1};
    event("committed_before_apply", pos.index);
    if (!pos.term || pos.index > c.raft.commit_index || pos.index > c.raft.last_stored)
        fatal("invalid actual Raft position", -EUCLEAN, pos.index);
    struct RaftCmd cmd;
    size_t canonical_length;
    int rc = decode_entry(buf, &cmd, &canonical_length);
    if (rc || !supported(&cmd)) fatal("unsupported committed command", rc ? rc : -EOPNOTSUPP, pos.index);
    struct hg_meta_txn *tx = NULL;
    rc = begin(&cmd, pos, buf->base, canonical_length, &tx);
    if (rc < 0) fatal("transaction begin", rc, pos.index);
    if (rc == HG_META_NEW) {
        uint8_t key[80], value[HG_CLUSTER_SETTING_VALUE_MAX+8];
        const char *s = cmd.u.setting_txn.setting.value;
        size_t n = strlen(s), k = setting_key(cmd.u.setting_txn.setting.key, key);
        memcpy(value, "HGSV", 4); value[4] = 0; value[5] = 1;
        value[6] = n >> 8; value[7] = n;
        memcpy(value+8, s, n);
        rc = hg_meta_txn_put(tx, key, k, value, n+8);
        if (!rc) rc = hg_meta_txn_set_result(tx, HG_META_OK, s, n);
        if (rc) { hg_meta_txn_abort(&tx); fatal("transaction construction", rc, pos.index); }
    }
    event("before_rocksdb", pos.index);
    struct hg_meta_result result;
    rc = hg_meta_txn_commit(&tx, &result);
    if (rc) fatal("RocksDB persistence", rc, pos.index);
    event("rocksdb_applied", pos.index);
    pthread_mutex_lock(&c.mutex);struct job *job=c.active;pthread_mutex_unlock(&c.mutex);
    if(job && job->submitted && job->command && job->proposal.index==pos.index &&
       job->command_length==canonical_length && !memcmp(job->command,buf->base,canonical_length)) {
        job->result=result;job->result_ready=true;*out=&job->result;
    }
    return 0;
}

static int snapshot(struct raft_fsm *fsm, struct raft_buffer **bufs, unsigned *n)
{ (void)fsm; (void)bufs; (void)n; return RAFT_BUSY; }
static int restore(struct raft_fsm *fsm, struct raft_buffer *buf)
{ (void)fsm; (void)buf; return RAFT_INVALID; }

/* Load validation happens before raft_start can apply anything. No snapshots or
 * log-prefix deletion are enabled until checkpoint integration in Commit 7. */
static int load(struct raft_io *io, raft_term *term, raft_id *vote,
                struct raft_snapshot **snap, raft_index *start,
                struct raft_entry **entries, size_t *n)
{
    int rc = c.load(io, term, vote, snap, start, entries, n);
    if (rc) return rc;
    struct hg_meta_position durable;
    if (*snap || *start != 1 || hg_meta_store_applied(&durable) ||
        !*n ||
        (*n && (*entries)[0].type != RAFT_CHANGE)) {
        fprintf(stderr, "hive_guard: incompatible Raft history or metadata; recovery refused\n");
        /* Fail closed, before writes/start. OS releases library-owned load data. */
        _exit(75);
    }
    bool matched=durable.index==0,failed_matched=c.failed_index==0;
    for (size_t i = 0; i < *n; ++i) {
        const struct raft_entry *e = &(*entries)[i];
        uint64_t index = *start+i;
        if (e->type == RAFT_CHANGE) {
            struct raft_configuration conf;
            raft_configuration_init(&conf);
            rc = raft_configuration_decode(&e->buf,&conf);
            bool matches=!rc && conf.n==c.member_count;
            for(size_t k=0;matches && k<c.member_count;++k) {
                bool found=false;
                for(unsigned j=0;j<conf.n;++j) if(conf.servers[j].id==c.members[k].id &&
                    conf.servers[j].role==(c.members[k].voter?RAFT_VOTER:RAFT_STANDBY) &&
                    !strcmp(conf.servers[j].address,c.members[k].address)) found=true;
                if(!found) matches=false;
            }
            raft_configuration_close(&conf);
            if (!matches) {
                fprintf(stderr,"hive_guard: persisted membership differs from the explicit initial configuration; recovery refused\n");
                _exit(75);
            }
            continue;
        }
        if (e->type == RAFT_BARRIER) continue;
        if (e->type != RAFT_COMMAND) {
            fprintf(stderr,"hive_guard: unsupported entry type in Raft history; recovery refused\n");
            _exit(75);
        }
        struct RaftCmd cmd;
        size_t canonical_length;
        rc = decode_entry(&e->buf, &cmd, &canonical_length);
        if (rc || !supported(&cmd)) {
            fprintf(stderr, "hive_guard: unsupported command in existing Raft history\n"); _exit(75);
        }
        if (index <= durable.index) {
            struct hg_meta_txn *tx = NULL;
            rc = begin(&cmd, (struct hg_meta_position){e->term,index}, e->buf.base, canonical_length, &tx);
            hg_meta_txn_abort(&tx);
            if (rc != HG_META_REPLAY && rc != HG_META_CONFLICT) {
                fprintf(stderr, "hive_guard: durable metadata/Raft receipt mismatch\n"); _exit(75);
            }
        }
        if (index == durable.index && e->term == durable.term) matched = true;
        if(index==c.failed_index && e->term==c.failed_term) failed_matched=true;
    }
    if (!matched || !failed_matched) {
        fprintf(stderr, "hive_guard: durable metadata position absent from Raft history\n"); _exit(75);
    }
    c.recovery_index=durable.index>c.failed_index?durable.index:c.failed_index;
    return 0;
}

/* libraft 0.22.1's legacy bridge may advance a follower's commit index and
 * invoke its synchronous FSM while the same receive event's append is still
 * in flight. Never let authoritative RocksDB state outrun the durable local
 * Raft prefix. Delay the advertised commit hint to the backend-confirmed prefix;
 * the next real leader heartbeat delivers the remaining committed position.
 * Terms, votes, entries and acknowledgments are unmodified. No index is invented,
 * and only libraft decides commitment. The FSM keeps its independent guard. */
static void receive(struct raft_io *io,struct raft_message *message)
{
    if(message->type==RAFT_APPEND_ENTRIES &&
       message->append_entries.leader_commit>c.raft.last_stored)
        message->append_entries.leader_commit=c.raft.last_stored;
    c.receive(io,message);
}
static int io_start(struct raft_io *io,unsigned milliseconds,raft_io_tick_cb tick_cb,raft_io_recv_cb recv_cb)
{
    c.receive=recv_cb;return c.start(io,milliseconds,tick_cb,receive);
}

struct append_request {
    struct raft_io_append wrapped;
    struct raft_io_append *original;
    raft_io_append_cb callback;
    uint64_t index;
};
static void persisted(struct raft_io_append *req, int status)
{
    struct append_request *a = (struct append_request *)req;
    if (!status) event("log_persisted_before_commit", a->index);
    a->callback(a->original, status);
    free(a);
}
static int append(struct raft_io *io, struct raft_io_append *req,
                  const struct raft_entry *entries, unsigned n, raft_io_append_cb cb)
{
    struct append_request *a = calloc(1, sizeof(*a));
    if (!a) return RAFT_NOMEM;
    a->original = req; a->callback = cb; a->index = raft_last_index(&c.raft);
    event("log_before_persist", a->index);
    int rc = c.append(io, &a->wrapped, entries, n, persisted);
    if (rc) free(a);
    return rc;
}

static bool recovered(void)
{
    return c.raft.commit_index>=1 && c.raft.last_applied>=c.recovery_index &&
        c.raft.commit_index>=c.recovery_index;
}
static void publish(void)
{
    bool leader=raft_state(&c.raft)==RAFT_LEADER;
    c.ready=false;
    struct hg_consensus_status s={.ready=c.ready,.leader=leader,
        .stored=c.raft.last_stored,.committed=c.raft.commit_index,.applied=c.raft.last_applied,
        .term=c.raft.current_term,.application_failures=c.failures};
    const char *address=NULL;raft_id id=0;raft_leader(&c.raft,&id,&address);s.leader_id=id;
    c.ready=recovered() && (leader ? c.leader_ready_term==c.raft.current_term :
        raft_state(&c.raft)==RAFT_FOLLOWER && id!=0);
    s.ready=c.ready;
    if(address)snprintf(s.leader_address,sizeof(s.leader_address),"%s",address);
    for(size_t i=0;i<c.member_count;++i)s.voters+=c.members[i].voter;
    s.quorum=s.voters/2+1;
    if(hg_meta_store_applied(&s.metadata))fatal("reading durable applied position",-EIO,s.applied);
    pthread_mutex_lock(&c.mutex);c.status=s;
    pthread_cond_broadcast(&c.changed);pthread_mutex_unlock(&c.mutex);
}
/* Caller and loop retain independent references. A timed-out request remains
 * owned by libraft until its real callback, including across leadership loss. */
static void release(struct job *job)
{
    if(--job->references==0){free(job->command);free(job);}
}
static void finish(struct job *job,int status)
{
    publish();pthread_mutex_lock(&c.mutex);
    job->status=status;job->done=true;
    if(c.active==job)c.active=NULL;
    pthread_cond_broadcast(&c.changed);release(job);pthread_mutex_unlock(&c.mutex);
}
static int raft_status(int status)
{
    return !status?0:status==RAFT_LEADERSHIPLOST || status==RAFT_NOTLEADER ? -EAGAIN :
        status==RAFT_CANCELED ? -ESHUTDOWN : -EIO;
}
static void applied(struct raft_apply *req,int status,void *result)
{
    struct job *job=req->data;
    if(!status) {
        struct hg_meta_position durable;
        if(hg_meta_store_applied(&durable) || durable.index<req->index)
            fatal("success without durable applied position",-EUCLEAN,req->index);
        if(!job->result_ready || result!=&job->result || c.raft.last_applied<req->index)
            fatal("success without durable state-machine application",-EUCLEAN,req->index);
        event("before_response",req->index);
    }
    finish(job,raft_status(status));
}
int hg_consensus_read_local_setting(const char *name,char value[HG_CLUSTER_SETTING_VALUE_MAX])
{
    if(!value || !hg_guard_setting_key_is_valid(name))return -EINVAL;
    uint8_t key[80],*bytes=NULL;size_t length=0;
    size_t k=setting_key(name,key);
    int rc=hg_meta_store_read(key,k,&bytes,&length);
    if(!rc && (length<8 || memcmp(bytes,"HGSV\0\1",6) ||
        length-8!=((size_t)bytes[6]<<8|bytes[7]) || length-8>=HG_CLUSTER_SETTING_VALUE_MAX))rc=-EBADMSG;
    if(!rc){memcpy(value,bytes+8,length-8);value[length-8]=0;}
    free(bytes);return rc;
}
static void read_barrier_done(struct raft_barrier *req,int status)
{
    struct job *job=req->data;
    int rc=raft_status(status);
    if(!rc)rc=hg_consensus_read_local_setting(job->key,job->value);
    finish(job,rc);
}
static void startup_barrier_done(struct raft_barrier *req,int status)
{
    c.startup_pending=false;
    if(!status) {
        struct hg_meta_position p;
        if(hg_meta_store_applied(&p) || p.index<c.recovery_index || !recovered() || c.raft.last_applied<req->index)
            fatal("startup recovery barrier",-EUCLEAN,c.recovery_index);
        if(raft_state(&c.raft)==RAFT_LEADER && c.barrier_term==c.raft.current_term) {
            c.leader_ready_term=c.barrier_term;event("ready",c.raft.last_applied);
        }
    }
    /* Leadership loss is normal distributed operation, not a storage failure. */
    publish();
}
static void closed(struct raft *r){(void)r;}
static void tick(uv_timer_t *timer)
{
    (void)timer;
    pthread_mutex_lock(&c.mutex);bool stopping=c.stopping;
    struct job *job=c.active;
    bool waiting=job && !job->submitted;
    if(waiting)job->submitted=true;
    pthread_mutex_unlock(&c.mutex);
    if(stopping) {
        if(waiting)finish(job,-ESHUTDOWN);
        uv_timer_stop(&c.timer);uv_close((uv_handle_t *)&c.timer,NULL);
        raft_close(&c.raft,closed);return;
    }
    publish();
    if(raft_state(&c.raft)==RAFT_LEADER && c.leader_ready_term!=c.raft.current_term && !c.startup_pending) {
        c.startup_pending=true;c.barrier_term=c.raft.current_term;
        int rc=raft_barrier(&c.raft,&c.startup_barrier,startup_barrier_done);
        if(rc){c.startup_pending=false;fatal("startup barrier submission",rc,0);}
    }
    if(!waiting)return;
    if(!c.ready || raft_state(&c.raft)!=RAFT_LEADER){finish(job,-EAGAIN);return;}
    if(job->command) {
        size_t aligned=(job->command_length+7)&~(size_t)7;
        struct raft_buffer buf={.base=raft_malloc(aligned),.len=aligned};
        if(!buf.base){finish(job,-ENOMEM);return;}
        memset(buf.base,0,buf.len);memcpy(buf.base,job->command,job->command_length);
        job->proposal.data=job;
        event("before_proposal",raft_last_index(&c.raft)+1);
        int rc=raft_apply(&c.raft,&job->proposal,&buf,1,applied);
        if(rc)fatal("Raft proposal failure; buffer ownership uncertain",rc,job->proposal.index);
    } else {
        job->barrier.data=job;
        int rc=raft_barrier(&c.raft,&job->barrier,read_barrier_done);
        if(rc)finish(job,raft_status(rc));
    }
}
static void *run(void *unused)
{
    (void)unused;uv_run(&c.loop,UV_RUN_DEFAULT);
    pthread_mutex_lock(&c.mutex);c.running=false;c.ready=false;c.status.ready=false;
    pthread_cond_broadcast(&c.changed);pthread_mutex_unlock(&c.mutex);return NULL;
}
static int member_order(const void *a,const void *b)
{
    uint64_t x=((const struct hg_raft_member_config *)a)->id,y=((const struct hg_raft_member_config *)b)->id;
    return (x>y)-(x<y);
}
int hg_consensus_start(const struct hg_runtime_config *cfg,const struct hg_cluster_bootstrap *bootstrap)
{
    if(!cfg || cfg->mode==HG_MODE_PRODUCTION || c.raft_initialized ||
        (cfg->mode==HG_MODE_CLUSTER_TEST && !bootstrap))return -EOPNOTSUPP;
    const struct hg_raft_member_config *self=hg_raft_self(cfg);
    if(!self)return -EINVAL;
    c.cluster=cfg->cluster_id;c.node=cfg->node_id;c.request_timeout=cfg->raft_request_timeout_ms;
    strcpy(c.address,self->address);strcpy(c.data_dir,cfg->data_dir);
    c.member_count=cfg->raft_count;memcpy(c.members,cfg->raft,cfg->raft_count*sizeof(*c.members));
    qsort(c.members,c.member_count,sizeof(*c.members),member_order);
    int rc=failure_record(false,0);
    if(rc)return rc;
    rc=cfg->initialize?hg_kv_init(cfg->kv_dir):hg_kv_open_existing(cfg->kv_dir);
    if(!rc)rc=cfg->initialize?hg_meta_store_initialize():hg_meta_store_open();
    if(rc)return rc;
    if(cfg->initialize && bootstrap && (rc=hg_cluster_install_genesis(cfg,bootstrap)))return rc;
    if((rc=uv_loop_init(&c.loop)))return rc;
    c.transport.version=1;
    if((rc=raft_uv_tcp_init(&c.transport,&c.loop)))goto fail;
    c.transport_initialized=true;
    if(cfg->raft_bind_address[0] && (rc=raft_uv_tcp_set_bind_address(&c.transport,cfg->raft_bind_address)))goto fail;
    if(bootstrap)hg_raft_transport_install(&c.transport,&c.loop,cfg,bootstrap->digest);
    if((rc=raft_uv_init(&c.io,&c.loop,cfg->raft_dir,&c.transport)))goto fail;
    c.uv_initialized=true;raft_uv_set_auto_recovery(&c.io,false);
    c.load=c.io.load;c.io.load=load;c.append=c.io.append;c.io.append=append;
    c.start=c.io.start;c.io.start=io_start;
    c.fsm=(struct raft_fsm){.version=1,.apply=apply,.snapshot=snapshot,.restore=restore};
    if((rc=raft_init(&c.raft,&c.io,&c.fsm,cfg->node_id,c.address)))goto fail;
    c.raft_initialized=true;raft_set_snapshot_threshold(&c.raft,UINT_MAX);
    raft_set_pre_vote(&c.raft,true);
    if(cfg->initialize && !bootstrap) {
        struct raft_configuration conf;raft_configuration_init(&conf);
        for(size_t i=0;!rc && i<c.member_count;++i)
            rc=raft_configuration_add(&conf,c.members[i].id,c.members[i].address,c.members[i].voter?RAFT_VOTER:RAFT_STANDBY);
        if(!rc)rc=raft_bootstrap(&c.raft,&conf);
        raft_configuration_close(&conf);if(rc)goto fail;
        event("initialized",1);
    }
    if((rc=raft_start(&c.raft)))goto fail;
    if((rc=uv_timer_init(&c.loop,&c.timer)))goto fail;
    c.timer_initialized=true;uv_timer_start(&c.timer,tick,10,10);c.running=true;
    if((rc=pthread_create(&c.thread,NULL,run,NULL))){c.running=false;goto fail;}
    /* Cluster members start independently and expose diagnostic sockets while
     * waiting for the initial quorum or recovery. Followers never need to lead. */
    if(bootstrap)return 0;
    struct timespec until;clock_gettime(CLOCK_REALTIME,&until);until.tv_sec+=20;
    pthread_mutex_lock(&c.mutex);
    while(c.running && !c.status.ready)
        if(pthread_cond_timedwait(&c.changed,&c.mutex,&until)==ETIMEDOUT)break;
    bool ready=c.status.ready;pthread_mutex_unlock(&c.mutex);
    if(!ready){hg_consensus_stop();return -ETIMEDOUT;}
    return 0;
fail:
    fprintf(stderr,"hive_guard: libraft startup failed: %s (%d), %s\n",raft_strerror(rc),rc,c.io.errmsg);
    if(c.timer_initialized)uv_close((uv_handle_t *)&c.timer,NULL);
    if(c.raft_initialized){raft_close(&c.raft,closed);uv_run(&c.loop,UV_RUN_DEFAULT);}
    if(c.uv_initialized)raft_uv_close(&c.io);
    if(c.transport_initialized)raft_uv_tcp_close(&c.transport);
    uv_loop_close(&c.loop);return -EIO;
}
void hg_consensus_stop(void)
{
    pthread_mutex_lock(&c.mutex);bool running=c.running;c.stopping=true;pthread_mutex_unlock(&c.mutex);
    if(!running)return;
    pthread_join(c.thread,NULL);raft_uv_close(&c.io);raft_uv_tcp_close(&c.transport);
    if(uv_loop_close(&c.loop))fprintf(stderr,"hive_guard: libuv handles remained at shutdown\n");
}
void hg_consensus_status(struct hg_consensus_status *out)
{pthread_mutex_lock(&c.mutex);*out=c.status;pthread_mutex_unlock(&c.mutex);}
static int execute(struct job *job)
{
    job->references=1;
    pthread_mutex_lock(&c.mutex);int rc;
    if(!c.running || c.stopping)rc=-ESHUTDOWN;
    else if(!c.status.leader || !c.status.ready)rc=-EAGAIN;
    else if(c.active)rc=-EBUSY;
    else {
        struct timespec until;clock_gettime(CLOCK_REALTIME,&until);
        until.tv_sec+=c.request_timeout/1000;until.tv_nsec+=(c.request_timeout%1000)*1000000L;
        if(until.tv_nsec>=1000000000L){++until.tv_sec;until.tv_nsec-=1000000000L;}
        ++job->references;c.active=job;
        while(!job->done && c.running) {
            if(pthread_cond_timedwait(&c.changed,&c.mutex,&until)==ETIMEDOUT && !job->done)break;
        }
        rc=job->done?job->status:c.running?-ETIMEDOUT:-ESHUTDOWN;
    }
    pthread_mutex_unlock(&c.mutex);return rc;
}
int hg_consensus_submit(const struct RaftCmd *cmd,struct hg_meta_result *result,uint64_t *index)
{
    if(!cmd || !result || !supported(cmd))return -EOPNOTSUPP;
    struct job *job=calloc(1,sizeof(*job));if(!job)return -ENOMEM;
    int rc=hg_raft_command_encode(cmd,&job->command,&job->command_length);
    if(rc){free(job);return rc;}
    rc=execute(job);
    pthread_mutex_lock(&c.mutex);
    if(!rc){*result=job->result;if(index)*index=job->proposal.index;}
    release(job);pthread_mutex_unlock(&c.mutex);return rc;
}
int hg_consensus_read_setting(const char *key,char value[HG_CLUSTER_SETTING_VALUE_MAX])
{
    if(!value || !hg_guard_setting_key_is_valid(key))return -EINVAL;
    struct job *job=calloc(1,sizeof(*job));if(!job)return -ENOMEM;
    strcpy(job->key,key);int rc=execute(job);
    pthread_mutex_lock(&c.mutex);if(!rc)strcpy(value,job->value);release(job);
    pthread_mutex_unlock(&c.mutex);return rc;
}
