/* One explicit genesis manifest shared by every member of a cluster-test group. */
#pragma once
#include "hive_guard_config.h"
struct hg_cluster_bootstrap { uint64_t seed; uint8_t digest[32]; };
int hg_cluster_prepare(const struct hg_runtime_config *cfg);
int hg_cluster_load(const struct hg_runtime_config *cfg, struct hg_cluster_bootstrap *out);
const struct hg_storage_member_config *hg_storage_self(const struct hg_runtime_config *cfg);
const struct hg_raft_member_config *hg_raft_self(const struct hg_runtime_config *cfg);
int hg_cluster_install_genesis(const struct hg_runtime_config *cfg, const struct hg_cluster_bootstrap *bootstrap);
