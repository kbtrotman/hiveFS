#define _GNU_SOURCE
#include "../common/hive_common_sql_policy.h"
/* Explicit isolated development/cluster-test guard startup. Legacy mutation servers are
 * deliberately not started. Unsupported namespace operations remain fenced. */
#include "hive_guard_consensus.h"
#include "hive_guard_metadata.h"
#include "hive_guard_kv.h"
#include "hive_guard_sn_tcp.h"
#include "../common/hive_common_config.h"
#include <sys/file.h>
#include <sys/random.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <dirent.h>
#include <poll.h>
#include <signal.h>
#include <fcntl.h>
#include <inttypes.h>
#include <unistd.h>

static volatile sig_atomic_t stopping;
static void stop_signal(int sig) { (void)sig; stopping = 1; }

/* Reject symlink components before creating/opening state. The configured data
 * directories must be owned by the guard uid and not writable by other users. */
static int sync_dir(const char *path);
static int directory(const char *path, bool create)
{
    char copy[HG_CONFIG_PATH_SIZE];
    if (strlen(path) >= sizeof(copy)) return -ENAMETOOLONG;
    strcpy(copy, path);
    for (char *p = copy+1;; ++p) {
        if (*p && *p != '/') continue;
        char saved = *p; *p = 0;
        struct stat st;
        if (lstat(copy, &st)) {
            if (!create || errno != ENOENT || mkdir(copy, 0700)) return -errno;
            if (lstat(copy, &st)) return -errno;
            char parent[HG_CONFIG_PATH_SIZE]; strcpy(parent,copy);
            char *slash = strrchr(parent,'/');
            if (slash == parent) slash[1] = 0; else *slash = 0;
            int rc = sync_dir(parent);
            if (rc) return rc;
        }
        if (!S_ISDIR(st.st_mode)) return -ENOTDIR;
        *p = saved; if (!saved) break;
    }
    struct stat st;
    if (stat(path, &st)) return -errno;
    if (st.st_uid != getuid() || (st.st_mode & 0022)) return -EACCES;
    return 0;
}
static int empty(const char *path)
{
    DIR *d = opendir(path);
    if (!d) return errno == ENOENT ? 1 : -errno;
    int result = 1; struct dirent *e;
    while ((e = readdir(d))) if (strcmp(e->d_name,".") && strcmp(e->d_name,"..")) { result = 0; break; }
    closedir(d); return result;
}
static int sync_dir(const char *path)
{
    int fd = open(path, O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if (fd < 0) return -errno;
    int rc = fsync(fd) ? -errno : 0; close(fd); return rc;
}
/* Explicit versioned binding, identical copies in each store and completion
 * marker. No native layout is persisted. Random bytes bind this exact store
 * pair; they are neither inode identities nor CAS hashes. */
static int binding(const struct hg_runtime_config *cfg, const char *dir,
                   const char *name, uint8_t token[32], bool create, bool first, const uint8_t *group)
{
    uint8_t record[4096] = {'H','G','D','V',0,1}; size_t n = 6;
    if(group){record[3]='C';record[5]=2;}
    const struct hg_storage_member_config *self=hg_storage_self(cfg);
    const struct hg_raft_member_config *raft=hg_raft_self(cfg);
    uint64_t fields[] = {cfg->cluster_id, cfg->node_id};
    for (unsigned k = 0; k < 2; ++k)
        for (unsigned i = 0; i < 8; ++i) record[n++] = fields[k] >> (56-8*i);
    const char *strings[] = {cfg->data_dir, cfg->kv_dir, cfg->raft_dir, raft->address,
                            self->address, cfg->guard_socket};
    for (unsigned k = 0; k < sizeof(strings)/sizeof(*strings); ++k) {
        size_t len = strlen(strings[k]); record[n++] = len>>8; record[n++] = len;
        memcpy(record+n, strings[k], len); n += len;
    }
    uint16_t ports[] = {self->guard_port, self->stripe_port};
    for (unsigned k = 0; k < 2; ++k) { record[n++] = ports[k]>>8; record[n++] = ports[k]; }
    if(group) {
        const char *paths[]={cfg->wbl_dir,cfg->mcl_dir,cfg->snapshot_dir,cfg->log_dir,cfg->raft_bind_address};
        for(unsigned i=0;i<sizeof(paths)/sizeof(*paths);++i) {
            size_t len=strlen(paths[i]);record[n++]=len>>8;record[n++]=len;
            memcpy(record+n,paths[i],len);n+=len;
        }
        memcpy(record+n,group,32);n+=32;
    }
    char path[512]; snprintf(path, sizeof(path), "%s/%s", dir, name);
    int fd = open(path, (create ? O_WRONLY|O_CREAT|O_EXCL : O_RDONLY)|O_NOFOLLOW|O_CLOEXEC, 0600);
    if (fd < 0) return -errno;
    int rc = 0;
    if (create) {
        memcpy(record+n, token, 32); n += 32;
        if (write(fd, record, n) != (ssize_t)n || fsync(fd)) rc = -EIO;
    } else {
        uint8_t found[4096]; ssize_t len = read(fd, found, sizeof(found));
        if (len != (ssize_t)(n+32) || memcmp(found, record, n)) rc = -EUCLEAN;
        else if (first) memcpy(token, found+n, 32);
        else if (memcmp(token, found+n, 32)) rc = -EUCLEAN;
    }
    close(fd);
    if (!rc && create) rc = sync_dir(dir);
    return rc;
}

static int fragment(uint32_t node, uint32_t shard, uint64_t stripe,
                    const uint8_t *data, uint32_t len, uint64_t *offset)
{
    (void)shard;
    if (node != storage_node_id) return -EINVAL;
    *offset = 0;
    return hg_kv_put_estripe_chunk(stripe, data, len);
}
static const char *string(const struct hive_config_value *obj, const char *name)
{
    const struct hive_config_value *v = hive_config_get(obj, name);
    return v && v->type == HIVE_CONFIG_STRING ? v->text : NULL;
}
static void escape(char *out, const char *in)
{
    while (*in) {
        unsigned char ch = *in++;
        if (ch == '"' || ch == '\\') { *out++ = '\\'; *out++ = ch; }
        else if (ch < 32) { sprintf(out, "\\u%04x", ch); out += 6; }
        else *out++ = ch;
    }
    *out = 0;
}
static int edit_order(const void *a,const void *b)
{ return strcmp(((const struct RaftSettingEdit *)a)->key,((const struct RaftSettingEdit *)b)->key); }
static bool fields(const struct hive_config_value *object,const char *const *allowed,size_t count)
{
    if(!object || object->type!=HIVE_CONFIG_OBJECT)return false;
    for(const struct hive_config_value *v=object->children;v;v=v->next) {
        bool found=false;
        for(size_t i=0;i<count;++i)if(!strcmp(v->name,allowed[i]))found=true;
        if(!found)return false;
    }
    return true;
}
static int settings_request(const struct hg_runtime_config *cfg,const struct hive_config_value *root,struct RaftCmd *cmd)
{
    const char *const top[]={"op","request_id","edits"};
    const char *const properties[]={"key","action","value","expect","expected"};
    if(!fields(root,top,3))return -EINVAL;
    const char *id=string(root,"request_id");
    const struct hive_config_value *array=hive_config_get(root,"edits");
    if(!id || !*id || strlen(id)>128 || !array || array->type!=HIVE_CONFIG_ARRAY)return -EINVAL;
    cmd->op_type=HG_OP_SETTINGS_TXN;
    struct RaftSettingsTxn *t=&cmd->u.settings_txn;
    t->cluster_id=cfg->cluster_id;t->request_length=strlen(id);memcpy(t->request,id,t->request_length);
    for(const struct hive_config_value *v=array->children;v;v=v->next) {
        if(t->count==HG_SETTING_EDITS_MAX || !fields(v,properties,5))return -EINVAL;
        const char *key=string(v,"key"),*action=string(v,"action"),*condition=string(v,"expect");
        const char *value=string(v,"value"),*expected=string(v,"expected");
        if(!hg_guard_setting_key_is_valid(key) || !action || !condition)return -EINVAL;
        struct RaftSettingEdit *e=&t->edits[t->count++];strcpy(e->key,key);
        if(!strcmp(action,"put")) {
            if(!hg_guard_setting_value_is_valid(value))return -EINVAL;
            e->action=HG_SETTING_PUT;strcpy(e->value,value);
        } else if(!strcmp(action,"delete") && !hive_config_get(v,"value"))e->action=HG_SETTING_DELETE;
        else return -EINVAL;
        if(!strcmp(condition,"any"))e->condition=HG_SETTING_ANY;
        else if(!strcmp(condition,"absent"))e->condition=HG_SETTING_ABSENT;
        else if(!strcmp(condition,"exists"))e->condition=HG_SETTING_EXISTS;
        else if(!strcmp(condition,"value")) {
            if(!hg_guard_setting_value_is_valid(expected))return -EINVAL;
            e->condition=HG_SETTING_MATCH;strcpy(e->expected,expected);
        } else return -EINVAL;
        if(e->condition!=HG_SETTING_MATCH && hive_config_get(v,"expected"))return -EINVAL;
    }
    qsort(t->edits,t->count,sizeof(*t->edits),edit_order);
    return hg_mutation_valid(cmd,cfg->cluster_id)?0:-EINVAL;
}
static void request(const struct hg_runtime_config *cfg, const char *input, size_t length,
                    char response[4096])
{
    struct hive_config_value *root = NULL; char error[128];
    int rc = hive_config_parse(input, length, &root, error, sizeof(error));
    const char *op = rc ? NULL : string(root, "op");
    uint64_t index = 0;
    if (!rc && op && !strcmp(op, "raft_status")) {
        struct hg_consensus_status s; hg_consensus_status(&s);
        snprintf(response,4096,"{\"status\":0,\"ready\":%s,\"leader\":%s,\"stored\":%"PRIu64
                 ",\"committed\":%"PRIu64",\"applied\":%"PRIu64",\"metadata_index\":%"PRIu64
                 ",\"metadata_term\":%"PRIu64",\"term\":%"PRIu64",\"leader_id\":%"PRIu64
                 ",\"leader_address\":\"%s\",\"voters\":%u,\"quorum\":%u,\"application_failures\":%"PRIu64",\"snapshot_index\":%"PRIu64",\"snapshot_term\":%"PRIu64"}",
                 s.ready?"true":"false",s.leader?"true":"false",s.stored,s.committed,s.applied,s.metadata.index,
                 s.metadata.term,s.term,s.leader_id,s.leader_address,s.voters,s.quorum,s.application_failures,s.snapshot_index,s.snapshot_term);
        hive_config_free(root); return;
    } else if(!rc && op && !strcmp(op,"raft_checkpoint")) {
        rc=hg_consensus_checkpoint(&index);
        if(!rc) {
            snprintf(response,4096,"{\"status\":0,\"checkpoint_requested\":true,\"index\":%"PRIu64"}",index);
            hive_config_free(root);return;
        }
    } else if (!rc && op && (!strcmp(op,"setting_put") || !strcmp(op,"settings_txn"))) {
        struct RaftCmd cmd={0};
        if(!strcmp(op,"settings_txn"))rc=settings_request(cfg,root,&cmd);
        else {
            const char *id=string(root,"request_id"),*key=string(root,"key"),*value=string(root,"value");
            if(!id || !*id || strlen(id)>128 || !hg_guard_setting_key_is_valid(key) ||
                !hg_guard_setting_value_is_valid(value))rc=-EINVAL;
            else {
                cmd.op_type=HG_OP_PUT_SETTING_TXN;struct RaftSettingTxn *s=&cmd.u.setting_txn;
                s->request_length=strlen(id);memcpy(s->request,id,s->request_length);
                s->setting.cluster_id=cfg->cluster_id;strcpy(s->setting.key,key);strcpy(s->setting.value,value);
            }
        }
        if(!rc) {
            struct hg_meta_result result;
            rc = hg_consensus_submit(&cmd,&result,&index);
            if (!rc) {
                char escaped[HG_META_MAX_RESULT*6+1];
                char text[HG_META_MAX_RESULT+1];
                memcpy(text,result.data,result.length); text[result.length]=0; escape(escaped,text);
                snprintf(response,4096,"{\"status\":0,\"outcome\":%u,\"index\":%"PRIu64
                    ",\"original_index\":%"PRIu64",\"replayed\":%s,\"value\":\"%.1800s\"}",
                    result.code,index,result.original_position.index,result.replayed?"true":"false",escaped);
                hive_config_free(root); return;
            }
        }
    } else if (!rc && op && !strcmp(op,"fragment_allocate")) {
        uint64_t id;rc=hg_kv_alloc_estripe_id(cfg->node_id,&id);
        if(!rc) {
            snprintf(response,4096,"{\"status\":0,\"consistency\":\"node-local-physical\",\"fragment_id\":%"PRIu64"}",id);
            hive_config_free(root);return;
        }
    } else if (!rc && op && !strcmp(op,"metadata_digest")) {
        uint8_t digest[32];struct hg_meta_position pos;
        rc=hg_meta_store_digest(digest,&pos);
        if(!rc) {
            char hex[65];for(unsigned i=0;i<32;++i)sprintf(hex+2*i,"%02x",digest[i]);
            snprintf(response,4096,"{\"status\":0,\"consistency\":\"local-diagnostic\",\"digest\":\"%s\",\"metadata_index\":%"PRIu64",\"metadata_term\":%"PRIu64"}",hex,pos.index,pos.term);
            hive_config_free(root);return;
        }
    } else if (!rc && op && (!strcmp(op,"setting_get") || !strcmp(op,"setting_get_local"))) {
        char value[HG_CLUSTER_SETTING_VALUE_MAX], escaped[HG_CLUSTER_SETTING_VALUE_MAX*6+1];
        bool local=!strcmp(op,"setting_get_local");
        rc=local?hg_consensus_read_local_setting(string(root,"key"),value):hg_consensus_read_setting(string(root,"key"),value);
        if (!rc) {
            escape(escaped,value); snprintf(response,4096,"{\"status\":0,\"consistency\":\"%s\",\"value\":\"%s\"}",local?"local-diagnostic":"linearizable",escaped);
            hive_config_free(root); return;
        }
    } else if (!rc) rc = -EOPNOTSUPP;
    struct hg_consensus_status status;hg_consensus_status(&status);
    snprintf(response,4096,"{\"status\":%d,\"leader_id\":%"PRIu64",\"leader_address\":\"%s\",\"outcome_unknown\":%s}",
        rc,status.leader_id,status.leader_address,(rc==-ETIMEDOUT || rc==-EAGAIN)?"true":"false");
    hive_config_free(root);
}
static bool full(int fd, void *buf, size_t len, bool writing)
{
    uint8_t *p = buf;
    while (len && !stopping) {
        ssize_t n = writing ? send(fd,p,len,MSG_NOSIGNAL) : recv(fd,p,len,0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n; len -= n;
    }
    return !len;
}
static int serve(const struct hg_runtime_config *cfg)
{
    struct stat st;
    if (!lstat(cfg->guard_socket,&st)) {
        if (!S_ISSOCK(st.st_mode) || st.st_uid != getuid()) return -EEXIST;
        if (unlink(cfg->guard_socket)) return -errno;
    } else if (errno != ENOENT) return -errno;
    int fd = socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
    if (fd < 0) return -errno;
    struct sockaddr_un addr = {.sun_family = AF_UNIX}; strcpy(addr.sun_path,cfg->guard_socket);
    if (bind(fd,(struct sockaddr *)&addr,sizeof(addr)) || chmod(cfg->guard_socket,0600) || listen(fd,8)) {
        int rc = -errno; close(fd); return rc;
    }
    fprintf(stderr,"hive_guard: %s guard control listening; consult raft_status for readiness: %s\n",hg_mode_name(cfg->mode),cfg->guard_socket);
    while (!stopping) {
        struct pollfd p = {fd,POLLIN,0};
        int rc = poll(&p,1,100);
        if (rc < 0 && errno == EINTR) continue;
        if (rc < 0) break;
        if (!rc) continue;
        int client = accept4(fd,NULL,NULL,SOCK_CLOEXEC);
        if (client < 0) continue;
        struct timeval timeout = {.tv_sec = 2};
        setsockopt(client,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));
        setsockopt(client,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof(timeout));
        uint32_t netlen;
        if (full(client,&netlen,4,false)) {
            size_t len = ntohl(netlen);
            if (len && len <= 4096) {
                char input[4096],response[4096];
                if (full(client,input,len,false)) {
                    request(cfg,input,len,response); netlen = htonl(strlen(response));
                    if (full(client,&netlen,4,true) && full(client,response,strlen(response),true))
                        hg_consensus_event("response_sent",0,0,0,0);
                }
            }
        }
        close(client);
    }
    close(fd); unlink(cfg->guard_socket); return 0;
}

int hg_development_run(const struct hg_runtime_config *cfg)
{
    if (cfg->mode == HG_MODE_PRODUCTION) {
        fprintf(stderr,"hive_guard: production startup is disabled in Stage 0 Commit 5\n");
        return EXIT_FAILURE;
    }
    hifs_sql_disable_runtime(); /* Install before any legacy worker/SQL connection. */
    struct hg_cluster_bootstrap bootstrap;const uint8_t *group=NULL;
    if(cfg->mode==HG_MODE_CLUSTER_TEST) {
        int error=hg_cluster_load(cfg,&bootstrap);
        if(error) {
            fprintf(stderr,"hive_guard: cluster-test requires cluster_manifest matching cluster identity and full membership (%d); prepare once with --prepare-cluster\n",error);
            return EXIT_FAILURE;
        }
        group=bootstrap.digest;
    }
    const char *binding_name=group?"hivefs-binding-v2":"hivefs-binding-v1";
    const char *marker_name=group?"hivefs-initialized-v2":"hivefs-initialized-v1";
    const char *additional[]={cfg->wbl_dir,cfg->mcl_dir,cfg->snapshot_dir,cfg->log_dir};
    const struct hg_storage_member_config *self=hg_storage_self(cfg);
    /* No metadata is opened before the local bindings and shared genesis validate. */
    uint8_t token[32]; int rc = 0, lock = -1;
    if (cfg->initialize) {
        if (empty(cfg->kv_dir) != 1 || empty(cfg->raft_dir) != 1) {
            fprintf(stderr,"hive_guard: initialization requires empty isolated stores; existing data preserved\n");
            return EXIT_FAILURE;
        }
        if(group)for(unsigned i=0;i<4;++i) if(empty(additional[i])!=1) {
            fprintf(stderr,"hive_guard: initialization requires independent empty state/checkpoint directories\n");return EXIT_FAILURE;
        }
        rc = directory(cfg->data_dir,true);
    } else rc = directory(cfg->data_dir,false);
    if (rc) goto fail;
    char path[512]; snprintf(path,sizeof(path),"%s/.guard.lock",cfg->data_dir);
    lock = open(path,O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC,0600);
    if (lock < 0 || flock(lock,LOCK_EX|LOCK_NB)) { rc = -EBUSY; goto fail; }
    if (cfg->initialize) {
        /* Re-check under the lifetime lock, protecting concurrent initializers. */
        if (empty(cfg->kv_dir)!=1 || empty(cfg->raft_dir)!=1) { rc=-EEXIST; goto fail; }
        rc = directory(cfg->kv_dir,true);
        if (!rc) rc = directory(cfg->raft_dir,true);
        if (!rc && getrandom(token,sizeof(token),0) != sizeof(token)) rc=-EIO;
    } else {
        rc = directory(cfg->kv_dir,false);
        if (!rc) rc = directory(cfg->raft_dir,false);
    }
    if (!rc) rc = binding(cfg,cfg->kv_dir,binding_name,token,cfg->initialize,true,group);
    if (!rc) rc = binding(cfg,cfg->raft_dir,binding_name,token,cfg->initialize,false,group);
    if (!rc && !cfg->initialize) rc = binding(cfg,cfg->data_dir,marker_name,token,false,false,group);
    if(group)for(unsigned i=0;!rc && i<4;++i) {
        rc=directory(additional[i],cfg->initialize);
        if(!rc)rc=binding(cfg,additional[i],"hivefs-owner-v1",token,cfg->initialize,false,group);
    }
    if (rc) goto fail;
    struct sigaction action = {.sa_handler = stop_signal}; sigemptyset(&action.sa_mask);
    sigaction(SIGTERM,&action,NULL); sigaction(SIGINT,&action,NULL);
    /* libuv reports broken peer connections through its write callbacks. A
     * departed Raft/fragment peer must not terminate the process via SIGPIPE. */
    struct sigaction ignore={.sa_handler=SIG_IGN};sigemptyset(&ignore.sa_mask);
    sigaction(SIGPIPE,&ignore,NULL);
    rc = hg_consensus_start(cfg,group?&bootstrap:NULL);
    if (rc) goto fail;
    if (cfg->initialize) rc = binding(cfg,cfg->data_dir,marker_name,token,true,false,group);
    if (!rc) {
        storage_node_id = cfg->node_id;
        rc = hifs_sn_tcp_start_data_only(self->address,self->stripe_port,fragment);
    }
    if (!rc) rc = serve(cfg);
    hifs_sn_tcp_stop(); hg_consensus_stop(); hg_kv_shutdown();
    if (!rc) { close(lock); return EXIT_SUCCESS; }
fail:
    fprintf(stderr,"hive_guard: durable guard startup/recovery refused (%d). "
            "Use --initialize only for fresh isolated stores; incompatible metadata, missing durable "
            "Raft history, identity mismatch, or interrupted initialization requires operator recovery. "
            "No automatic migration or re-bootstrap is permitted.\n",rc);
    if (lock >= 0) close(lock);
    hg_kv_shutdown(); return EXIT_FAILURE;
}
