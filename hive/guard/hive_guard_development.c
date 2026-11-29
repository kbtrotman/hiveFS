#define _GNU_SOURCE
#include "../common/hive_common_sql_policy.h"
/* Explicit isolated development/cluster-test guard startup. Legacy mutation servers are
 * deliberately not started. Unsupported namespace operations remain fenced. */
#include "hive_guard_consensus.h"
#include "hive_guard_control_internal.h"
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
#include <limits.h>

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
/* A canonical, owner-only sidecar serializes filesystem endpoint ownership,
 * including parent aliases and separate network namespaces. It contains no
 * metadata and is never unlinked: replacing a locked inode would break flock. */
static int control_owner(const char *path)
{
    char parent[HG_CONFIG_PATH_SIZE],resolved[PATH_MAX],lock_path[PATH_MAX];
    strcpy(parent,path);char *slash=strrchr(parent,'/');const char *name=strrchr(path,'/')+1;
    if(slash==parent)slash[1]=0;else *slash=0;
    if(!realpath(parent,resolved))return -errno;
    int n=snprintf(lock_path,sizeof(lock_path),"%s%s%s.owner.lock",resolved,!strcmp(resolved,"/")?"":"/",name);
    if(n<0 || (size_t)n>=sizeof(lock_path))return -ENAMETOOLONG;
    int fd=open(lock_path,O_RDWR|O_CREAT|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC,0600);
    if(fd<0)return -errno;
    struct stat st;
    if(fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_uid!=getuid() || st.st_nlink!=1 || st.st_size || (st.st_mode&0077)) {
        close(fd);return -EACCES;
    }
    if(flock(fd,LOCK_EX|LOCK_NB)){int rc=errno==EWOULDBLOCK?-EADDRINUSE:-errno;close(fd);return rc;}
    return fd;
}
static int stale_control_socket(const char *path)
{
    struct stat before,after;
    if(lstat(path,&before))return errno==ENOENT?0:-errno;
    if(!S_ISSOCK(before.st_mode) || before.st_uid!=getuid())return -EEXIST;
    int fd=socket(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0);if(fd<0)return -errno;
    struct sockaddr_un address={.sun_family=AF_UNIX};strcpy(address.sun_path,path);
    int rc=connect(fd,(struct sockaddr *)&address,sizeof(address));int error=errno;close(fd);
    if(!rc || error==EINPROGRESS || error==EAGAIN || error==EALREADY)return -EADDRINUSE;
    if(error!=ECONNREFUSED)return -error;
    if(lstat(path,&after) || before.st_dev!=after.st_dev || before.st_ino!=after.st_ino)return -EAGAIN;
    return unlink(path)?-errno:0;
}
static int serve(const struct hg_runtime_config *cfg)
{
    int owner=control_owner(cfg->guard_socket);
    if(owner<0){fprintf(stderr,"hive_guard: control socket already claimed or unavailable (%d): %s\n",owner,cfg->guard_socket);return owner;}
    int rc=stale_control_socket(cfg->guard_socket);
    if(rc){fprintf(stderr,"hive_guard: control socket cannot replace a live/invalid endpoint (%d): %s\n",rc,cfg->guard_socket);close(owner);return rc;}
    int fd=socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
    if(fd<0){rc=-errno;close(owner);return rc;}
    struct sockaddr_un addr={.sun_family=AF_UNIX};strcpy(addr.sun_path,cfg->guard_socket);
    if(bind(fd,(struct sockaddr *)&addr,sizeof(addr))){rc=-errno;close(fd);close(owner);return rc;}
    struct stat bound;
    if(lstat(cfg->guard_socket,&bound)){rc=-errno;close(fd);close(owner);return rc;}
    if(chmod(cfg->guard_socket,0600) || listen(fd,8)){rc=-errno;goto closed;}
    fprintf(stderr,"hive_guard: %s guard control listening; consult raft_status for readiness: %s\n",hg_mode_name(cfg->mode),cfg->guard_socket);
    while (!stopping) {
        struct pollfd p = {fd,POLLIN,0};
        int polled=poll(&p,1,100);
        if(polled<0 && errno==EINTR)continue;
        if(polled<0){rc=-errno;break;}
        if(!polled)continue;
        int client = accept4(fd,NULL,NULL,SOCK_CLOEXEC);
        if (client < 0) continue;
        struct timeval timeout = {.tv_sec = 2};
        setsockopt(client,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));
        setsockopt(client,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof(timeout));
        uint32_t netlen;
        if (full(client,&netlen,4,false)) {
            uint32_t frame=ntohl(netlen);size_t len=frame & UINT32_C(0x7fffffff);
            if((frame & UINT32_C(0x80000000)) && len && len<=HG_CONTROL_LARGE_FRAME) {
                char input[HG_CONTROL_LARGE_FRAME],response[HG_CONTROL_LARGE_RESPONSE];
                if(full(client,input,len,false)) {
                    hg_guard_control_large_request(cfg,input,len,response);netlen=htonl(strlen(response));
                    if(full(client,&netlen,4,true) && full(client,response,strlen(response),true))hg_consensus_event("response_sent",0,0,0,0);
                }
            } else if (!(frame & UINT32_C(0x80000000)) && len && len <= 4096) {
                char input[4096],response[4096];
                if (full(client,input,len,false)) {
                    hg_guard_control_request(cfg,input,len,response); netlen = htonl(strlen(response));
                    if (full(client,&netlen,4,true) && full(client,response,strlen(response),true))
                        hg_consensus_event("response_sent",0,0,0,0);
                }
            }
        }
        close(client);
    }
closed:
    close(fd);
    struct stat current;
    if(!lstat(cfg->guard_socket,&current) && current.st_dev==bound.st_dev && current.st_ino==bound.st_ino)unlink(cfg->guard_socket);
    close(owner);return rc;
}

int hg_development_run(const struct hg_runtime_config *cfg)
{
    if (cfg->mode == HG_MODE_PRODUCTION) {
        fprintf(stderr,"hive_guard: production startup is disabled pending production-readiness work\n");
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
    rc = hg_consensus_start(cfg,group?&bootstrap:NULL,token);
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
