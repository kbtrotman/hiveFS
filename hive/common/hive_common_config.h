/* Shared, bounded JSON configuration reader. No filesystem writes. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define HIVE_CONFIG_MAX_BYTES (64u * 1024u)

enum hive_config_type {
    HIVE_CONFIG_NULL, HIVE_CONFIG_BOOL, HIVE_CONFIG_NUMBER,
    HIVE_CONFIG_STRING, HIVE_CONFIG_OBJECT, HIVE_CONFIG_ARRAY
};

struct hive_config_value {
    enum hive_config_type type;
    char *name;
    char *text;
    struct hive_config_value *children;
    struct hive_config_value *next;
};

/* The caller owns the resulting tree. Errors leave *out NULL. */
int hive_config_parse(const char *json, size_t len,
                      struct hive_config_value **out, char *error, size_t size);
int hive_config_load(const char *path, struct hive_config_value **out,
                     char *error, size_t size);
void hive_config_free(struct hive_config_value *value);
const struct hive_config_value *hive_config_get(const struct hive_config_value *obj,
                                               const char *key);
/* Accept only exact unsigned decimal integers, never floating-point values. */
int hive_config_u64(const struct hive_config_value *value, uint64_t *out);
int hive_config_parse_u64(const char *text, uint64_t *out);
struct hive_bootstrap_config;
/* Apply existing bootstrap fields atomically in memory, with width checks. */
int hive_config_bootstrap_apply(const struct hive_config_value *root,
                                 struct hive_bootstrap_config *out,
                                 char *error, size_t size);
