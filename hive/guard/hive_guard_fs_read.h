/* Typed metadata reads; execute requires the caller's committed read barrier.
 * No SQL, physical placement, raw key API, namespace mutation or session state. */
#pragma once
#include "hive_guard_fs_codec.h"
#define HG_FS_READ_ENTRIES 8u
#define HG_FS_READ_ENTRY_JSON 640u
#define HG_FS_READ_PAGE_JSON 2048u
#define HG_FS_READ_CURSOR_MAX 361u
#define HG_FS_READ_RESPONSE 4096u
enum hg_fs_read_kind {HG_FS_READ_OBJECT=1,HG_FS_READ_VOLUME,HG_FS_READ_ANCHOR,HG_FS_READ_CHILD,HG_FS_READ_PAGE,HG_FS_READ_LINK};
struct hg_fs_read_request {
    enum hg_fs_read_kind kind;uint64_t cluster_id,volume_id;struct hg_fs_oid oid;
    uint8_t context[32]; /* server-supplied existing group/store incarnation digest */
    struct hg_fs_name name;unsigned limit,byte_limit;bool extended;
    size_t cursor_length;uint8_t cursor[HG_FS_READ_CURSOR_MAX];
};
struct hg_fs_basic_entry {struct hg_fs_name name;struct hg_fs_oid child;uint8_t type;};
struct hg_fs_read_result {
    struct hg_fs_record record; /* object, volume, anchor, or child inode */
    struct hg_fs_entry dentry; /* child lookup only */
    uint64_t generation;size_t count,entries_bytes;bool more;
    struct hg_fs_basic_entry entries[HG_FS_READ_ENTRIES];
    size_t cursor_length;uint8_t cursor[HG_FS_READ_CURSOR_MAX];
};
int hg_fs_read_validate(const struct hg_fs_read_request *);
/* One short-lived consistent snapshot of the existing managed database. No
 * lock/snapshot outlives the operation. Errors publish no partial result. */
int hg_fs_read_execute(const struct hg_fs_read_request *,struct hg_fs_read_result *);
/* Exact basic-entry JSON used both by byte accounting and administrative output. */
int hg_fs_read_entry_json(const struct hg_fs_basic_entry *,char *,size_t);
