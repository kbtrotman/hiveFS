/**
 * HiveFS
 *
 * Hive Mind Filesystem
 * By K. B. Trotman
 * License: GNU GPL as of 2023
 *
 */

#include "../common/hive_common_sql_policy.h"
#include "hive_guard_quota.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../common/hive_common_sql.h"

#ifndef DB_HOST
#define DB_HOST   NULL
#endif
#ifndef DB_NAME
#define DB_NAME   "hive_meta"
#endif
#ifndef DB_USER
#define DB_USER   "hiveadmin"
#endif
#ifndef DB_PASS
#define DB_PASS   "hiveadmin"
#endif
#ifndef DB_PORT
#define DB_PORT   0
#endif
#ifndef DB_SOCKET
#define DB_SOCKET "/run/mysqld/mysqld.sock"
#endif
#ifndef DB_FLAGS
#define DB_FLAGS  0
#endif

typedef struct hg_quota_node {
    uint64_t key;
    hg_quota_subject_t subject;
    hg_quota_limits_t limits;
    struct hg_quota_node *next;
} hg_quota_node_t;

typedef struct {
    hg_quota_node_t **buckets;
    size_t bucket_count;
    size_t size;
} hg_quota_table_t;

#define HG_QUOTA_REFRESH_INTERVAL_SECS (30 * 60)

static hg_quota_table_t g_quota_table         = {0};
static pthread_rwlock_t g_quota_lock          = PTHREAD_RWLOCK_INITIALIZER;
static pthread_mutex_t g_quota_refresh_mutex  = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_quota_refresh_cond    = PTHREAD_COND_INITIALIZER;
static pthread_t g_quota_refresh_thread;
static bool g_quota_refresh_thread_started    = false;
static bool g_quota_refresh_stop              = false;
static bool g_quota_initialized               = false;

static inline bool hg_quota_layer_valid(hg_quota_layer_t layer)
{
    return layer >= HG_QUOTA_LAYER_USER && layer < HG_QUOTA_LAYER_MAX;
}

static void hg_quota_subject_assign(hg_quota_subject_t *subject,
                                    hg_quota_layer_t layer,
                                    const char *identifier)
{
    if (!subject)
        return;
    subject->layer = layer;
    if (!identifier)
        identifier = "";
    hifs_safe_strcpy(subject->identifier, sizeof(subject->identifier), identifier);
}

static bool hg_quota_subject_equal(const hg_quota_subject_t *a, const hg_quota_subject_t *b)
{
    if (!a || !b)
        return false;
    if (a->layer != b->layer)
        return false;
    return strncmp(a->identifier, b->identifier, HG_QUOTA_ID_MAX) == 0;
}

static uint64_t hg_quota_hash(const hg_quota_subject_t *subject)
{
    const unsigned char *p = (const unsigned char *)subject->identifier;
    uint64_t h = 1469598103934665603ULL;
    h ^= (uint64_t)subject->layer;
    h *= 1099511628211ULL;
    while (*p) {
        h ^= (uint64_t)*p++;
        h *= 1099511628211ULL;
    }
    return h;
}

static uint64_t hg_quota_parse_u64(const char *s)
{
    return s ? strtoull(s, NULL, 10) : 0ULL;
}

static void hg_quota_clear_table(hg_quota_table_t *table)
{
    if (!table || !table->buckets)
        return;

    for (size_t i = 0; i < table->bucket_count; ++i) {
        hg_quota_node_t *node = table->buckets[i];
        while (node) {
            hg_quota_node_t *next = node->next;
            free(node);
            node = next;
        }
    }

    free(table->buckets);
    table->buckets = NULL;
    table->bucket_count = 0;
    table->size = 0;
}

static int hg_quota_rehash(hg_quota_table_t *table, size_t desired_count)
{
    if (!table)
        return -EINVAL;

    size_t bucket_count = HG_QUOTA_DEFAULT_BUCKETS;
    if (desired_count > bucket_count) {
        bucket_count = 1;
        while (bucket_count < desired_count)
            bucket_count <<= 1;
    }

    hg_quota_node_t **new_table = calloc(bucket_count, sizeof(*new_table));
    if (!new_table)
        return -ENOMEM;

    if (table->buckets) {
        for (size_t i = 0; i < table->bucket_count; ++i) {
            hg_quota_node_t *node = table->buckets[i];
            while (node) {
                hg_quota_node_t *next = node->next;
                size_t idx = node->key & (bucket_count - 1);
                node->next = new_table[idx];
                new_table[idx] = node;
                node = next;
            }
        }
        free(table->buckets);
    }

    table->buckets = new_table;
    table->bucket_count = bucket_count;
    return 0;
}

static int hg_quota_maybe_grow(hg_quota_table_t *table)
{
    if (!table)
        return -EINVAL;

    if (table->bucket_count == 0)
        return hg_quota_rehash(table, HG_QUOTA_DEFAULT_BUCKETS);

    if (table->size >= (table->bucket_count * 3) / 4)
        return hg_quota_rehash(table, table->bucket_count << 1);

    return 0;
}

static hg_quota_node_t *hg_quota_lookup(const hg_quota_table_t *table,
                                        uint64_t key,
                                        const hg_quota_subject_t *subject)
{
    if (!table || !table->buckets || table->bucket_count == 0)
        return NULL;
    size_t idx = key & (table->bucket_count - 1);
    for (hg_quota_node_t *node = table->buckets[idx]; node; node = node->next) {
        if (node->key == key && hg_quota_subject_equal(&node->subject, subject))
            return node;
    }
    return NULL;
}

static int hg_quota_set(hg_quota_table_t *table,
                        const hg_quota_subject_t *subject,
                        const hg_quota_limits_t *limits)
{
    if (!table || !subject || !limits)
        return -EINVAL;

    int rc = hg_quota_maybe_grow(table);
    if (rc != 0)
        return rc;

    uint64_t key = hg_quota_hash(subject);
    size_t idx = key & (table->bucket_count - 1);

    for (hg_quota_node_t *node = table->buckets[idx]; node; node = node->next) {
        if (node->key == key && hg_quota_subject_equal(&node->subject, subject)) {
            node->limits = *limits;
            return 0;
        }
    }

    hg_quota_node_t *node = malloc(sizeof(*node));
    if (!node)
        return -ENOMEM;
    node->key = key;
    node->subject = *subject;
    node->limits = *limits;
    node->next = table->buckets[idx];
    table->buckets[idx] = node;
    ++table->size;
    return 0;
}

static int hg_quota_remove(hg_quota_table_t *table, const hg_quota_subject_t *subject)
{
    if (!table || !subject || !table->buckets || table->bucket_count == 0)
        return -ENOENT;

    uint64_t key = hg_quota_hash(subject);
    size_t idx = key & (table->bucket_count - 1);
    hg_quota_node_t **link = &table->buckets[idx];

    while (*link) {
        if ((*link)->key == key && hg_quota_subject_equal(&(*link)->subject, subject)) {
            hg_quota_node_t *victim = *link;
            *link = victim->next;
            free(victim);
            --table->size;
            return 0;
        }
        link = &(*link)->next;
    }

    return -ENOENT;
}

static hg_quota_layer_t hg_quota_layer_from_string(const char *layer)
{
    if (!layer || !*layer)
        return HG_QUOTA_LAYER_MAX;
    if (strcmp(layer, "user") == 0)
        return HG_QUOTA_LAYER_USER;
    if (strcmp(layer, "group") == 0)
        return HG_QUOTA_LAYER_GROUP;
    if (strcmp(layer, "client_node") == 0)
        return HG_QUOTA_LAYER_CLIENT_NODE;
    if (strcmp(layer, "client_group") == 0)
        return HG_QUOTA_LAYER_CLIENT_GROUP;
    if (strcmp(layer, "share") == 0)
        return HG_QUOTA_LAYER_SHARE;
    return HG_QUOTA_LAYER_MAX;
}

static MYSQL *hg_quota_open_db(void)
{
    MYSQL *db = mysql_init(NULL);
    if (!db)
        return NULL;

    if (!hifs_sql_real_connect(db, DB_HOST, DB_USER, DB_PASS, DB_NAME,
                            DB_PORT, DB_SOCKET, DB_FLAGS)) {
        hifs_warning("hg_quota: DB connect failed: %s", mysql_error(db));
        mysql_close(db);
        return NULL;
    }

    return db;
}

static int hg_quota_load_table_from_db(hg_quota_table_t *table)
{
    static const char *sql =
        "SELECT layer, identifier, bytes_soft, bytes_hard, bytes_stop, "
        "files_soft, files_hard, files_stop "
        "FROM hive_meta.quota_settings WHERE is_enabled=1";

    if (!table)
        return -EINVAL;

    MYSQL *db = hg_quota_open_db();
    if (!db)
        return -EIO;

    if (hifs_sql_query(db, sql) != 0) {
        hifs_warning("hg_quota: load query failed: %s", mysql_error(db));
        mysql_close(db);
        return -EIO;
    }

    MYSQL_RES *res = mysql_store_result(db);
    if (!res) {
        if (mysql_field_count(db) != 0) {
            hifs_warning("hg_quota: result fetch failed: %s", mysql_error(db));
            mysql_close(db);
            return -EIO;
        }
        mysql_close(db);
        return hg_quota_rehash(table, HG_QUOTA_DEFAULT_BUCKETS);
    }

    my_ulonglong row_count = mysql_num_rows(res);
    int rc = hg_quota_rehash(table, (size_t)(row_count ? row_count << 1 : HG_QUOTA_DEFAULT_BUCKETS));
    if (rc != 0) {
        mysql_free_result(res);
        mysql_close(db);
        return rc;
    }

    MYSQL_ROW row;
    while ((row = mysql_fetch_row(res)) != NULL) {
        hg_quota_layer_t layer = hg_quota_layer_from_string(row[0]);
        const char *identifier = row[1];
        if (!hg_quota_layer_valid(layer) || !identifier || !*identifier)
            continue;

        hg_quota_subject_t subject;
        hg_quota_limits_t limits = {0};
        hg_quota_subject_assign(&subject, layer, identifier);
        limits.bytes.soft = hg_quota_parse_u64(row[2]);
        limits.bytes.hard = hg_quota_parse_u64(row[3]);
        limits.bytes.stop = hg_quota_parse_u64(row[4]);
        limits.files.soft = hg_quota_parse_u64(row[5]);
        limits.files.hard = hg_quota_parse_u64(row[6]);
        limits.files.stop = hg_quota_parse_u64(row[7]);

        rc = hg_quota_set(table, &subject, &limits);
        if (rc != 0)
            break;
    }

    mysql_free_result(res);
    mysql_close(db);
    if (rc != 0)
        hg_quota_clear_table(table);
    return rc;
}

static int hg_quota_refresh_from_db(void)
{
    hg_quota_table_t next = {0};
    int rc = hg_quota_load_table_from_db(&next);
    if (rc != 0)
        return rc;

    pthread_rwlock_wrlock(&g_quota_lock);
    hg_quota_table_t old = g_quota_table;
    g_quota_table = next;
    pthread_rwlock_unlock(&g_quota_lock);

    hg_quota_clear_table(&old);
    return 0;
}

static void *hg_quota_refresh_main(void *arg)
{
    (void)arg;

    pthread_mutex_lock(&g_quota_refresh_mutex);
    while (!g_quota_refresh_stop) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += HG_QUOTA_REFRESH_INTERVAL_SECS;

        int wait_rc = 0;
        while (!g_quota_refresh_stop && wait_rc != ETIMEDOUT)
            wait_rc = pthread_cond_timedwait(&g_quota_refresh_cond,
                                             &g_quota_refresh_mutex,
                                             &ts);

        if (g_quota_refresh_stop)
            break;

        pthread_mutex_unlock(&g_quota_refresh_mutex);
        int rc = hg_quota_refresh_from_db();
        if (rc != 0)
            hifs_warning("hg_quota: periodic refresh failed rc=%d", rc);
        pthread_mutex_lock(&g_quota_refresh_mutex);
    }
    pthread_mutex_unlock(&g_quota_refresh_mutex);

    return NULL;
}

static hg_quota_status_t hg_quota_classify(uint64_t usage,
                                           const hg_quota_thresholds_t *thr,
                                           uint64_t *limit_out)
{
    if (!thr)
        return HG_QUOTA_STATUS_OK;

    if (thr->stop && usage >= thr->stop) {
        if (limit_out) *limit_out = thr->stop;
        return HG_QUOTA_STATUS_STOP;
    }
    if (thr->hard && usage >= thr->hard) {
        if (limit_out) *limit_out = thr->hard;
        return HG_QUOTA_STATUS_HARD;
    }
    if (thr->soft && usage >= thr->soft) {
        if (limit_out) *limit_out = thr->soft;
        return HG_QUOTA_STATUS_SOFT;
    }

    if (limit_out)
        *limit_out = 0;
    return HG_QUOTA_STATUS_OK;
}

static hg_quota_status_t hg_quota_eval_limits(const hg_quota_limits_t *limits,
                                              const hg_quota_subject_t *subject,
                                              uint64_t used_bytes,
                                              uint64_t used_files,
                                              hg_quota_violation_t *violation)
{
    if (!limits || !subject)
        return HG_QUOTA_STATUS_OK;

    hg_quota_status_t best = HG_QUOTA_STATUS_OK;
    hg_quota_violation_t local = {0};
    local.layer = subject->layer;
    hifs_safe_strcpy(local.subject, sizeof(local.subject), subject->identifier);

    uint64_t limit_hit = 0;
    hg_quota_status_t st = hg_quota_classify(used_bytes, &limits->bytes, &limit_hit);
    if (st > best) {
        best = st;
        local.metric = HG_QUOTA_METRIC_BYTES;
        local.status = st;
        local.usage = used_bytes;
        local.limit = limit_hit;
    }

    st = hg_quota_classify(used_files, &limits->files, &limit_hit);
    if (st > best) {
        best = st;
        local.metric = HG_QUOTA_METRIC_FILES;
        local.status = st;
        local.usage = used_files;
        local.limit = limit_hit;
    }

    if (best > HG_QUOTA_STATUS_OK && violation)
        *violation = local;

    return best;
}

static hg_quota_status_t hg_quota_check_identifier_locked(hg_quota_layer_t layer,
                                                          const char *identifier,
                                                          uint64_t used_bytes,
                                                          uint64_t used_files,
                                                          hg_quota_violation_t *best_violation,
                                                          hg_quota_status_t current_best)
{
    if (!identifier || !*identifier || !hg_quota_layer_valid(layer))
        return current_best;

    hg_quota_subject_t subject;
    hg_quota_subject_assign(&subject, layer, identifier);

    uint64_t key = hg_quota_hash(&subject);
    hg_quota_node_t *node = hg_quota_lookup(&g_quota_table, key, &subject);
    if (!node)
        return current_best;

    hg_quota_violation_t violation = {0};
    hg_quota_status_t status = hg_quota_eval_limits(&node->limits, &subject, used_bytes, used_files, &violation);
    if (status > current_best) {
        if (best_violation)
            *best_violation = violation;
        return status;
    }
    return current_best;
}

static bool hg_quota_compose_id(char *dst, size_t dst_sz, const char *primary, const char *secondary)
{
    if (!dst || dst_sz == 0 || !primary || !*primary)
        return false;

    if (secondary && *secondary)
        snprintf(dst, dst_sz, "%s@%s", primary, secondary);
    else
        strncpy(dst, primary, dst_sz - 1);

    dst[dst_sz - 1] = '\0';
    return true;
}

void hg_quota_init(void)
{
    if(hifs_sql_runtime_blocked()) { errno=EOPNOTSUPP; return; }
    pthread_mutex_lock(&g_quota_refresh_mutex);
    if (g_quota_initialized) {
        pthread_mutex_unlock(&g_quota_refresh_mutex);
        return;
    }
    g_quota_initialized = true;
    pthread_mutex_unlock(&g_quota_refresh_mutex);

    pthread_rwlock_wrlock(&g_quota_lock);
    if (g_quota_table.bucket_count == 0)
        (void)hg_quota_rehash(&g_quota_table, HG_QUOTA_DEFAULT_BUCKETS);
    pthread_rwlock_unlock(&g_quota_lock);

    int rc = hg_quota_refresh_from_db();
    if (rc != 0)
        hifs_warning("hg_quota: initial DB load failed rc=%d", rc);

    pthread_mutex_lock(&g_quota_refresh_mutex);
    g_quota_refresh_stop = false;
    if (!g_quota_refresh_thread_started) {
        if (pthread_create(&g_quota_refresh_thread, NULL,
                           hg_quota_refresh_main, NULL) == 0) {
            g_quota_refresh_thread_started = true;
        } else {
            hifs_warning("hg_quota: unable to start refresh thread");
        }
    }
    pthread_mutex_unlock(&g_quota_refresh_mutex);
}

void hg_quota_shutdown(void)
{
    pthread_mutex_lock(&g_quota_refresh_mutex);
    g_quota_refresh_stop = true;
    pthread_cond_broadcast(&g_quota_refresh_cond);
    bool join_thread = g_quota_refresh_thread_started;
    pthread_mutex_unlock(&g_quota_refresh_mutex);

    if (join_thread)
        pthread_join(g_quota_refresh_thread, NULL);

    pthread_mutex_lock(&g_quota_refresh_mutex);
    g_quota_refresh_thread_started = false;
    g_quota_initialized = false;
    pthread_mutex_unlock(&g_quota_refresh_mutex);

    pthread_rwlock_wrlock(&g_quota_lock);
    hg_quota_clear_table(&g_quota_table);
    pthread_rwlock_unlock(&g_quota_lock);
}

int hg_quota_set_layer(hg_quota_layer_t layer, const char *identifier, const hg_quota_limits_t *limits)
{
    if(hifs_sql_runtime_blocked()) { errno=EOPNOTSUPP; return -EOPNOTSUPP; }
    if (!hg_quota_layer_valid(layer) || !identifier || !*identifier || !limits)
        return -EINVAL;

    hg_quota_subject_t subject;
    hg_quota_subject_assign(&subject, layer, identifier);

    pthread_rwlock_wrlock(&g_quota_lock);
    int rc = hg_quota_set(&g_quota_table, &subject, limits);
    pthread_rwlock_unlock(&g_quota_lock);
    return rc;
}

int hg_quota_remove_layer(hg_quota_layer_t layer, const char *identifier)
{
    if(hifs_sql_runtime_blocked()) { errno=EOPNOTSUPP; return -EOPNOTSUPP; }
    if (!hg_quota_layer_valid(layer) || !identifier || !*identifier)
        return -EINVAL;

    hg_quota_subject_t subject;
    hg_quota_subject_assign(&subject, layer, identifier);

    pthread_rwlock_wrlock(&g_quota_lock);
    int rc = hg_quota_remove(&g_quota_table, &subject);
    pthread_rwlock_unlock(&g_quota_lock);
    return rc;
}

int hg_quota_set_user(const char *sid, const hg_quota_limits_t *limits)
{
    return hg_quota_set_layer(HG_QUOTA_LAYER_USER, sid, limits);
}

int hg_quota_set_group(const char *group_sid, const hg_quota_limits_t *limits)
{
    return hg_quota_set_layer(HG_QUOTA_LAYER_GROUP, group_sid, limits);
}

int hg_quota_set_client(const char *client_serial, const char *superblock, const hg_quota_limits_t *limits)
{
    char identifier[HG_QUOTA_ID_MAX];
    if (!hg_quota_compose_id(identifier, sizeof(identifier), client_serial, superblock))
        return -EINVAL;
    return hg_quota_set_layer(HG_QUOTA_LAYER_CLIENT_NODE, identifier, limits);
}

int hg_quota_set_client_group(const char *group_name, const hg_quota_limits_t *limits)
{
    return hg_quota_set_layer(HG_QUOTA_LAYER_CLIENT_GROUP, group_name, limits);
}

int hg_quota_set_share(const char *share_name, const hg_quota_limits_t *limits)
{
    return hg_quota_set_layer(HG_QUOTA_LAYER_SHARE, share_name, limits);
}

int hg_quota_remove_user(const char *sid)
{
    return hg_quota_remove_layer(HG_QUOTA_LAYER_USER, sid);
}

int hg_quota_remove_group(const char *group_sid)
{
    return hg_quota_remove_layer(HG_QUOTA_LAYER_GROUP, group_sid);
}

int hg_quota_remove_client(const char *client_serial, const char *superblock)
{
    char identifier[HG_QUOTA_ID_MAX];
    if (!hg_quota_compose_id(identifier, sizeof(identifier), client_serial, superblock))
        return -EINVAL;
    return hg_quota_remove_layer(HG_QUOTA_LAYER_CLIENT_NODE, identifier);
}

int hg_quota_remove_client_group(const char *group_name)
{
    return hg_quota_remove_layer(HG_QUOTA_LAYER_CLIENT_GROUP, group_name);
}

int hg_quota_remove_share(const char *share_name)
{
    return hg_quota_remove_layer(HG_QUOTA_LAYER_SHARE, share_name);
}

hg_quota_status_t hg_quota_check(const hg_quota_context_t *ctx,
                                 uint64_t used_bytes,
                                 uint64_t used_files,
                                 hg_quota_violation_t *violation)
{
    hg_quota_status_t best = HG_QUOTA_STATUS_OK;
    if (violation)
        memset(violation, 0, sizeof(*violation));

    if (!ctx)
        return best;

    pthread_rwlock_rdlock(&g_quota_lock);
    best = hg_quota_check_identifier_locked(HG_QUOTA_LAYER_USER, ctx->user_sid, used_bytes, used_files, violation, best);
    best = hg_quota_check_identifier_locked(HG_QUOTA_LAYER_GROUP, ctx->group_sid, used_bytes, used_files, violation, best);

    if (ctx->client_serial && *ctx->client_serial) {
        char identifier[HG_QUOTA_ID_MAX];
        hg_quota_compose_id(identifier, sizeof(identifier), ctx->client_serial, ctx->client_superblock);
        best = hg_quota_check_identifier_locked(HG_QUOTA_LAYER_CLIENT_NODE, identifier, used_bytes, used_files, violation, best);
    }

    best = hg_quota_check_identifier_locked(HG_QUOTA_LAYER_CLIENT_GROUP, ctx->client_group, used_bytes, used_files, violation, best);
    best = hg_quota_check_identifier_locked(HG_QUOTA_LAYER_SHARE, ctx->share_name, used_bytes, used_files, violation, best);
    pthread_rwlock_unlock(&g_quota_lock);

    if (best == HG_QUOTA_STATUS_OK && violation)
        memset(violation, 0, sizeof(*violation));

    return best;
}

const char *hg_quota_layer_name(hg_quota_layer_t layer)
{
    switch (layer) {
        case HG_QUOTA_LAYER_USER:         return "user";
        case HG_QUOTA_LAYER_GROUP:        return "group";
        case HG_QUOTA_LAYER_CLIENT_NODE:  return "client";
        case HG_QUOTA_LAYER_CLIENT_GROUP: return "client_group";
        case HG_QUOTA_LAYER_SHARE:        return "share";
        default:                          return "unknown";
    }
}

const char *hg_quota_status_name(hg_quota_status_t status)
{
    switch (status) {
        case HG_QUOTA_STATUS_OK:   return "ok";
        case HG_QUOTA_STATUS_SOFT: return "soft";
        case HG_QUOTA_STATUS_HARD: return "hard";
        case HG_QUOTA_STATUS_STOP: return "stop";
        default:                   return "unknown";
    }
}
