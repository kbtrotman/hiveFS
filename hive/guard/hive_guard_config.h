/* Immutable startup configuration. Does not open or initialize data stores. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define HG_CONFIG_MAX_MEMBERS 64u
#define HG_CONFIG_PATH_SIZE 256u
#define HG_CONFIG_ADDRESS_SIZE 64u

enum hg_operating_mode { HG_MODE_PRODUCTION, HG_MODE_DEVELOPMENT, HG_MODE_CLUSTER_TEST };
enum hg_config_action { HG_CONFIG_RUN, HG_CONFIG_CHECK, HG_CONFIG_HELP, HG_CONFIG_PREPARE_CLUSTER };

struct hg_storage_member_config {
    uint32_t id;
    char address[HG_CONFIG_ADDRESS_SIZE];
    uint16_t guard_port, stripe_port;
    uint64_t capacity_bytes;
};

struct hg_raft_member_config {
    uint64_t id;
    char address[HG_CONFIG_ADDRESS_SIZE]; /* Numeric IPv4:port for current transport. */
    bool voter;
};

struct hg_runtime_config {
    enum hg_operating_mode mode;
    enum hg_config_action action;
    uint64_t cluster_id;
    uint32_t node_id;
    uint32_t min_nodes_req;
    struct hg_storage_member_config storage[HG_CONFIG_MAX_MEMBERS];
    struct hg_raft_member_config raft[HG_CONFIG_MAX_MEMBERS];
    size_t storage_count, raft_count;
    char config_path[HG_CONFIG_PATH_SIZE];
    char data_dir[HG_CONFIG_PATH_SIZE];
    char kv_dir[HG_CONFIG_PATH_SIZE], raft_dir[HG_CONFIG_PATH_SIZE];
    char wbl_dir[HG_CONFIG_PATH_SIZE], mcl_dir[HG_CONFIG_PATH_SIZE];
    char snapshot_dir[HG_CONFIG_PATH_SIZE], log_dir[HG_CONFIG_PATH_SIZE];
    char guard_socket[HG_CONFIG_PATH_SIZE];
    char listen_address[HG_CONFIG_ADDRESS_SIZE];
    uint16_t listen_port;
    uint32_t idle_timeout_ms;
    char cluster_manifest[HG_CONFIG_PATH_SIZE];
    char raft_bind_address[HG_CONFIG_ADDRESS_SIZE];
    uint32_t raft_request_timeout_ms;
    bool initialize;
    bool allow_development_storage;
    bool metadata_sync_wal;
};

/* All configuration loading is read-only. No defaults create identities. */
int hg_runtime_config_resolve(int argc, char *const argv[], struct hg_runtime_config *out,
                              char *error, size_t size);
int hg_runtime_config_validate(const struct hg_runtime_config *cfg, char *error, size_t size);
const char *hg_mode_name(enum hg_operating_mode mode);
void hg_runtime_config_print(const struct hg_runtime_config *cfg, FILE *stream);
void hg_runtime_config_usage(FILE *stream);
/* Install once after validation. Subsystems never resolve environment themselves. */
int hg_runtime_config_install(const struct hg_runtime_config *cfg);
const struct hg_runtime_config *hg_runtime_config_get(void);
