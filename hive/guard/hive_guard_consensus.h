/* Real libraft adapter. All Raft object access belongs to its loop thread. */
#pragma once
#include "hive_guard_config.h"
#include "hive_guard_cluster.h"
#include "hive_guard_txn.h"
#include "hive_guard_raft.h"
struct hg_consensus_status {
    bool ready, leader;
    uint64_t stored, committed, applied, term, leader_id, application_failures;
    uint64_t snapshot_index,snapshot_term;
    unsigned voters, quorum;
    char leader_address[HG_CONFIG_ADDRESS_SIZE];
    struct hg_meta_position metadata;
};
int hg_consensus_start(const struct hg_runtime_config *cfg, const struct hg_cluster_bootstrap *bootstrap);
void hg_consensus_stop(void);
int hg_consensus_submit(const struct RaftCmd *cmd, struct hg_meta_result *result, uint64_t *index);
int hg_consensus_read_setting(const char *key, char value[HG_CLUSTER_SETTING_VALUE_MAX]);
int hg_consensus_read_local_setting(const char *key, char value[HG_CLUSTER_SETTING_VALUE_MAX]);
int hg_consensus_checkpoint(uint64_t *index);
void hg_consensus_status(struct hg_consensus_status *out);
int hg_development_run(const struct hg_runtime_config *cfg);
/* Observability seam, not a fault switch. Test binaries wrap it at link time. */
void hg_consensus_event(const char *phase, uint64_t index, uint64_t stored,
                        uint64_t committed, uint64_t applied);
