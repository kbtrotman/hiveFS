#include "hive_guard_config.h"
#include "../common/hive_common.h"
#include "../common/hive_common_config.h"

#include <arpa/inet.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/un.h>

enum setting_type { TEXT, U16, U32, U64, MODE, STORAGE, RAFT };
struct setting {
    const char *key, *option, *env;
    enum setting_type type;
    size_t offset, capacity;
};
#define FIELD(key, option, env, type, member) \
    {key, option, env, type, offsetof(struct hg_runtime_config, member), \
     sizeof(((struct hg_runtime_config *)0)->member)}
static const struct setting settings[] = {
    FIELD("cluster_manifest", "cluster-manifest", "HIVEFS_CLUSTER_MANIFEST", TEXT, cluster_manifest),
    FIELD("raft_bind_address", "raft-bind-address", "HIVEFS_RAFT_BIND_ADDRESS", TEXT, raft_bind_address),
    FIELD("raft_request_timeout_ms", "raft-request-timeout-ms", "HIVEFS_RAFT_REQUEST_TIMEOUT_MS", U32, raft_request_timeout_ms),
    FIELD("mode", "mode", "HIVEFS_MODE", MODE, mode),
    FIELD("cluster_id", "cluster-id", "HIVEFS_CLUSTER_ID", U64, cluster_id),
    FIELD("storage_node_id", "node-id", "HIVEFS_NODE_ID", U32, node_id),
    FIELD("min_nodes_req", "min-nodes", "HIVEFS_MIN_NODES", U32, min_nodes_req),
    FIELD("data_dir", "data-dir", "HIVEFS_DATA_DIR", TEXT, data_dir),
    FIELD("kv_dir", "kv-dir", "HIVEFS_KV_DIR", TEXT, kv_dir),
    FIELD("raft_dir", "raft-dir", "HIVEFS_RAFT_DIR", TEXT, raft_dir),
    FIELD("wbl_dir", "wbl-dir", "HIVEFS_WBL_DIR", TEXT, wbl_dir),
    FIELD("mcl_dir", "mcl-dir", "HIVEFS_MCL_DIR", TEXT, mcl_dir),
    FIELD("snapshot_dir", "snapshot-dir", "HIVEFS_SNAPSHOT_DIR", TEXT, snapshot_dir),
    FIELD("log_dir", "log-dir", "HIVEFS_LOG_DIR", TEXT, log_dir),
    FIELD("guard_socket", "guard-socket", "HIVEFS_GUARD_SOCKET", TEXT, guard_socket),
    FIELD("listen_address", "listen-address", ENV_LISTEN_ADDR, TEXT, listen_address),
    FIELD("listen_port", "listen-port", ENV_LISTEN_PORT, U16, listen_port),
    FIELD("storage_node_client_connect_timeout_ms", "idle-timeout-ms", ENV_IDLE_MS, U32, idle_timeout_ms),
    {"storage_nodes", "storage-nodes", "HIVEFS_STORAGE_NODES", STORAGE, 0, 0},
    {"raft_members", "raft-members", "HIVEFS_RAFT_MEMBERS", RAFT, 0, 0},
};
#define SETTING_COUNT (sizeof(settings) / sizeof(settings[0]))

static int failure(char *error, size_t size, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(error, size, fmt, ap);
    va_end(ap);
    return -1;
}

const char *hg_mode_name(enum hg_operating_mode mode)
{
    switch (mode) {
    case HG_MODE_PRODUCTION: return "production";
    case HG_MODE_DEVELOPMENT: return "development";
    case HG_MODE_CLUSTER_TEST: return "cluster-test";
    }
    return "invalid";
}

static int copy(char *out, size_t cap, const char *text)
{
    if (!text || !*text || strlen(text) >= cap) return -1;
    memcpy(out, text, strlen(text) + 1);
    return 0;
}

static bool present(const struct hive_config_value *v)
{
    return v && v->type != HIVE_CONFIG_NULL;
}

static int number_field(const struct hive_config_value *obj, const char *key,
                         uint64_t maximum, uint64_t *out)
{
    const struct hive_config_value *v = hive_config_get(obj, key);
    return hive_config_u64(v, out) == 0 && *out <= maximum ? 0 : -1;
}

static int string_field(const struct hive_config_value *obj, const char *key,
                         char *out, size_t cap)
{
    const struct hive_config_value *v = hive_config_get(obj, key);
    return v && v->type == HIVE_CONFIG_STRING ? copy(out, cap, v->text) : -1;
}

static int members(struct hg_runtime_config *cfg, enum setting_type type,
                    const struct hive_config_value *array)
{
    if (array->type != HIVE_CONFIG_ARRAY) return -1;
    size_t count = 0;
    for (const struct hive_config_value *v = array->children; v; v = v->next) {
        if (count == HG_CONFIG_MAX_MEMBERS || v->type != HIVE_CONFIG_OBJECT) return -1;
        uint64_t n;
        for (const struct hive_config_value *field = v->children; field; field = field->next) {
            bool known = !strcmp(field->name, "id") || !strcmp(field->name, "address");
            if (type == STORAGE)
                known |= !strcmp(field->name, "guard_port") || !strcmp(field->name, "stripe_port") ||
                         !strcmp(field->name, "capacity_bytes");
            else known |= !strcmp(field->name, "role");
            if (!known) return -1;
        }
        if (type == STORAGE) {
            struct hg_storage_member_config *m = &cfg->storage[count];
            if (number_field(v, "id", UINT32_MAX, &n)) return -1;
            m->id = (uint32_t)n;
            if (string_field(v, "address", m->address, sizeof(m->address))) return -1;
            if (number_field(v, "guard_port", UINT16_MAX, &n)) return -1;
            m->guard_port = (uint16_t)n;
            if (number_field(v, "stripe_port", UINT16_MAX, &n)) return -1;
            m->stripe_port = (uint16_t)n;
            if (number_field(v, "capacity_bytes", UINT64_MAX, &m->capacity_bytes)) return -1;
        } else {
            struct hg_raft_member_config *m = &cfg->raft[count];
            if (number_field(v, "id", UINT64_MAX, &m->id) ||
                string_field(v, "address", m->address, sizeof(m->address))) return -1;
            const struct hive_config_value *role = hive_config_get(v, "role");
            m->voter = true;
            if (present(role)) {
                if (role->type != HIVE_CONFIG_STRING) return -1;
                if (!strcmp(role->text, "learner")) m->voter = false;
                else if (strcmp(role->text, "voter")) return -1;
            }
        }
        ++count;
    }
    if (type == STORAGE) cfg->storage_count = count;
    else cfg->raft_count = count;
    return 0;
}

static int assign(struct hg_runtime_config *cfg, const struct setting *s,
                   const struct hive_config_value *v)
{
    void *dest = (char *)cfg + s->offset;
    if (s->type == STORAGE || s->type == RAFT) return members(cfg, s->type, v);
    if (s->type == TEXT) return v->type == HIVE_CONFIG_STRING ? copy(dest, s->capacity, v->text) : -1;
    if (s->type == MODE) {
        if (v->type != HIVE_CONFIG_STRING) return -1;
        if (!strcmp(v->text, "development")) cfg->mode = HG_MODE_DEVELOPMENT;
        else if (!strcmp(v->text, "cluster-test")) cfg->mode = HG_MODE_CLUSTER_TEST;
        else if (!strcmp(v->text, "production")) cfg->mode = HG_MODE_PRODUCTION;
        else return -1;
        return 0;
    }
    uint64_t n;
    if (hive_config_u64(v, &n)) return -1;
    if (s->type == U64) *(uint64_t *)dest = n;
    else if (s->type == U32 && n <= UINT32_MAX) *(uint32_t *)dest = (uint32_t)n;
    else if (s->type == U16 && n <= UINT16_MAX) *(uint16_t *)dest = (uint16_t)n;
    else return -1;
    return 0;
}

static int assign_text(struct hg_runtime_config *cfg, const struct setting *s,
                        const char *text, char *error, size_t size)
{
    struct hive_config_value v = {.type = HIVE_CONFIG_STRING, .text = (char *)text};
    struct hive_config_value *parsed = NULL;
    if (s->type == STORAGE || s->type == RAFT) {
        if (hive_config_parse(text, strlen(text), &parsed, error, size)) return -1;
    } else if (s->type == U16 || s->type == U32 || s->type == U64) v.type = HIVE_CONFIG_NUMBER;
    int rc = assign(cfg, s, parsed ? parsed : &v);
    hive_config_free(parsed);
    return rc;
}

static bool ipv4(const char *text)
{
    struct in_addr address;
    return inet_pton(AF_INET, text, &address) == 1;
}

static int endpoint(const char *text, char *ip, uint16_t *port)
{
    const char *colon = strchr(text, ':');
    if (!colon || colon == text || (size_t)(colon - text) >= HG_CONFIG_ADDRESS_SIZE) return -1;
    memcpy(ip, text, (size_t)(colon - text));
    ip[colon - text] = 0;
    uint64_t n;
    if (!ipv4(ip) || !strcmp(ip, "0.0.0.0") ||
        hive_config_parse_u64(colon + 1, &n) || !n || n > UINT16_MAX) return -1;
    *port = (uint16_t)n;
    return 0;
}

static bool path_valid(const char *p)
{
    size_t len = strlen(p);
    if (len < 2 || p[0] != '/' || p[len - 1] == '/' || strstr(p, "//")) return false;
    for (const unsigned char *c = (const unsigned char *)p; *c; ++c)
        if (*c < 32 || *c == 127) return false;
    for (const char *part = p + 1; *part;) {
        size_t n = strcspn(part, "/");
        if ((n == 1 && part[0] == '.') || (n == 2 && !memcmp(part, "..", 2))) return false;
        part += n;
        if (*part) ++part;
    }
    return true;
}

static bool contains(const char *parent, const char *child)
{
    size_t len = strlen(parent);
    return !strncmp(parent, child, len) && (child[len] == 0 || child[len] == '/');
}

int hg_runtime_config_validate(const struct hg_runtime_config *c, char *error, size_t size)
{
    if (c->mode != HG_MODE_PRODUCTION && c->mode != HG_MODE_DEVELOPMENT && c->mode != HG_MODE_CLUSTER_TEST)
        return failure(error, size, "invalid operating mode");
    if (!c->cluster_id || !c->node_id) return failure(error, size, "nonzero cluster_id and storage_node_id are required");
    if (!c->storage_count || c->storage_count > HG_CONFIG_MAX_MEMBERS ||
        !c->raft_count || c->raft_count > HG_CONFIG_MAX_MEMBERS)
        return failure(error, size, "explicit storage_nodes and raft_members are required (maximum %u each)", HG_CONFIG_MAX_MEMBERS);
    if (c->mode == HG_MODE_PRODUCTION &&
        (c->min_nodes_req < 4 || c->storage_count < c->min_nodes_req))
        return failure(error, size, "production requires at least four storage nodes and storage_count >= min_nodes_req");
    if (c->mode == HG_MODE_DEVELOPMENT && (c->storage_count != 1 || c->raft_count != 1))
        return failure(error, size, "development requires exactly one storage node and one voting Raft member");
    if (!ipv4(c->listen_address) || !c->listen_port || !c->idle_timeout_ms || c->idle_timeout_ms > INT_MAX)
        return failure(error, size, "invalid IPv4 listener, port, or idle timeout");
    if (c->raft_request_timeout_ms < 100 || c->raft_request_timeout_ms > 60000)
        return failure(error,size,"Raft request timeout must be 100..60000 milliseconds");
    if (c->cluster_manifest[0] && (!path_valid(c->cluster_manifest) || !strcmp(c->cluster_manifest,c->config_path)))
        return failure(error,size,"invalid cluster manifest path");
    if (c->action == HG_CONFIG_PREPARE_CLUSTER &&
        (c->mode != HG_MODE_CLUSTER_TEST || !c->cluster_manifest[0] || c->initialize))
        return failure(error,size,"--prepare-cluster requires cluster-test mode, cluster_manifest and no --initialize");
    if (!c->metadata_sync_wal) return failure(error, size, "authoritative metadata requires synchronous WAL durability");
    if (c->allow_development_storage != (c->mode != HG_MODE_PRODUCTION))
        return failure(error, size, "development storage relaxation does not match operating mode");
    const char *dirs[] = {c->kv_dir, c->raft_dir, c->wbl_dir, c->mcl_dir, c->snapshot_dir, c->log_dir};
    if (!path_valid(c->data_dir) || !path_valid(c->config_path) || !path_valid(c->guard_socket) ||
        strlen(c->guard_socket) >= sizeof(((struct sockaddr_un *)0)->sun_path))
        return failure(error, size, "configuration, data and Unix socket paths must be absolute, normalized and within length limits");
    if (c->mode != HG_MODE_PRODUCTION && contains(HIVE_DATA_DIR, c->data_dir))
        return failure(error, size, "development and cluster-test require an isolated data_dir outside " HIVE_DATA_DIR);
    if (strlen(c->wbl_dir) + sizeof("/wbl-18446744073709551615.log") > HG_CONFIG_PATH_SIZE ||
        strlen(c->mcl_dir) + sizeof("/mcl-18446744073709551615.log") > HG_CONFIG_PATH_SIZE)
        return failure(error, size, "WBL/MCL directory leaves insufficient space for log filenames");
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); ++i) {
        if (!path_valid(dirs[i])) return failure(error, size, "invalid state directory: %s", dirs[i]);
        if ((c->cluster_manifest[0] && contains(dirs[i],c->cluster_manifest)) || contains(dirs[i], c->config_path) || !strcmp(dirs[i], c->guard_socket))
            return failure(error, size, "state directory conflicts with configuration or socket path");
        if (c->mode != HG_MODE_PRODUCTION && contains(HIVE_DATA_DIR, dirs[i]))
            return failure(error, size, "development and cluster-test state paths must be outside " HIVE_DATA_DIR);
        for (size_t j = 0; j < i; ++j)
            if (contains(dirs[i], dirs[j]) || contains(dirs[j], dirs[i]))
                return failure(error, size, "state directories overlap: %s and %s", dirs[i], dirs[j]);
    }
    size_t self_storage = SIZE_MAX, self_raft = SIZE_MAX, voters = 0;
    for (size_t i = 0; i < c->storage_count; ++i) {
        const struct hg_storage_member_config *m = &c->storage[i];
        if (!m->id || !ipv4(m->address) || !strcmp(m->address, "0.0.0.0") ||
            !m->guard_port || !m->stripe_port || m->guard_port == m->stripe_port || !m->capacity_bytes)
            return failure(error, size, "invalid storage member identity, IPv4 address, ports or capacity");
        if (m->id == c->node_id) self_storage = i;
        for (size_t j = 0; j < i; ++j) {
            const struct hg_storage_member_config *n = &c->storage[j];
            if (m->id == n->id || (!strcmp(m->address, n->address) &&
                (m->guard_port == n->guard_port || m->stripe_port == n->stripe_port ||
                 m->guard_port == n->stripe_port || m->stripe_port == n->guard_port)))
                return failure(error, size, "duplicate storage identity or overlapping storage endpoints");
        }
    }
    for (size_t i = 0; i < c->raft_count; ++i) {
        const struct hg_raft_member_config *m = &c->raft[i];
        char ip[HG_CONFIG_ADDRESS_SIZE];
        uint16_t port;
        if (!m->id || endpoint(m->address, ip, &port)) return failure(error, size, "invalid Raft member endpoint or identity");
        bool known = false;
        for (size_t j = 0; j < c->storage_count; ++j) {
            const struct hg_storage_member_config *n = &c->storage[j];
            if (m->id == n->id) {
                known = true;
                if (strcmp(ip, n->address))
                    return failure(error, size, "Raft endpoint address conflicts with its storage member address");
            }
            if (!strcmp(ip, n->address) && (port == n->guard_port || port == n->stripe_port))
                return failure(error, size, "Raft and storage endpoints overlap");
        }
        if (!known) return failure(error, size, "Raft member is absent from storage membership");
        for (size_t j = 0; j < i; ++j) {
            char other[HG_CONFIG_ADDRESS_SIZE];
            uint16_t other_port;
            if (endpoint(c->raft[j].address, other, &other_port) || m->id == c->raft[j].id ||
                (!strcmp(ip, other) && port == other_port))
                return failure(error, size, "duplicate Raft identity or endpoint");
        }
        if (m->id == c->node_id) self_raft = i;
        voters += m->voter;
    }
    if (self_storage == SIZE_MAX || self_raft == SIZE_MAX || !voters)
        return failure(error, size, "local node must belong to storage and Raft membership; at least one voter is required");
    if (c->mode == HG_MODE_DEVELOPMENT && !c->raft[self_raft].voter)
        return failure(error, size, "development's sole Raft member must be a voter");
    if (c->raft_bind_address[0]) {
        char ip[HG_CONFIG_ADDRESS_SIZE], advertised[HG_CONFIG_ADDRESS_SIZE]; uint16_t port, actual;
        if (endpoint(c->raft_bind_address,ip,&port) || endpoint(c->raft[self_raft].address,advertised,&actual) || port != actual)
            return failure(error,size,"Raft bind address must use its advertised port and a concrete IPv4 address");
    }
    const struct hg_storage_member_config *self = &c->storage[self_storage];
    if (c->listen_port != self->guard_port || (strcmp(c->listen_address, "0.0.0.0") && strcmp(c->listen_address, self->address)))
        return failure(error, size, "local listener conflicts with local storage membership");
    if (self->guard_port == self->stripe_port)
        return failure(error, size, "guard and stripe listeners require distinct local ports");
    return 0;
}

int hg_runtime_config_resolve(int argc, char *const argv[], struct hg_runtime_config *out,
                              char *error, size_t size)
{
    struct hg_runtime_config c = {.mode = HG_MODE_PRODUCTION, .min_nodes_req = 4,
        .listen_port = 7070, .idle_timeout_ms = 30000, .metadata_sync_wal = true, .raft_request_timeout_ms = 3000};
    const char *cli[SETTING_COUNT] = {0};
    bool explicit_config = false, seen_check = false, seen_init = false, seen_prepare = false;
    const char *path = getenv("HIVEFS_CONFIG");
    if (path) explicit_config = true;
    else path = HIVE_NODE_CONF_PATH;
    bool cli_config = false;
    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (!strcmp(arg, "--help")) { memset(out, 0, sizeof(*out)); out->action = HG_CONFIG_HELP; return 0; }
        if (!strcmp(arg, "--check-config") && !seen_check) { c.action = HG_CONFIG_CHECK; seen_check = true; continue; }
        if (!strcmp(arg,"--prepare-cluster") && !seen_prepare) {
            c.action = HG_CONFIG_PREPARE_CLUSTER; seen_prepare = true; continue;
        }
        if (!strcmp(arg, "--initialize") && !seen_init) { c.initialize = true; seen_init = true; continue; }
        if (!strncmp(arg, "--config=", 9) && !cli_config) {
            path = arg + 9; explicit_config = cli_config = true; continue;
        }
        bool found = false;
        for (size_t j = 0; j < SETTING_COUNT; ++j) {
            size_t len = strlen(settings[j].option);
            if (!strncmp(arg, "--", 2) && !strncmp(arg + 2, settings[j].option, len) && arg[len + 2] == '=') {
                if (cli[j]) return failure(error, size, "duplicate option --%s", settings[j].option);
                cli[j] = arg + len + 3; found = true; break;
            }
        }
        if (!found) return failure(error, size, "unknown or duplicate option: %s (use --help)", arg);
    }
    if (seen_check && seen_prepare) return failure(error,size,"--check-config and --prepare-cluster conflict");
    if (copy(c.config_path, sizeof(c.config_path), path)) return failure(error, size, "invalid configuration path");
    struct hive_config_value *root = NULL;
    /* Missing default file is permitted only with explicit, complete overrides. */
    FILE *probe = fopen(path, "rb");
    if (probe) {
        fclose(probe);
        if (hive_config_load(path, &root, error, size)) return -1;
        if (root->type != HIVE_CONFIG_OBJECT) {
            hive_config_free(root); return failure(error, size, "configuration must be a JSON object");
        }
    } else if (explicit_config || errno != ENOENT) return failure(error, size, "cannot read configuration %s: %s", path, strerror(errno));
    bool assigned[SETTING_COUNT] = {0};
    int rc = -1;
    const struct hive_config_value *alias = hive_config_get(root, "node_id");
    const struct hive_config_value *node = hive_config_get(root, "storage_node_id");
    uint64_t alias_id, node_id;
    if (present(alias) && (hive_config_u64(alias, &alias_id) || alias_id > UINT32_MAX ||
        (present(node) && (hive_config_u64(node, &node_id) || alias_id != node_id)))) {
        failure(error, size, "invalid or conflicting node_id/storage_node_id aliases"); goto done;
    }
    for (size_t j = 0; j < SETTING_COUNT; ++j) {
        const struct setting *s = &settings[j];
        const struct hive_config_value *v = hive_config_get(root, s->key);
        if (!strcmp(s->key, "storage_node_id") && !present(v)) v = alias;
        const char *env = getenv(s->env);
        if (cli[j]) {
            if (assign_text(&c, s, cli[j], error, size)) { failure(error, size, "invalid option --%s", s->option); goto done; }
            assigned[j] = true;
        } else if (env) {
            if (assign_text(&c, s, env, error, size)) { failure(error, size, "invalid environment variable %s", s->env); goto done; }
            assigned[j] = true;
        } else if (present(v)) {
            if (assign(&c, s, v)) { failure(error, size, "invalid JSON field %s", s->key); goto done; }
            assigned[j] = true;
        }
    }
    if (!c.data_dir[0]) copy(c.data_dir, sizeof(c.data_dir), HIVE_DATA_DIR);
    const char *suffix[] = {"hive_kv", "hive_guard_raft", "hive_wbl", "hive_mcl", "snapshots", "logs"};
    char *dirs[] = {c.kv_dir, c.raft_dir, c.wbl_dir, c.mcl_dir, c.snapshot_dir, c.log_dir};
    for (size_t j = 0; j < sizeof(dirs) / sizeof(dirs[0]); ++j)
        if (!dirs[j][0] && snprintf(dirs[j], HG_CONFIG_PATH_SIZE, "%s/%s", c.data_dir, suffix[j]) >= (int)HG_CONFIG_PATH_SIZE) {
            failure(error, size, "derived state path exceeds length limit"); goto done;
        }
    if (!c.guard_socket[0]) {
        if (!strcmp(c.data_dir, HIVE_DATA_DIR)) copy(c.guard_socket, sizeof(c.guard_socket), HIVE_GUARD_SOCK_PATH);
        else if (snprintf(c.guard_socket, sizeof(c.guard_socket), "%s/hive_guard.sock", c.data_dir) >= (int)sizeof(c.guard_socket)) {
            failure(error, size, "derived socket path exceeds length limit"); goto done;
        }
    }
    if (!c.listen_address[0]) copy(c.listen_address, sizeof(c.listen_address), "0.0.0.0");
    for (size_t j = 0; j < SETTING_COUNT; ++j)
        if (!assigned[j] && !strcmp(settings[j].key, "listen_port"))
            for (size_t k = 0; k < c.storage_count; ++k)
                if (c.storage[k].id == c.node_id) c.listen_port = c.storage[k].guard_port;
    c.allow_development_storage = c.mode != HG_MODE_PRODUCTION;
    rc = hg_runtime_config_validate(&c, error, size);
    if (rc == 0) *out = c;
done:
    hive_config_free(root);
    return rc;
}

void hg_runtime_config_print(const struct hg_runtime_config *c, FILE *stream)
{
    fprintf(stream, "HiveFS mode=%s cluster_id=%llu node_id=%u\n", hg_mode_name(c->mode),
            (unsigned long long)c->cluster_id, c->node_id);
    if (c->mode == HG_MODE_DEVELOPMENT)
        fprintf(stream, "WARNING: DEVELOPMENT mode is supported for single-node use; it provides no node-failure redundancy and is not production-safe.\n");
    if (c->mode == HG_MODE_CLUSTER_TEST)
        fprintf(stream, "WARNING: CLUSTER_TEST permits shared physical failure domains and fewer than four storage nodes.\n");
    fprintf(stream,"raft_request_timeout_ms=%u\n",c->raft_request_timeout_ms);
    if(c->cluster_manifest[0])fprintf(stream,"cluster_manifest=%s\n",c->cluster_manifest);
    if(c->raft_bind_address[0])fprintf(stream,"raft_bind_address=%s\n",c->raft_bind_address);
    fprintf(stream, "storage_members=%zu\n", c->storage_count);
    for (size_t i = 0; i < c->storage_count; ++i)
        fprintf(stream, "  storage id=%u address=%s guard=%u stripe=%u capacity=%llu\n", c->storage[i].id,
                c->storage[i].address, c->storage[i].guard_port, c->storage[i].stripe_port,
                (unsigned long long)c->storage[i].capacity_bytes);
    size_t voters = 0;
    for (size_t i = 0; i < c->raft_count; ++i) {
        fprintf(stream, "  raft id=%llu address=%s role=%s\n", (unsigned long long)c->raft[i].id,
                c->raft[i].address, c->raft[i].voter ? "voter" : "learner");
        voters += c->raft[i].voter;
    }
    fprintf(stream, "configured_voters=%zu required_quorum=%zu metadata_policy=Raft_commit_then_sync_RocksDB_WAL\n", voters, voters / 2 + 1);
    fprintf(stream, "configuration: readiness and durable recovery are verified separately at runtime\n");
    fprintf(stream, "data redundancy: existing 4+2/replica formats and placement retained; co-located fragments do not protect against node loss; four nodes do not guarantee survival of any two node failures\n");
    fprintf(stream, "config=%s\nkv_dir=%s\nraft_dir=%s\nwbl_dir=%s\nmcl_dir=%s\nsnapshot_dir=%s\nlog_dir=%s\nguard_socket=%s\nlisten=%s:%u idle_timeout_ms=%u initialize=%s\n",
            c->config_path, c->kv_dir, c->raft_dir, c->wbl_dir, c->mcl_dir, c->snapshot_dir,
            c->log_dir, c->guard_socket, c->listen_address, c->listen_port, c->idle_timeout_ms,
            c->initialize ? "requested" : "no");
}

void hg_runtime_config_usage(FILE *stream)
{
    fprintf(stream, "Usage: hive_guard [--config=/absolute/path.json] [--check-config] [--initialize]\n");
    fprintf(stream, "Precedence: CLI > environment > JSON > defaults (production).\n");
    for (size_t i = 0; i < SETTING_COUNT; ++i)
        fprintf(stream, "  --%s=VALUE  environment: %s  JSON: %s\n", settings[i].option, settings[i].env, settings[i].key);
    fprintf(stream, "HIVEFS_CONFIG selects the configuration file; --config overrides it.\n");
    fprintf(stream, "--prepare-cluster creates a shared cluster-test manifest before per-node --initialize.\n");
    fprintf(stream, "Development startup uses real single-member Raft. Initialize fresh isolated stores explicitly with --initialize.\n");
}

static struct hg_runtime_config installed;
static bool configured;

int hg_runtime_config_install(const struct hg_runtime_config *cfg)
{
    char error[256];
    if (configured || hg_runtime_config_validate(cfg, error, sizeof(error))) return -1;
    installed = *cfg;
    configured = true;
    return 0;
}

const struct hg_runtime_config *hg_runtime_config_get(void)
{
    return configured ? &installed : NULL;
}
