/* Complete committed-state validation, never an ordinary lookup/update path. */
#pragma once
#include "hive_guard_snapshot_store.h"
struct hg_fs_graph_info {
    bool initialized;
    size_t volumes, inodes, dentries, aliases;
};
/* Ordered, individually classified complete HGFS graph/allocation authorities;
 * other classified authoritative records may also be present. Pure: no DB,
 * mutation, repair, allocation or I/O. O(N log N) work, O(N) bounded workspace.
 * Stage 0 empty namespace is valid; any HGFS record requires the complete graph. */
int hg_fs_graph_validate(const struct hg_snapshot_record *,size_t,uint64_t cluster,
                         struct hg_fs_graph_info *);
