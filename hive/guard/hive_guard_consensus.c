/* libraft 0.22.1 legacy FSM adapter; no alternate consensus implementation. */
#include "hive_guard_consensus.h"
#include "hive_guard_raft_codec.h"
#include "hive_guard_kv.h"
#include <raft.h>
#include <raft/uv.h>
#include <pthread.h>
#include <limits.h>
#include <unistd.h>
_Static_assert(RAFT_VERSION_NUMBER == 2201, "adapter requires libraft 0.22.1");

static struct {
    struct raft raft;
    struct raft_io io;
    struct raft_fsm fsm;
    struct raft_uv_transport transport;
    uv_loop_t loop;
    uv_timer_t timer;
    pthread_t thread;
    pthread_mutex_t mutex;
    pthread_cond_t changed;
    struct hg_consensus_status status;
    uint64_t cluster, recovered_tail, node;
    char address[HG_CONFIG_ADDRESS_SIZE];
    bool running, stopping, barrier_pending, submitted, done, ready;
    bool raft_initialized, uv_initialized, transport_initialized, timer_initialized;
    int job_status;
    uint8_t *command;
    size_t command_length;
    char read_key[HG_CLUSTER_SETTING_KEY_MAX], read_value[HG_CLUSTER_SETTING_VALUE_MAX];
    struct hg_meta_result result;
    struct raft_apply proposal;
    struct raft_barrier barrier;
    bool result_ready;
    int (*append)(struct raft_io *, struct raft_io_append *, const struct raft_entry *, unsigned, raft_io_append_cb);
    int (*load)(struct raft_io *, raft_term *, raft_id *, struct raft_snapshot **,
                raft_index *, struct raft_entry **, size_t *);
} c = {.mutex = PTHREAD_MUTEX_INITIALIZER, .changed = PTHREAD_COND_INITIALIZER};

static void event(const char *phase, uint64_t index)
{ hg_consensus_event(phase, index, c.raft.last_stored, c.raft.commit_index, c.raft.last_applied); }

static _Noreturn void fatal(const char *reason, int rc, uint64_t index)
{
    fprintf(stderr, "hive_guard: unrecoverable metadata application: %s (%d); "
            "stopping without success; restart must recover the committed Raft log\n", reason, rc);
    event("application_failed", index);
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
    if (c.submitted && c.command && c.proposal.index == pos.index) {
        c.result = result; c.result_ready = true; *out = &c.result;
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
    if (*snap || *start != 1 || !*n || (*entries)[0].type != RAFT_CHANGE ||
        hg_meta_store_applied(&durable)) {
        fprintf(stderr, "hive_guard: incompatible Raft history or metadata; recovery refused\n");
        /* Fail closed, before writes/start. OS releases library-owned load data. */
        _exit(75);
    }
    uint64_t last_command = 0;
    bool matched = durable.index == 0;
    for (size_t i = 0; i < *n; ++i) {
        const struct raft_entry *e = &(*entries)[i];
        uint64_t index = *start+i;
        if (e->type == RAFT_CHANGE) {
            struct raft_configuration conf;
            raft_configuration_init(&conf);
            rc = raft_configuration_decode(&e->buf,&conf);
            bool matches = !rc && conf.n == 1 && conf.servers[0].id == c.node &&
                conf.servers[0].role == RAFT_VOTER && !strcmp(conf.servers[0].address,c.address);
            raft_configuration_close(&conf);
            if (!matches) {
                fprintf(stderr,"hive_guard: persisted membership is not the configured single voter; recovery refused\n");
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
        last_command = index;
    }
    if (!matched) {
        fprintf(stderr, "hive_guard: durable metadata position absent from Raft history\n"); _exit(75);
    }
    c.recovered_tail = last_command;
    return 0;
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

static void publish(void)
{
    struct hg_consensus_status s = {.ready = c.ready,
        .leader = raft_state(&c.raft) == RAFT_LEADER,
        .stored = c.raft.last_stored, .committed = c.raft.commit_index,
        .applied = c.raft.last_applied};
    if (hg_meta_store_applied(&s.metadata)) fatal("reading durable applied position", -EIO, s.applied);
    pthread_mutex_lock(&c.mutex); c.status = s;
    pthread_cond_broadcast(&c.changed); pthread_mutex_unlock(&c.mutex);
}

static void finish(int status)
{
    publish();
    pthread_mutex_lock(&c.mutex);
    c.job_status = status; c.done = true;
    pthread_cond_broadcast(&c.changed); pthread_mutex_unlock(&c.mutex);
}

static void applied(struct raft_apply *req, int status, void *result)
{
    if (!status) {
        struct hg_meta_position durable;
        if (hg_meta_store_applied(&durable) || durable.index < req->index)
            fatal("success without durable applied position", -EUCLEAN, req->index);
        if (!c.result_ready || result != &c.result || c.raft.last_applied < req->index)
            fatal("success without durable state-machine application", -EUCLEAN, req->index);
        event("before_response", req->index);
    }
    finish(status ? -EIO : 0);
}

static void barrier_done(struct raft_barrier *req, int status)
{
    (void)req; c.barrier_pending = false;
    if (!c.ready) {
        struct hg_meta_position p;
        if (status || hg_meta_store_applied(&p) || p.index != c.recovered_tail)
            fatal("startup recovery barrier", -EUCLEAN, c.recovered_tail);
        c.ready = true; event("ready", c.raft.last_applied); publish();
        return;
    }
    if (status) { finish(-EIO); return; }
    uint8_t key[80], *value = NULL; size_t length = 0;
    size_t k = setting_key(c.read_key, key);
    int rc = hg_meta_store_read(key, k, &value, &length);
    if (!rc && (length < 8 || memcmp(value, "HGSV\0\1", 6) ||
                length-8 != ((size_t)value[6]<<8 | value[7]) || length-8 >= sizeof(c.read_value))) rc = -EBADMSG;
    if (!rc) { memcpy(c.read_value, value+8, length-8); c.read_value[length-8] = 0; }
    free(value); finish(rc);
}

static void closed(struct raft *r) { (void)r; }
static void tick(uv_timer_t *timer)
{
    (void)timer;
    pthread_mutex_lock(&c.mutex);
    bool stopping = c.stopping;
    bool waiting = !c.done && !c.submitted && (c.command || c.read_key[0]);
    if (waiting && c.ready) c.submitted = true;
    pthread_mutex_unlock(&c.mutex);
    if (stopping) {
        uv_timer_stop(&c.timer); uv_close((uv_handle_t *)&c.timer, NULL);
        raft_close(&c.raft, closed); return;
    }
    publish();
    if (!c.ready && !c.barrier_pending && raft_state(&c.raft) == RAFT_LEADER) {
        c.barrier_pending = true;
        int rc = raft_barrier(&c.raft, &c.barrier, barrier_done);
        if (rc) { c.barrier_pending = false; fatal("startup barrier submission", rc, 0); }
    } else if (waiting && c.ready) {
        if (raft_state(&c.raft) != RAFT_LEADER) { finish(-EAGAIN); return; }
        if (c.command) {
            size_t aligned = (c.command_length+7)&~(size_t)7;
            struct raft_buffer buf = {.base = raft_malloc(aligned), .len = aligned};
            if (!buf.base) { finish(-ENOMEM); return; }
            memset(buf.base,0,buf.len); memcpy(buf.base,c.command,c.command_length); c.result_ready = false;
            event("before_proposal", raft_last_index(&c.raft)+1);
            int rc = raft_apply(&c.raft, &c.proposal, &buf, 1, applied);
            if (rc) fatal("Raft proposal failure; buffer ownership uncertain", rc, c.proposal.index);
        } else {
            c.barrier_pending = true;
            int rc = raft_barrier(&c.raft, &c.barrier, barrier_done);
            if (rc) { c.barrier_pending = false; finish(-EIO); }
        }
    }
}
static void *run(void *unused)
{
    (void)unused; uv_run(&c.loop, UV_RUN_DEFAULT);
    pthread_mutex_lock(&c.mutex); c.running = false; c.ready = false; c.status.ready = false;
    c.done = true; c.job_status = -ESHUTDOWN;
    pthread_cond_broadcast(&c.changed); pthread_mutex_unlock(&c.mutex);
    return NULL;
}

int hg_consensus_start(const struct hg_runtime_config *cfg)
{
    /* Version-specific callback semantics and public trail structure are audited
     * against exactly the required installed library. No fallback is permitted. */
    if (cfg->mode != HG_MODE_DEVELOPMENT ||
        cfg->raft_count != 1 || c.raft_initialized) return -EOPNOTSUPP;
    c.cluster = cfg->cluster_id; c.node = cfg->node_id;
    strcpy(c.address,cfg->raft[0].address);
    int rc = cfg->initialize ? hg_kv_init(cfg->kv_dir) : hg_kv_open_existing(cfg->kv_dir);
    if (!rc) rc = cfg->initialize ? hg_meta_store_initialize() : hg_meta_store_open();
    if (rc) return rc;
    if ((rc = uv_loop_init(&c.loop))) return rc;
    c.transport.version = 1;
    if ((rc = raft_uv_tcp_init(&c.transport, &c.loop))) goto fail;
    c.transport_initialized = true;
    if ((rc = raft_uv_init(&c.io, &c.loop, cfg->raft_dir, &c.transport))) goto fail;
    c.uv_initialized = true;
    raft_uv_set_auto_recovery(&c.io, false);
    c.load = c.io.load; c.io.load = load;
    c.append = c.io.append; c.io.append = append;
    c.fsm = (struct raft_fsm){.version = 1, .apply = apply, .snapshot = snapshot, .restore = restore};
    if ((rc = raft_init(&c.raft, &c.io, &c.fsm, cfg->node_id, cfg->raft[0].address))) goto fail;
    c.raft_initialized = true;
    raft_set_snapshot_threshold(&c.raft, UINT_MAX);
    if (cfg->initialize) {
        struct raft_configuration conf;
        raft_configuration_init(&conf);
        rc = raft_configuration_add(&conf, cfg->node_id, cfg->raft[0].address, RAFT_VOTER);
        if (!rc) rc = raft_bootstrap(&c.raft, &conf);
        raft_configuration_close(&conf);
        if (rc) goto fail;
        event("initialized", 1);
    }
    if ((rc = raft_start(&c.raft))) goto fail;
    if ((rc = uv_timer_init(&c.loop, &c.timer))) goto fail;
    c.timer_initialized = true;
    uv_timer_start(&c.timer, tick, 10, 10);
    c.running = true; c.done = true;
    if ((rc = pthread_create(&c.thread, NULL, run, NULL))) { c.running = false; goto fail; }
    struct timespec until; clock_gettime(CLOCK_REALTIME, &until); until.tv_sec += 20;
    pthread_mutex_lock(&c.mutex);
    while (c.running && !c.status.ready) {
        if (pthread_cond_timedwait(&c.changed, &c.mutex, &until) == ETIMEDOUT) break;
    }
    bool ready = c.status.ready; pthread_mutex_unlock(&c.mutex);
    if (!ready) { hg_consensus_stop(); return -ETIMEDOUT; }
    return 0;
fail:
    fprintf(stderr, "hive_guard: libraft startup failed: %s (%d), %s\n", raft_strerror(rc), rc, c.io.errmsg);
    if (c.timer_initialized) uv_close((uv_handle_t *)&c.timer, NULL);
    if (c.raft_initialized) { raft_close(&c.raft, closed); uv_run(&c.loop, UV_RUN_DEFAULT); }
    if (c.uv_initialized) raft_uv_close(&c.io);
    if (c.transport_initialized) raft_uv_tcp_close(&c.transport);
    uv_loop_close(&c.loop);
    return -EIO;
}

void hg_consensus_stop(void)
{
    pthread_mutex_lock(&c.mutex); bool running = c.running; c.stopping = true;
    pthread_mutex_unlock(&c.mutex);
    if (!running) return;
    pthread_join(c.thread, NULL);
    raft_uv_close(&c.io); raft_uv_tcp_close(&c.transport);
    if (uv_loop_close(&c.loop)) fprintf(stderr, "hive_guard: libuv handles remained at shutdown\n");
}
void hg_consensus_status(struct hg_consensus_status *out)
{ pthread_mutex_lock(&c.mutex); *out = c.status; pthread_mutex_unlock(&c.mutex); }

/* One bounded in-flight submission. The caller retains its buffers until its
 * actual callback or shutdown; a timeout must never release a live Raft request. */
static int wait_job(void)
{
    while (!c.done && c.running) pthread_cond_wait(&c.changed, &c.mutex);
    return c.job_status;
}
int hg_consensus_submit(const struct RaftCmd *cmd, struct hg_meta_result *result, uint64_t *index)
{
    if (!cmd || !result || !supported(cmd)) return -EOPNOTSUPP;
    uint8_t *bytes; size_t length;
    int rc = hg_raft_command_encode(cmd, &bytes, &length);
    if (rc) return rc;
    pthread_mutex_lock(&c.mutex);
    if (!c.status.ready || !c.running || c.stopping) rc = -ESHUTDOWN;
    else if (!c.done || c.command || c.read_key[0]) rc = -EBUSY;
    else {
        c.command = bytes; c.command_length = length; c.submitted = c.done = false;
        rc = wait_job();
        if (!rc) { *result = c.result; if (index) *index = c.proposal.index; }
        c.command = NULL;
    }
    pthread_mutex_unlock(&c.mutex); free(bytes); return rc;
}
int hg_consensus_read_setting(const char *key, char value[HG_CLUSTER_SETTING_VALUE_MAX])
{
    if (!value || !hg_guard_setting_key_is_valid(key)) return -EINVAL;
    pthread_mutex_lock(&c.mutex);
    int rc;
    if (!c.status.ready || !c.running || c.stopping) rc = -ESHUTDOWN;
    else if (!c.done || c.command || c.read_key[0]) rc = -EBUSY;
    else {
        strcpy(c.read_key, key); c.submitted = c.done = false;
        rc = wait_job(); if (!rc) strcpy(value, c.read_value);
        c.read_key[0] = 0;
    }
    pthread_mutex_unlock(&c.mutex); return rc;
}
