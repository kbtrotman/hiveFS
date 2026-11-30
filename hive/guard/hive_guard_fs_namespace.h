/* Complete ordinary namespace commands; no standalone edge deletion/overwrite. */
#pragma once
#include "hive_guard_metadata.h"
#define HG_FS_NS_CROSS_ORIGIN (HG_META_APPLICATION_CONFLICT+13u)
#define HG_FS_NS_ROOT (HG_META_APPLICATION_CONFLICT+14u)
#define HG_FS_NS_DIRECTORY_LINK (HG_META_APPLICATION_CONFLICT+15u)
#define HG_FS_NS_LINKS_EXHAUSTED (HG_META_APPLICATION_CONFLICT+16u)
#define HG_FS_NS_SOURCE_MISSING (HG_META_APPLICATION_CONFLICT+17u)
#define HG_FS_NS_CHILD_CHANGED (HG_META_APPLICATION_CONFLICT+18u)
#define HG_FS_NS_REL_EXHAUSTED (HG_META_APPLICATION_CONFLICT+19u)
#define HG_FS_NS_CYCLE (HG_META_APPLICATION_CONFLICT+20u)
#define HG_FS_NS_ROWS 7u
#define HG_FS_NS_RESULT_BYTES 64u
struct hg_fs_namespace_result {
    struct hg_fs_oid oid;uint64_t generation,source_generation,destination_generation,relationship_generation;bool changed;
};
bool hg_fs_namespace_valid(const struct RaftCmd *,uint64_t);
int hg_fs_namespace_stage(const struct RaftCmd *,struct hg_meta_txn *);
int hg_fs_namespace_result_decode(const void *,size_t,struct hg_fs_namespace_result *);
/* Preparation owns all preconditions/ancestry and constructs the full bounded plan.
 * Only the engine invokes it to apply a complete command, never caller-provided edits. */
struct hg_fs_namespace_row {bool has_before,has_after;struct hg_fs_record before,after;};
struct hg_fs_namespace_plan {size_t count;struct hg_fs_namespace_result result;struct hg_fs_namespace_row rows[HG_FS_NS_ROWS];};
int hg_fs_namespace_prepare(struct hg_meta_txn *,const struct RaftCmd *,struct hg_fs_namespace_plan *);
/* No-op progress observability seam; linked wrappers test partial staging failures. */
void hg_fs_namespace_progress(unsigned staged);
