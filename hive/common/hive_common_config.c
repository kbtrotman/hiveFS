#include "hive_common_config.h"
#include "hive_common.h"

#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

struct parser {
    const char *json;
    size_t pos, len, nodes;
};

void hive_config_free(struct hive_config_value *v)
{
    while (v) {
        struct hive_config_value *next = v->next;
        hive_config_free(v->children);
        free(v->name);
        free(v->text);
        free(v);
        v = next;
    }
}

static void whitespace(struct parser *p)
{
    while (p->pos < p->len && strchr(" \t\r\n", p->json[p->pos]))
        ++p->pos;
}

static int hex4(struct parser *p, unsigned *out)
{
    unsigned n = 0;
    for (unsigned i = 0; i < 4; ++i) {
        if (p->pos == p->len)
            return -1;
        unsigned char c = p->json[p->pos++];
        unsigned d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return -1;
        n = n * 16 + d;
    }
    *out = n;
    return 0;
}

static char *string(struct parser *p)
{
    if (p->pos == p->len || p->json[p->pos++] != '"')
        return NULL;
    char *out = malloc(p->len - p->pos + 1);
    if (!out) return NULL;
    size_t n = 0;
    while (p->pos < p->len) {
        unsigned char c = p->json[p->pos++];
        if (c == '"') {
            out[n] = 0;
            char *smaller = realloc(out, n + 1);
            return smaller ? smaller : out;
        }
        if (c < 32) break;
        if (c == '\\') {
            if (p->pos == p->len) break;
            c = p->json[p->pos++];
            switch (c) {
            case '"': case '\\': case '/': break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            case 'u': {
                unsigned cp, low;
                if (hex4(p, &cp) != 0 || cp == 0) goto fail;
                if (cp >= 0xd800 && cp <= 0xdbff) {
                    if (p->len - p->pos < 6 || p->json[p->pos++] != '\\' ||
                        p->json[p->pos++] != 'u' || hex4(p, &low) != 0 ||
                        low < 0xdc00 || low > 0xdfff) goto fail;
                    cp = 0x10000 + ((cp - 0xd800) << 10) + low - 0xdc00;
                } else if (cp >= 0xdc00 && cp <= 0xdfff) goto fail;
                if (cp < 0x80) out[n++] = (char)cp;
                else if (cp < 0x800) {
                    out[n++] = (char)(0xc0 | (cp >> 6));
                    out[n++] = (char)(0x80 | (cp & 63));
                } else if (cp < 0x10000) {
                    out[n++] = (char)(0xe0 | (cp >> 12));
                    out[n++] = (char)(0x80 | ((cp >> 6) & 63));
                    out[n++] = (char)(0x80 | (cp & 63));
                } else {
                    out[n++] = (char)(0xf0 | (cp >> 18));
                    out[n++] = (char)(0x80 | ((cp >> 12) & 63));
                    out[n++] = (char)(0x80 | ((cp >> 6) & 63));
                    out[n++] = (char)(0x80 | (cp & 63));
                }
                continue;
            }
            default: goto fail;
            }
        } else if (c >= 0x80) {
            /* Validate raw UTF-8, including overlong encodings and surrogates. */
            unsigned cp, count, minimum;
            if (c >= 0xc2 && c <= 0xdf) { cp = c & 31; count = 1; minimum = 0x80; }
            else if (c >= 0xe0 && c <= 0xef) { cp = c & 15; count = 2; minimum = 0x800; }
            else if (c >= 0xf0 && c <= 0xf4) { cp = c & 7; count = 3; minimum = 0x10000; }
            else goto fail;
            out[n++] = (char)c;
            for (unsigned i = 0; i < count; ++i) {
                if (p->pos == p->len) goto fail;
                c = p->json[p->pos++];
                if ((c & 0xc0) != 0x80) goto fail;
                out[n++] = (char)c;
                cp = (cp << 6) | (c & 63);
            }
            if (cp < minimum || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
                goto fail;
            continue;
        }
        out[n++] = (char)c;
    }
fail:
    free(out);
    return NULL;
}

static bool digit(struct parser *p)
{
    return p->pos < p->len && p->json[p->pos] >= '0' && p->json[p->pos] <= '9';
}

static struct hive_config_value *value(struct parser *p, unsigned depth)
{
    whitespace(p);
    if (depth > 16 || ++p->nodes > 4096 || p->pos == p->len) return NULL;
    struct hive_config_value *v = calloc(1, sizeof(*v));
    if (!v) return NULL;
    char c = p->json[p->pos];
    if (c == '{' || c == '[') {
        v->type = c == '{' ? HIVE_CONFIG_OBJECT : HIVE_CONFIG_ARRAY;
        char end = c == '{' ? '}' : ']';
        ++p->pos;
        whitespace(p);
        if (p->pos < p->len && p->json[p->pos] == end) { ++p->pos; return v; }
        struct hive_config_value **tail = &v->children;
        for (;;) {
            char *key = NULL;
            if (v->type == HIVE_CONFIG_OBJECT) {
                whitespace(p);
                key = string(p);
                if (!key) goto fail;
                if (hive_config_get(v, key)) { free(key); goto fail; }
                whitespace(p);
                if (p->pos == p->len || p->json[p->pos++] != ':') {
                    free(key); goto fail;
                }
            }
            struct hive_config_value *child = value(p, depth + 1);
            if (!child) { free(key); goto fail; }
            child->name = key;
            *tail = child;
            tail = &child->next;
            whitespace(p);
            if (p->pos == p->len) goto fail;
            c = p->json[p->pos++];
            if (c == end) return v;
            if (c != ',') goto fail;
        }
    }
    if (c == '"') {
        v->type = HIVE_CONFIG_STRING;
        v->text = string(p);
        if (!v->text) goto fail;
        return v;
    }
    size_t start = p->pos;
    if (c == 't' || c == 'f' || c == 'n') {
        const char *word = c == 't' ? "true" : c == 'f' ? "false" : "null";
        size_t len = strlen(word);
        if (p->len - p->pos < len || memcmp(p->json + p->pos, word, len)) goto fail;
        p->pos += len;
        v->type = c == 'n' ? HIVE_CONFIG_NULL : HIVE_CONFIG_BOOL;
    } else {
        v->type = HIVE_CONFIG_NUMBER;
        if (c == '-') ++p->pos;
        if (!digit(p)) goto fail;
        if (p->json[p->pos++] != '0') while (digit(p)) ++p->pos;
        if (p->pos < p->len && p->json[p->pos] == '.') {
            ++p->pos;
            if (!digit(p)) goto fail;
            while (digit(p)) ++p->pos;
        }
        if (p->pos < p->len && strchr("eE", p->json[p->pos])) {
            ++p->pos;
            if (p->pos < p->len && strchr("+-", p->json[p->pos])) ++p->pos;
            if (!digit(p)) goto fail;
            while (digit(p)) ++p->pos;
        }
    }
    v->text = strndup(p->json + start, p->pos - start);
    if (!v->text) goto fail;
    return v;
fail:
    hive_config_free(v);
    return NULL;
}

int hive_config_parse(const char *json, size_t len, struct hive_config_value **out,
                      char *error, size_t size)
{
    if (!out) return -1;
    *out = NULL;
    if (!json || len > HIVE_CONFIG_MAX_BYTES || memchr(json, 0, len)) {
        snprintf(error, size, "configuration exceeds size limit or contains NUL bytes");
        return -1;
    }
    struct parser p = {.json = json, .len = len};
    struct hive_config_value *v = value(&p, 0);
    whitespace(&p);
    if (!v || p.pos != len) {
        hive_config_free(v);
        snprintf(error, size, "invalid JSON, duplicate key, or parser limit near byte %zu", p.pos);
        return -1;
    }
    *out = v;
    return 0;
}

int hive_config_load(const char *path, struct hive_config_value **out,
                     char *error, size_t size)
{
    *out = NULL;
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(error, size, "cannot read configuration %s: %s", path, strerror(errno));
        return -1;
    }
    char *buf = malloc(HIVE_CONFIG_MAX_BYTES + 1u);
    if (!buf) { fclose(f); snprintf(error, size, "out of memory reading configuration"); return -1; }
    size_t n = fread(buf, 1, HIVE_CONFIG_MAX_BYTES + 1u, f);
    int rc;
    if (ferror(f)) {
        snprintf(error, size, "error reading configuration %s", path);
        rc = -1;
    } else rc = hive_config_parse(buf, n, out, error, size);
    free(buf);
    fclose(f);
    return rc;
}

const struct hive_config_value *hive_config_get(const struct hive_config_value *obj,
                                               const char *key)
{
    if (!obj || obj->type != HIVE_CONFIG_OBJECT) return NULL;
    for (const struct hive_config_value *v = obj->children; v; v = v->next)
        if (!strcmp(v->name, key)) return v;
    return NULL;
}

int hive_config_parse_u64(const char *text, uint64_t *out)
{
    if (!text || !*text || !out) return -1;
    uint64_t n = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        if (*p < '0' || *p > '9' || n > (UINT64_MAX - (*p - '0')) / 10) return -1;
        n = n * 10 + *p - '0';
    }
    *out = n;
    return 0;
}

int hive_config_u64(const struct hive_config_value *v, uint64_t *out)
{
    return v && v->type == HIVE_CONFIG_NUMBER ? hive_config_parse_u64(v->text, out) : -1;
}

int hive_config_bootstrap_apply(const struct hive_config_value *root,
                                 struct hive_bootstrap_config *out,
                                 char *error, size_t size)
{
    if (!root || root->type != HIVE_CONFIG_OBJECT) {
        snprintf(error, size, "bootstrap configuration must be a JSON object");
        return -1;
    }
    struct hive_bootstrap_config cfg = *out;
    const struct hive_config_value *v;
    uint64_t n;
    const char *bad = NULL;
#define NUMBER(key, member, maximum) do { \
    v = hive_config_get(root, key); \
    if (v && v->type != HIVE_CONFIG_NULL) { \
        if (hive_config_u64(v, &n) || n > (maximum)) { bad = key; goto fail; } \
        cfg.member = n; \
    } \
} while (0)
#define STRING(key, member) do { \
    v = hive_config_get(root, key); \
    if (v && v->type != HIVE_CONFIG_NULL) { \
        if (v->type != HIVE_CONFIG_STRING || strlen(v->text) >= sizeof(cfg.member)) { bad = key; goto fail; } \
        memcpy(cfg.member, v->text, strlen(v->text) + 1); \
    } \
} while (0)
    NUMBER("node_id", storage_node_id, UINT32_MAX);
    const struct hive_config_value *alias = hive_config_get(root, "node_id");
    v = hive_config_get(root, "storage_node_id");
    if (alias && alias->type != HIVE_CONFIG_NULL && v && v->type != HIVE_CONFIG_NULL &&
        (hive_config_u64(v, &n) || n != cfg.storage_node_id)) {
        bad = "node_id/storage_node_id conflict"; goto fail;
    }
    NUMBER("storage_node_id", storage_node_id, UINT32_MAX);
    NUMBER("cluster_id", cluster_id, UINT64_MAX);
    NUMBER("min_nodes_req", min_nodes_req, UINT64_MAX);
    NUMBER("storage_node_guard_port", storage_node_guard_port, UINT16_MAX);
    NUMBER("storage_node_stripe_port", storage_node_stripe_port, UINT16_MAX);
    NUMBER("storage_node_last_heartbeat", storage_node_last_heartbeat, UINT64_MAX);
    NUMBER("storage_node_fenced", storage_node_fenced, UINT8_MAX);
    NUMBER("storage_node_hive_version", storage_node_hive_version, UINT32_MAX);
    NUMBER("storage_node_hive_patch_level", storage_node_hive_patch_level, UINT32_MAX);
    NUMBER("storage_node_last_maintenance", storage_node_last_maintenance, UINT64_MAX);
    NUMBER("storage_node_maintenance_started_at", storage_node_maintenance_started_at, UINT64_MAX);
    NUMBER("storage_node_maintenance_ended_at", storage_node_maintenance_ended_at, UINT64_MAX);
    NUMBER("storage_node_date_added_to_cluster", storage_node_date_added_to_cluster, UINT64_MAX);
    NUMBER("storage_node_storage_capacity_bytes", storage_node_storage_capacity_bytes, UINT64_MAX);
    NUMBER("storage_node_storage_used_bytes", storage_node_storage_used_bytes, UINT64_MAX);
    NUMBER("storage_node_storage_reserved_bytes", storage_node_storage_reserved_bytes, UINT64_MAX);
    NUMBER("storage_node_storage_overhead_bytes", storage_node_storage_overhead_bytes, UINT64_MAX);
    NUMBER("storage_node_client_connect_timeout_ms", storage_node_client_connect_timeout_ms, UINT32_MAX);
    NUMBER("storage_node_storage_node_connect_timeout_ms", storage_node_storage_node_connect_timeout_ms, UINT32_MAX);
    NUMBER("stage_of_config", stage_of_config, UINT32_MAX);
    NUMBER("num_of_attempts_this_stage", num_attempts_this_stage, UINT32_MAX);
    STRING("job_id", job_id);
    STRING("cluster_state", cluster_state);
    STRING("database_state", database_state);
    STRING("kv_state", kv_state);
    STRING("cont1_state", cont1_state);
    STRING("cont2_state", cont2_state);
    STRING("bootstrap_token", bootstrap_token);
    STRING("first_boot_ts", first_boot_ts);
    STRING("storage_node_name", storage_node_name);
    STRING("storage_node_address", storage_node_address);
    STRING("storage_node_uid", storage_node_uid);
    STRING("storage_node_cduid", storage_node_cduid);
    STRING("storage_node_serial", storage_node_serial);
    STRING("storage_node_maintenance_reason", storage_node_maintenance_reason);
#undef NUMBER
#undef STRING
    v = hive_config_get(root, "ready_4_web_conf");
    if (v && v->type != HIVE_CONFIG_NULL) {
        if (v->type == HIVE_CONFIG_BOOL) cfg.ready_for_web_conf = !strcmp(v->text, "true");
        else if (hive_config_u64(v, &n) == 0) cfg.ready_for_web_conf = n != 0;
        else if (v->type == HIVE_CONFIG_STRING) {
            const char *s = v->text;
            if (!strcasecmp(s, "yes") || !strcasecmp(s, "true") || !strcasecmp(s, "ready") || !strcmp(s, "1")) cfg.ready_for_web_conf = true;
            else if (!strcasecmp(s, "no") || !strcasecmp(s, "false") || !strcasecmp(s, "null") || !strcmp(s, "0") || !*s) cfg.ready_for_web_conf = false;
            else { bad = "ready_4_web_conf"; goto fail; }
        } else { bad = "ready_4_web_conf"; goto fail; }
    }
    *out = cfg;
    return 0;
fail:
    snprintf(error, size, "invalid or out-of-range bootstrap field %s", bad);
    return -1;
}
