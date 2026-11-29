/* Deterministic creation and permitted attrs; no namespace rewrite/runtime content. */
#pragma once
#include "hive_guard_metadata.h"
#define HG_FS_ORIGIN_MISSING (HG_META_APPLICATION_CONFLICT+3u)
#define HG_FS_PARENT_MISSING (HG_META_APPLICATION_CONFLICT+4u)
#define HG_FS_PARENT_NOT_DIRECTORY (HG_META_APPLICATION_CONFLICT+5u)
#define HG_FS_PARENT_STALE (HG_META_APPLICATION_CONFLICT+6u)
#define HG_FS_GENERATION_EXHAUSTED (HG_META_APPLICATION_CONFLICT+7u)
#define HG_FS_SUBDIRECTORIES_EXHAUSTED (HG_META_APPLICATION_CONFLICT+8u)
#define HG_FS_NAME_EXISTS (HG_META_APPLICATION_CONFLICT+9u)
#define HG_FS_OBJECT_RESULT_SIZE 32u
struct hg_fs_object_result {struct hg_fs_oid oid;uint64_t parent_generation;};
bool hg_fs_create_command_valid(const struct RaftFsCreateTxn *,uint64_t cluster);
int hg_fs_create_stage(const struct RaftCmd *,struct hg_meta_txn *);
int hg_fs_object_result_decode(const void *,size_t,struct hg_fs_object_result *);

#define HG_FS_TARGET_MISSING (HG_META_APPLICATION_CONFLICT+10u)
#define HG_FS_TARGET_STALE (HG_META_APPLICATION_CONFLICT+11u)
#define HG_FS_ATTRIBUTE_MODE (HG_META_APPLICATION_CONFLICT+12u)
struct hg_fs_attr_result {struct hg_fs_oid oid;uint64_t generation;bool changed;};
bool hg_fs_special_command_valid(const struct RaftFsSpecialTxn *,uint64_t);
bool hg_fs_attr_command_valid(const struct RaftFsAttrTxn *,uint64_t);
int hg_fs_attr_stage(const struct RaftFsAttrTxn *,struct hg_meta_txn *);
int hg_fs_attr_result_decode(const void *,size_t,struct hg_fs_attr_result *);
