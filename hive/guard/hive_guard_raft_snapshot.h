/* Real libraft checkpoint lifecycle. Filesystem snapshots and SQL join artifacts
 * are separate, unsupported data-model/control-plane features. */
#pragma once
#include "hive_guard_snapshot_store.h"
#include "hive_guard_config.h"
#include <raft.h>
void hg_raft_snapshot_init(struct raft *raft,struct raft_io *io,const struct hg_runtime_config *cfg,const uint8_t group[32]);
int hg_raft_snapshot_capture(struct raft_fsm *,struct raft_buffer **,unsigned *);
int hg_raft_snapshot_restore(struct raft_fsm *,struct raft_buffer *);
int hg_raft_snapshot_loaded(const struct raft_snapshot *,struct hg_meta_position durable);
bool hg_raft_snapshot_covers(const struct raft_snapshot *,struct hg_meta_position position);
bool hg_raft_snapshot_membership(const struct raft_configuration *,uint64_t configuration_index);
void hg_raft_snapshot_started(void);
void hg_raft_snapshot_request(void);
