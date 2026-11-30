/* Portable foundational filesystem records. Decoded C structs are never a wire ABI.
 * This module does not open stores, apply transactions or authorize operations. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HG_FS_SCHEMA 1u
#define HG_FS_ROOT_INODE UINT64_C(11)
#define HG_FS_NAME_MAX 255u
#define HG_FS_OID_BYTES 16u
#define HG_FS_KEY_HEADER 7u
#define HG_FS_VALUE_HEADER 16u
#define HG_FS_MAX_KEY 295u
#define HG_FS_TARGET_MAX 4095u
#define HG_FS_MAX_VALUE (119u + HG_FS_TARGET_MAX)
/* Active is the unchanged HGFR v1 representation; retained uses HGFR v2. */
enum hg_fs_lifecycle { HG_FS_ACTIVE=0, HG_FS_RETAINED=1 };
#define HG_FS_PARENT_PREFIX (HG_FS_KEY_HEADER + HG_FS_OID_BYTES)

enum hg_fs_kind {
    HG_FS_VOLUME = 1, HG_FS_INODE = 2, HG_FS_DENTRY = 3,
    HG_FS_ALIAS = 4, HG_FS_ANCHOR = 5
};
/* Explicit types; regular/directory bytes stay unchanged. Special types have
 * bounded type-specific payloads and never imply runtime access or CAS content. */
enum hg_fs_type { HG_FS_REGULAR = 1, HG_FS_DIRECTORY = 2, HG_FS_SYMLINK = 3, HG_FS_FIFO = 4, HG_FS_CHARACTER = 5, HG_FS_BLOCK = 6 };
enum hg_fs_content { HG_FS_CONTENT_NONE = 0, HG_FS_CONTENT_EMPTY = 1, HG_FS_CONTENT_INLINE_TARGET = 2 };
struct hg_fs_oid { uint64_t origin_volume_id, inode_id; };
struct hg_fs_name { uint16_t length; uint8_t bytes[HG_FS_NAME_MAX]; };
struct hg_fs_time { int64_t seconds; uint32_t nanoseconds; };
struct hg_fs_volume {
    uint64_t volume_id;
    struct hg_fs_oid root;
    uint64_t generation;
};
struct hg_fs_inode {
    struct hg_fs_oid oid;
    uint8_t type, content, lifecycle;
    bool has_parent;
    struct hg_fs_oid parent;
    uint32_t mode, uid, gid; /* mode contains permission/special bits only (07777) */
    uint64_t generation, size, ordinary_links, subdirectories;
    struct hg_fs_time atime, mtime, ctime;
    uint16_t target_length; uint8_t target[HG_FS_TARGET_MAX];
    uint32_t device_major, device_minor;
};
struct hg_fs_entry {
    struct hg_fs_oid parent, child;
    uint8_t child_type;
    uint64_t generation;
    struct hg_fs_name name;
};
struct hg_fs_anchor {
    uint64_t cluster_id;
    struct hg_fs_oid root;
    uint64_t generation;
};
struct hg_fs_key {
    enum hg_fs_kind kind;
    union {
        uint64_t volume_id, cluster_id;
        struct hg_fs_oid inode;
        struct { struct hg_fs_oid parent; struct hg_fs_name name; } dentry;
        struct { struct hg_fs_oid child, parent; struct hg_fs_name name; } alias;
    } u;
};
struct hg_fs_record {
    enum hg_fs_kind kind;
    union {
        struct hg_fs_volume volume;
        struct hg_fs_inode inode;
        struct hg_fs_entry entry; /* DENTRY and ordinary ALIAS */
        struct hg_fs_anchor anchor;
    } u;
};

bool hg_fs_type_valid(uint8_t);
int hg_fs_target_validate(const uint8_t *,size_t);
bool hg_fs_oid_valid(struct hg_fs_oid);
bool hg_fs_oid_equal(struct hg_fs_oid, struct hg_fs_oid);
int hg_fs_name_validate(const struct hg_fs_name *);
int hg_fs_key_validate(const struct hg_fs_key *);
int hg_fs_record_validate(const struct hg_fs_record *);
/* Errors leave output bytes, lengths and decoded objects unchanged. All caller
 * pointers must be valid; output buffers/length pointers must not overlap. */
int hg_fs_oid_encode(struct hg_fs_oid, void *out, size_t capacity);
int hg_fs_oid_decode(const void *bytes, size_t length, struct hg_fs_oid *out);
int hg_fs_key_encode(const struct hg_fs_key *, void *out, size_t capacity, size_t *written);
int hg_fs_key_decode(const void *, size_t length, struct hg_fs_key *out);
/* DENTRY: parent prefix. ALIAS: child prefix. The result is a scan prefix,
 * not a complete key; append the remaining fields through key_encode. */
int hg_fs_prefix_encode(enum hg_fs_kind, struct hg_fs_oid, void *out,
                        size_t capacity, size_t *written);
int hg_fs_record_encode(const struct hg_fs_record *, void *key, size_t key_capacity,
                        size_t *key_length, void *value, size_t value_capacity,
                        size_t *value_length);
/* Validates both encodings and their duplicated identities/names. No partial
 * publication, graph reads or mutation. Graph validation belongs to S1-2B. */
int hg_fs_record_decode(const void *key, size_t key_length, const void *value,
                        size_t value_length, struct hg_fs_record *out);
