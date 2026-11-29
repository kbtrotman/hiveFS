/* Authoritative deterministic root/volume creation, called only by committed FSM. */
#pragma once
#include "hive_guard_metadata.h"
#define HG_FS_VOLUME_RESULT_SIZE 32u
#define HG_FS_ALREADY_INITIALIZED (HG_META_APPLICATION_CONFLICT+1u)
#define HG_FS_NOT_INITIALIZED (HG_META_APPLICATION_CONFLICT+2u)
struct hg_fs_volume_result {uint64_t volume_id;struct hg_fs_oid root;};
bool hg_fs_volume_command_valid(const struct RaftFsVolumeTxn *,uint64_t cluster);
int hg_fs_volume_stage(const struct RaftCmd *,struct hg_meta_txn *);
int hg_fs_volume_result_decode(const void *,size_t,struct hg_fs_volume_result *);

/* Shared governed-namespace requirement; positive means a staged business conflict. */
int hg_fs_volume_require_initialized(struct hg_meta_txn *,uint64_t cluster);
