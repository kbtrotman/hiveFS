#include "hive_guard_raft_codec.h"
#include "hive_guard_raft.h"

#include <endian.h>

/* Pin the v1 arrays independently of compiler structure layout. */
_Static_assert(HIFS_BLOCK_HASH_SIZE == 32 && HIFS_STRIPE_ID_SIZE == 32, "v1 hash widths");
_Static_assert(HIFS_HASH_ALGO_NONE == 0 && HIFS_HASH_ALGO_SHA256 == 1 && HIFS_HASH_ALGO_SIPHASH == 2 &&
    HIFS_STRIPE_ID_ALGO_NONE == 0 && HIFS_STRIPE_ID_ALGO_SHA256 == 1 && HIFS_STRIPE_ID_ALGO_SIPHASH == 2,
    "v1 preserves existing algorithm identifiers");
_Static_assert(HIFS_EC_STRIPES == 6 && HIFS_INODE_TSIZE == 4, "v1 array counts");
_Static_assert(HIFS_MAX_BLOCK_HASHES == 128 && HIFS_MAX_NAME_SIZE == 256, "v1 inode fields");
_Static_assert(HG_CLUSTER_SETTING_KEY_MAX == 64 && HG_CLUSTER_SETTING_VALUE_MAX == 256 &&
    HG_CLUSTER_CERT_LABEL_MAX == 64 && HG_CLUSTER_AUDIT_MSG_MAX == 256 &&
    HG_SESSION_USER_MAX == 64 && HG_SESSION_TOKEN_MAX == 256 && HG_SESSION_CONTEXT_MAX == 256 &&
    HG_LEASE_KEY_MAX == 192 && HG_CACHE_TAG_MAX == 128 && HG_TOKEN_VALUE_MAX == 64,
    "changing v1 text bounds requires a protocol review");
_Static_assert(GUARD_CLUSTER_NAME_LEN == 128 && GUARD_CLUSTER_DESC_LEN == 512 &&
    GUARD_SOCK_STATE_LEN == 32 && GUARD_SOCK_TOKEN_LEN == 43 && GUARD_SOCK_TS_LEN == 128 &&
    GUARD_SOCK_STATUS_LEN == 64 && GUARD_SOCK_MSG_LEN == 256 && GUARD_SOCK_PUBKEY_LEN == 4096 &&
    GUARD_SOCK_UID_LEN == 128, "v1 join bounds");
_Static_assert(HIVE_GUARD_BOOTSTRAP_TOKEN_LEN == 44 && HIVE_GUARD_TOKEN_TS_LEN == 32 &&
    HIVE_GUARD_UUID_STR_LEN == 37 && HIVE_GUARD_TOKEN_TYPE_LEN == 32 &&
    HIVE_GUARD_UID_LEN == 128 && HIVE_USER_ID_LEN == 15, "v1 token bounds");
_Static_assert(sizeof(((struct hive_storage_node *)0)->name) == 100 &&
    sizeof(((struct hive_storage_node *)0)->address) == 64 &&
    sizeof(((struct hive_storage_node *)0)->uid) == 128 &&
    sizeof(((struct hive_storage_node *)0)->serial) == 100 &&
    sizeof(((struct hive_storage_node *)0)->maintenance_reason) == 256, "v1 storage text bounds");
#define HG_RAFT_OPCODE(name, number) _Static_assert((number) > 0 && (number) <= UINT8_MAX, "native opcode range");
#include "hive_guard_raft_opcodes.def"
#undef HG_RAFT_OPCODE

const char *hg_raft_opcode_name(uint16_t opcode)
{
    /* Duplicate values in the registry are a compile error, not a runtime guess. */
    switch (opcode) {
#define HG_RAFT_OPCODE(name, number) case HG_OP_##name: return "HG_OP_" #name;
#include "hive_guard_raft_opcodes.def"
#undef HG_RAFT_OPCODE
    default: return NULL;
    }
}

struct cursor {
    uint8_t *bytes;
    size_t pos, length;
    bool encode;
};

static int integer(struct cursor *c, uint64_t *value, unsigned width)
{
    if (c->pos > c->length || width > c->length - c->pos) return -EMSGSIZE;
    uint64_t n = *value;
    if (c->encode) {
        for (unsigned i = 0; i < width; ++i)
            c->bytes[c->pos + i] = (uint8_t)(n >> (8 * (width - 1 - i)));
    } else {
        n = 0;
        for (unsigned i = 0; i < width; ++i) n = (n << 8) | c->bytes[c->pos + i];
        *value = n;
    }
    c->pos += width;
    return 0;
}

/* Copy scalar representations into correctly typed temporaries. Only the scalar
 * value is encoded; offsets, padding and host byte order never enter the wire. */
static int scalar(struct cursor *c, void *field, unsigned width, bool little)
{
    uint64_t n = 0;
    if (c->encode) {
        switch (width) {
        case 1: { uint8_t v; memcpy(&v, field, 1); n = v; break; }
        case 2: { uint16_t v; memcpy(&v, field, 2); n = little ? le16toh(v) : v; break; }
        case 4: { uint32_t v; memcpy(&v, field, 4); n = little ? le32toh(v) : v; break; }
        case 8: { uint64_t v; memcpy(&v, field, 8); n = little ? le64toh(v) : v; break; }
        default: return -EINVAL;
        }
    }
    int rc = integer(c, &n, width);
    if (rc || c->encode) return rc;
    switch (width) {
    case 1: { uint8_t v = (uint8_t)n; memcpy(field, &v, 1); break; }
    case 2: { uint16_t v = little ? htole16((uint16_t)n) : (uint16_t)n; memcpy(field, &v, 2); break; }
    case 4: { uint32_t v = little ? htole32((uint32_t)n) : (uint32_t)n; memcpy(field, &v, 4); break; }
    case 8: { uint64_t v = little ? htole64(n) : n; memcpy(field, &v, 8); break; }
    default: return -EINVAL;
    }
    return 0;
}

static int blob(struct cursor *c, void *field, size_t length)
{
    if (length > c->length - c->pos) return -EMSGSIZE;
    if (c->encode) memcpy(c->bytes + c->pos, field, length);
    else memcpy(field, c->bytes + c->pos, length);
    c->pos += length;
    return 0;
}

static int text(struct cursor *c, char *field, size_t capacity)
{
    uint64_t n = c->encode ? strnlen(field, capacity) : 0;
    if (n >= capacity || n > UINT16_MAX) return -EINVAL;
    int rc = integer(c, &n, 2);
    if (rc) return rc;
    if (n >= capacity) return -EBADMSG;
    if (!c->encode) {
        if (n > c->length - c->pos) return -EMSGSIZE;
        if (memchr(c->bytes + c->pos, 0, (size_t)n)) return -EBADMSG;
    }
    rc = blob(c, field, (size_t)n);
    if (!rc && !c->encode) field[n] = 0;
    return rc;
}

static int name(struct cursor *c, char *field, uint32_t *length, size_t capacity)
{
    uint32_t native_length;
    memcpy(&native_length, length, 4);
    uint64_t n = c->encode ? native_length : 0;
    int rc = integer(c, &n, 4);
    if (rc) return rc;
    if (!n || n > capacity) return -EBADMSG;
    const uint8_t *bytes = c->encode ? (uint8_t *)field : c->bytes + c->pos;
    if (!c->encode && n > c->length - c->pos) return -EMSGSIZE;
    if (memchr(bytes, 0, (size_t)n) || memchr(bytes, '/', (size_t)n)) return -EBADMSG;
    rc = blob(c, field, (size_t)n);
    if (!rc && !c->encode) {
        native_length = (uint32_t)n;
        memcpy(length, &native_length, 4);
    }
    return rc;
}

#define TRY(expr) do { int status = (expr); if (status) return status; } while (0)
#define SCALAR(x, width, little) do { \
    _Static_assert(sizeof(x) == (width), "native field width changed; review protocol schema"); \
    TRY(scalar(c, &(x), (width), (little))); \
} while (0)
#define U8(x) SCALAR(x, 1, false)
#define U16(x) SCALAR(x, 2, false)
#define U32(x) SCALAR(x, 4, false)
#define U64(x) SCALAR(x, 8, false)
#define L16(x) SCALAR(x, 2, true)
#define L32(x) SCALAR(x, 4, true)
#define L64(x) SCALAR(x, 8, true)
#define TEXT(x) TRY(text(c, (x), sizeof(x)))
#define BYTES(x, n) do { _Static_assert(sizeof(x) == (n), "v1 byte array width"); TRY(blob(c, (x), (n))); } while (0)

static int inode(struct cursor *c, struct hifs_inode_wire *i)
{
    L32(i->i_generational_epoch); L32(i->i_msg_flags); U8(i->i_version); U8(i->i_flags);
    L32(i->i_mode); L64(i->i_ino); L16(i->i_uid); L16(i->i_gid); L16(i->i_hrd_lnk);
    L32(i->i_atime); L32(i->i_mtime); L32(i->i_ctime); L64(i->i_size);
    BYTES(i->i_name, 256);
    for (unsigned j = 0; j < 4; ++j) {
        L32(i->extents[j].block_start); L32(i->extents[j].block_count);
    }
    L32(i->i_blocks); L32(i->i_bytes); U8(i->i_links);
    for (unsigned j = 0; j < 128; ++j) {
        struct hifs_block_fingerprint_wire *f = &i->i_block_fingerprints[j];
        L32(f->block_no); BYTES(f->hash, 32); U8(f->hash_algo);
        if (f->hash_algo > HIFS_HASH_ALGO_SIPHASH) return -EOPNOTSUPP;
    }
    L16(i->i_hash_count); L16(i->i_hash_head);
    if (le16toh(i->i_hash_count) > 128 || le16toh(i->i_hash_head) >= 128) return -EINVAL;
    return 0;
}

static int node_management(struct cursor *c, struct RaftClusterNodeMgmtCmd *m)
{
    U64(m->cluster_id); U64(m->node_id); U64(m->timestamp_ns);
    U64(m->arg0); U64(m->arg1); U32(m->flags);
    return 0;
}

static int cluster_management(struct cursor *c, struct RaftClusterMgmtCmd *m)
{
    U64(m->cluster_id); U64(m->timestamp_ns); U64(m->arg0); U64(m->arg1); U32(m->flags);
    return 0;
}

static int storage_node(struct cursor *c, struct hive_storage_node *n)
{
    U32(n->id); TEXT(n->name); TEXT(n->address); TEXT(n->uid); TEXT(n->serial);
    U16(n->guard_port); U16(n->stripe_port); U64(n->last_heartbeat);
    U8(n->online); U8(n->fenced); U32(n->hive_version); U32(n->hive_patch_level);
    U64(n->last_maintenance); TEXT(n->maintenance_reason); U64(n->maintenance_started_at);
    U64(n->maintenance_ended_at); U64(n->date_added_to_cluster); U64(n->storage_capacity_bytes);
    U64(n->storage_used_bytes); U64(n->storage_reserved_bytes); U64(n->storage_overhead_bytes);
    U32(n->client_connect_timeout_ms); U32(n->storage_node_connect_timeout_ms);
    if (n->online > 1 || n->fenced > 1) return -EINVAL;
    return 0;
}

static int token_metadata(struct cursor *c, struct hive_guard_token_metadata *m)
{
    U64(m->cluster_id);
    uint64_t has_id = c->encode ? m->has_cluster_id : 0;
    TRY(integer(c, &has_id, 1));
    if (has_id > 1) return -EINVAL;
    if (!c->encode) m->has_cluster_id = has_id != 0;
    TEXT(m->bootstrap_token); TEXT(m->first_boot_ts); TEXT(m->tid); TEXT(m->token_type);
    TEXT(m->host_uuid); TEXT(m->host_mid); TEXT(m->issued_at); TEXT(m->expires_at);
    TEXT(m->approved_at); TEXT(m->approved_by);
    return 0;
}

/* Schema order is protocol order, independent of C member offsets. Reserved
 * native fields and all compiler padding are omitted and decode to zero. */
static bool ns_oid(struct hg_fs_oid a){return a.origin_volume_id && a.inode_id>=HG_FS_ROOT_INODE;}
static bool ns_expect(uint8_t flags,unsigned bit,uint64_t n){return flags & bit?n!=0:n==0;}
static bool ns_name(const struct hg_fs_name *n)
{return n->length && n->length<=HG_FS_NAME_MAX && !memchr(n->bytes,0,n->length) && !memchr(n->bytes,'/',n->length) &&
 !(n->bytes[0]=='.' && (n->length==1 || (n->length==2 && n->bytes[1]=='.')));}
static int payload(struct cursor *c, struct RaftCmd *cmd)
{
    switch (cmd->op_type) {
    case HG_OP_PUT_BLOCK: {
        struct RaftPutBlock *b = &cmd->u.block;
        U8(b->hash_algo); U64(b->volume_id); U64(b->block_no); U64(b->version);
        BYTES(b->hash, 32); U8(b->stripe_id_algo); BYTES(b->stripe_id, 32); U32(b->placement_epoch);
        for (unsigned j = 0; j < 6; ++j) {
            struct StripeId *s = &b->ec_stripes[j];
            U32(s->storage_node_id); U32(s->shard_id); U64(s->estripe_id); U64(s->block_offset);
        }
        if (b->hash_algo > HIFS_HASH_ALGO_SIPHASH || b->stripe_id_algo > HIFS_STRIPE_ID_ALGO_SIPHASH) return -EOPNOTSUPP;
        return 0;
    }
    case HG_OP_PUT_INODE: {
        struct RaftPutInode *i = &cmd->u.inode;
        U64(i->volume_id); U64(i->inode_id); U64(i->version); TRY(inode(c, &i->inode)); U16(i->fp_index);
        if (i->inode_id != le64toh(i->inode.i_ino)) return -EINVAL;
        /* UINT16_MAX explicitly means no individual fingerprint replacement. */
        return i->fp_index < 128 || i->fp_index == UINT16_MAX ? 0 : -EINVAL;
    }
    case HG_OP_PUT_DIRENT: {
        struct RaftPutDirent *d = &cmd->u.dirent;
        U64(d->volume_id); U64(d->dir_id); U64(d->version);
        U32(d->dirent.parent_inode); U32(d->dirent.d_generational_epoch); U32(d->dirent.inode_nr);
        return name(c, d->dirent.name, &d->dirent.name_len, 256);
    }
    case HG_OP_PUT_SETTING: {
        struct RaftClusterSetting *s = &cmd->u.setting;
        U64(s->cluster_id); U32(s->flags); TEXT(s->key); TEXT(s->value);
        return 0;
    }
    case HG_OP_PUT_CLUSTER_CERT: {
        struct RaftClusterCert *s = &cmd->u.cluster_cert;
        U64(s->cluster_id); U64(s->node_id); U32(s->version); BYTES(s->fingerprint, 32); TEXT(s->label);
        return 0;
    }
    case HG_OP_PUT_CLUSTER_AUDIT: {
        struct RaftClusterAudit *s = &cmd->u.cluster_audit;
        U64(s->cluster_id); U64(s->node_id); U64(s->timestamp_ns); U32(s->severity); TEXT(s->message);
        return 0;
    }
    case HG_OP_ATOMIC_INODE_UPDATE: {
        struct RaftAtomicInodeUpdate *i = &cmd->u.atomic_inode;
        U64(i->volume_id); U64(i->inode_id); U64(i->expect_version); U64(i->new_version);
        U64(i->field_mask); U16(i->fp_index); TRY(inode(c, &i->inode));
        if (i->inode_id != le64toh(i->inode.i_ino)) return -EINVAL;
        return i->fp_index < 128 || i->fp_index == UINT16_MAX ? 0 : -EINVAL;
    }
    case HG_OP_DELETE_BLOCK: {
        struct RaftDeleteBlock *b = &cmd->u.delete_block;
        U64(b->volume_id); U64(b->block_no); U64(b->version); U8(b->hash_algo); BYTES(b->hash, 32);
        return b->hash_algo <= HIFS_HASH_ALGO_SIPHASH ? 0 : -EOPNOTSUPP;
    }
    case HG_OP_DELETE_INODE: {
        struct RaftDeleteInode *i = &cmd->u.delete_inode;
        U64(i->volume_id); U64(i->inode_id); U64(i->version); U32(i->flags);
        return 0;
    }
    case HG_OP_ATOMIC_RENAME: {
        struct RaftAtomicRename *r = &cmd->u.atomic_rename;
        U64(r->volume_id); U64(r->src_parent_inode); U64(r->dst_parent_inode);
        U64(r->src_inode); U64(r->dst_inode); U32(r->flags);
        TRY(name(c, r->src_name, &r->src_name_len, 256));
        return name(c, r->dst_name, &r->dst_name_len, 256);
    }
    case HG_OP_PUT_SESSION: {
        struct RaftPutSession *s = &cmd->u.session_put;
        U64(s->session_id); U64(s->node_id); U64(s->owner_uid); U64(s->created_ns); U64(s->expires_ns);
        U32(s->flags); TEXT(s->user_name); TEXT(s->token); TEXT(s->context);
        return 0;
    }
    case HG_OP_SESSION_CLEANUP: {
        struct RaftSessionCleanup *s = &cmd->u.session_cleanup;
        U64(s->session_id); U64(s->node_id); U64(s->timestamp_ns); U32(s->reason); TEXT(s->user_name);
        return 0;
    }
    case HG_OP_SET_NODE_FULL_SYNC: return node_management(c, &cmd->u.node_full_sync);
    case HG_OP_SET_NODE_TO_LEARNER: return node_management(c, &cmd->u.node_to_learner);
    case HG_OP_PUT_NODE_DOWN: return node_management(c, &cmd->u.node_down);
    case HG_OP_CLUSTER_NODE_UP: return node_management(c, &cmd->u.cluster_node_up);
    case HG_OP_CLUSTER_NODE_FENCE: return node_management(c, &cmd->u.cluster_node_fence);
    case HG_OP_CLUSTER_FORCE_HEARTBEAT: return cluster_management(c, &cmd->u.cluster_force_heartbeat);
    case HG_OP_CLUSTER_DOWN: return cluster_management(c, &cmd->u.cluster_down);
    case HG_OP_CLUSTER_UP: return cluster_management(c, &cmd->u.cluster_up);
    case HG_OP_CLUSTER_INIT: return cluster_management(c, &cmd->u.cluster_init);
    case HG_OP_PUT_JOIN_NODE: {
        struct RaftJoinSec *j = &cmd->u.join_sec;
        U64(j->cluster_id); U64(j->node_id); U64(j->min_nodes_req); U32(j->flags);
        TEXT(j->cluster_name); TEXT(j->cluster_desc); TEXT(j->cluster_state); TEXT(j->database_state);
        TEXT(j->kv_state); TEXT(j->cont1_state); TEXT(j->cont2_state); TEXT(j->bootstrap_token);
        TEXT(j->first_boot_ts); TEXT(j->config_status); TEXT(j->config_progress); TEXT(j->config_msg);
        TEXT(j->hive_version); TEXT(j->hive_patch_level); TEXT(j->pub_key); TEXT(j->cduid);
        TEXT(j->machine_uid); TEXT(j->action); TEXT(j->user_id);
        /* Existing field is a replay flag, not a signed wire integer. */
        uint64_t replay = c->encode ? (uint32_t)j->raft_replay : 0;
        TRY(integer(c, &replay, 4));
        if (replay > 1) return -EINVAL;
        if (!c->encode) j->raft_replay = (int32_t)replay;
        return 0;
    }
    case HG_OP_FS_CREATE_OBJECT: case HG_OP_FS_CREATE_SPECIAL: {
        bool special=cmd->op_type==HG_OP_FS_CREATE_SPECIAL;
        struct RaftFsCreateTxn *t=special?&cmd->u.fs_special.common:&cmd->u.fs_create;uint64_t schema=c->encode?1:0,reserved=0;
        TRY(integer(c,&schema,2));TRY(integer(c,&reserved,2));
        if(schema!=1)return -EPROTONOSUPPORT;
        if(reserved)return -EBADMSG;
        U16(t->request_length);if(!t->request_length || t->request_length>sizeof(t->request))return -EINVAL;
        TRY(blob(c,t->request,t->request_length));U64(t->cluster_id);U64(t->parent.origin_volume_id);U64(t->parent.inode_id);
        U8(t->type);U8(t->has_expected_generation);U64(t->expected_generation);
        U16(t->name.length);if(!t->name.length || t->name.length>HG_FS_NAME_MAX)return -EINVAL;
        TRY(blob(c,t->name.bytes,t->name.length));U32(t->mode);U32(t->uid);U32(t->gid);
        uint64_t seconds=c->encode?(uint64_t)t->created.seconds:0;TRY(integer(c,&seconds,8));
        if(!c->encode)t->created.seconds=seconds<=INT64_MAX?(int64_t)seconds:-1-(int64_t)(UINT64_MAX-seconds);
        U32(t->created.nanoseconds);
        if(special) {
            struct RaftFsSpecialTxn *s=&cmd->u.fs_special;
            if(t->type<HG_FS_SYMLINK || t->type>HG_FS_BLOCK)return -EOPNOTSUPP;
            if(t->type==HG_FS_SYMLINK) {
                U16(s->target_length);if(!s->target_length || s->target_length>HG_FS_TARGET_MAX)return -EINVAL;
                TRY(blob(c,s->target,s->target_length));if(memchr(s->target,0,s->target_length) || t->mode!=0777)return -EINVAL;
            } else if(s->target_length)return -EINVAL;
            if(t->type==HG_FS_CHARACTER || t->type==HG_FS_BLOCK){U32(s->device_major);U32(s->device_minor);}
            else if(s->device_major || s->device_minor)return -EINVAL;
        } else if(t->type!=HG_FS_REGULAR && t->type!=HG_FS_DIRECTORY)return -EOPNOTSUPP;
        return t->cluster_id && t->parent.origin_volume_id && t->parent.inode_id>=HG_FS_ROOT_INODE &&
            !memchr(t->name.bytes,0,t->name.length) && !memchr(t->name.bytes,'/',t->name.length) &&
            !(t->name.bytes[0]=='.' && (t->name.length==1 || (t->name.length==2 && t->name.bytes[1]=='.'))) &&
            t->has_expected_generation<=1 && (t->has_expected_generation?t->expected_generation!=0:t->expected_generation==0) &&
            !(t->mode & ~07777u) && t->created.nanoseconds<1000000000u?0:-EINVAL;
    }
    case HG_OP_FS_LINK: {
        struct RaftFsLinkTxn *t=&cmd->u.fs_link;uint64_t schema=c->encode?1:0,reserved=0;
        TRY(integer(c,&schema,2));TRY(integer(c,&reserved,2));if(schema!=1)return -EPROTONOSUPPORT;if(reserved)return -EBADMSG;
        U16(t->request_length);if(!t->request_length || t->request_length>128)return -EINVAL;TRY(blob(c,t->request,t->request_length));
        U64(t->cluster_id);U64(t->target.origin_volume_id);U64(t->target.inode_id);U64(t->parent.origin_volume_id);U64(t->parent.inode_id);
        U16(t->name.length);if(!t->name.length || t->name.length>HG_FS_NAME_MAX)return -EINVAL;TRY(blob(c,t->name.bytes,t->name.length));
        U8(t->conditions);U64(t->expected_target);U64(t->expected_parent);
        uint64_t seconds=c->encode?(uint64_t)t->changed.seconds:0;TRY(integer(c,&seconds,8));
        if(!c->encode)t->changed.seconds=seconds<=INT64_MAX?(int64_t)seconds:-1-(int64_t)(UINT64_MAX-seconds);
        U32(t->changed.nanoseconds);
        return t->cluster_id && ns_oid(t->target) && ns_oid(t->parent) && ns_name(&t->name) && !(t->conditions & ~3u) &&
            ns_expect(t->conditions,1,t->expected_target) && ns_expect(t->conditions,2,t->expected_parent) && t->changed.nanoseconds<1000000000u?0:-EINVAL;
    }
    case HG_OP_FS_RENAME_REPLACE:
    case HG_OP_FS_RENAME: {
        struct RaftFsRenameTxn *t=cmd->op_type==HG_OP_FS_RENAME?&cmd->u.fs_rename:&cmd->u.fs_replace.common;uint64_t schema=c->encode?1:0,reserved=0;
        TRY(integer(c,&schema,2));TRY(integer(c,&reserved,2));if(schema!=1)return -EPROTONOSUPPORT;if(reserved)return -EBADMSG;
        U16(t->request_length);if(!t->request_length || t->request_length>128)return -EINVAL;TRY(blob(c,t->request,t->request_length));U64(t->cluster_id);
        U64(t->source_parent.origin_volume_id);U64(t->source_parent.inode_id);U16(t->source_name.length);
        if(!t->source_name.length || t->source_name.length>HG_FS_NAME_MAX)return -EINVAL;
        TRY(blob(c,t->source_name.bytes,t->source_name.length));
        U64(t->destination_parent.origin_volume_id);U64(t->destination_parent.inode_id);U16(t->destination_name.length);
        if(!t->destination_name.length || t->destination_name.length>HG_FS_NAME_MAX)return -EINVAL;
        TRY(blob(c,t->destination_name.bytes,t->destination_name.length));
        U8(t->conditions);U64(t->expected_source_parent);U64(t->expected_destination_parent);U64(t->expected_child.origin_volume_id);U64(t->expected_child.inode_id);U64(t->expected_child_generation);
        uint64_t seconds=c->encode?(uint64_t)t->changed.seconds:0;TRY(integer(c,&seconds,8));
        if(!c->encode)t->changed.seconds=seconds<=INT64_MAX?(int64_t)seconds:-1-(int64_t)(UINT64_MAX-seconds);
        U32(t->changed.nanoseconds);
        if(cmd->op_type==HG_OP_FS_RENAME_REPLACE) {
            struct RaftFsReplaceTxn *z=&cmd->u.fs_replace;
            U8(z->destination_presence);U8(z->destination_conditions);U64(z->expected_destination.origin_volume_id);U64(z->expected_destination.inode_id);U64(z->expected_destination_generation);
            if(z->destination_presence>2 || (z->destination_conditions & ~3u) || (z->destination_conditions && z->destination_presence!=2) ||
               ((z->destination_conditions & 1)?!ns_oid(z->expected_destination):(z->expected_destination.origin_volume_id || z->expected_destination.inode_id)) ||
               !ns_expect(z->destination_conditions,2,z->expected_destination_generation))return -EINVAL;
        }
        return t->cluster_id && ns_oid(t->source_parent) && ns_oid(t->destination_parent) && ns_name(&t->source_name) && ns_name(&t->destination_name) &&
            !(t->conditions & ~15u) && ns_expect(t->conditions,1,t->expected_source_parent) && ns_expect(t->conditions,2,t->expected_destination_parent) &&
            ((t->conditions & 4)?ns_oid(t->expected_child):!t->expected_child.origin_volume_id && !t->expected_child.inode_id) &&
            ns_expect(t->conditions,8,t->expected_child_generation) && t->changed.nanoseconds<1000000000u?0:-EINVAL;
    }
    case HG_OP_FS_UNLINK:case HG_OP_FS_RMDIR: {
        struct RaftFsRemoveTxn *t=&cmd->u.fs_remove;uint64_t schema=c->encode?1:0,reserved=0;
        TRY(integer(c,&schema,2));TRY(integer(c,&reserved,2));if(schema!=1)return -EPROTONOSUPPORT;if(reserved)return -EBADMSG;
        U16(t->request_length);if(!t->request_length || t->request_length>128)return -EINVAL;TRY(blob(c,t->request,t->request_length));U64(t->cluster_id);
        U64(t->parent.origin_volume_id);U64(t->parent.inode_id);U16(t->name.length);
        if(!t->name.length || t->name.length>HG_FS_NAME_MAX)return -EINVAL;
        TRY(blob(c,t->name.bytes,t->name.length));U8(t->conditions);U64(t->expected_parent);U64(t->expected_child.origin_volume_id);U64(t->expected_child.inode_id);U64(t->expected_child_generation);
        uint64_t seconds=c->encode?(uint64_t)t->changed.seconds:0;TRY(integer(c,&seconds,8));
        if(!c->encode)t->changed.seconds=seconds<=INT64_MAX?(int64_t)seconds:-1-(int64_t)(UINT64_MAX-seconds);
        U32(t->changed.nanoseconds);
        return t->cluster_id && ns_oid(t->parent) && ns_name(&t->name) && !(t->conditions & ~7u) && ns_expect(t->conditions,1,t->expected_parent) &&
            ((t->conditions & 2)?ns_oid(t->expected_child):!t->expected_child.origin_volume_id && !t->expected_child.inode_id) &&
            ns_expect(t->conditions,4,t->expected_child_generation) && t->changed.nanoseconds<1000000000u?0:-EINVAL;
    }
    case HG_OP_FS_SETATTR: {
        struct RaftFsAttrTxn *t=&cmd->u.fs_attr;uint64_t schema=c->encode?1:0,reserved=0;
        TRY(integer(c,&schema,2));TRY(integer(c,&reserved,2));if(schema!=1)return -EPROTONOSUPPORT;if(reserved)return -EBADMSG;
        U16(t->request_length);if(!t->request_length || t->request_length>sizeof(t->request))return -EINVAL;
        TRY(blob(c,t->request,t->request_length));U64(t->cluster_id);U64(t->oid.origin_volume_id);U64(t->oid.inode_id);
        U32(t->mask);U8(t->has_expected_generation);U64(t->expected_generation);U32(t->mode);U32(t->uid);U32(t->gid);
        struct hg_fs_time *times[]={&t->atime,&t->mtime,&t->changed};
        for(unsigned i=0;i<3;++i){uint64_t seconds=c->encode?(uint64_t)times[i]->seconds:0;TRY(integer(c,&seconds,8));
            if(!c->encode)times[i]->seconds=seconds<=INT64_MAX?(int64_t)seconds:-1-(int64_t)(UINT64_MAX-seconds);
            U32(times[i]->nanoseconds);if(times[i]->nanoseconds>=1000000000u)return -EINVAL;}
        return t->cluster_id && t->oid.origin_volume_id && t->oid.inode_id>=HG_FS_ROOT_INODE && t->mask && !(t->mask & ~31u) &&
            t->has_expected_generation<=1 && (t->has_expected_generation?t->expected_generation!=0:t->expected_generation==0) &&
            !(t->mode & ~07777u) && ((t->mask & HG_FS_ATTR_MODE) || !t->mode) && ((t->mask & HG_FS_ATTR_UID) || !t->uid) &&
            ((t->mask & HG_FS_ATTR_GID) || !t->gid) && ((t->mask & HG_FS_ATTR_ATIME) || (!t->atime.seconds && !t->atime.nanoseconds)) &&
            ((t->mask & HG_FS_ATTR_MTIME) || (!t->mtime.seconds && !t->mtime.nanoseconds))?0:-EINVAL;
    }
    case HG_OP_FS_BOOTSTRAP: case HG_OP_FS_CREATE_VOLUME: {
        struct RaftFsVolumeTxn *t=&cmd->u.fs_volume;
        uint64_t schema=c->encode?1:0,reserved=0;
        TRY(integer(c,&schema,2));TRY(integer(c,&reserved,2));
        if(schema!=1)return -EPROTONOSUPPORT;
        if(reserved)return -EBADMSG;
        U16(t->request_length);
        if(!t->request_length || t->request_length>sizeof(t->request))return -EINVAL;
        TRY(blob(c,t->request,t->request_length));U64(t->cluster_id);U32(t->mode);U32(t->uid);U32(t->gid);
        /* Signed seconds have mathematical two's-complement wire encoding. */
        uint64_t seconds=c->encode?(uint64_t)t->created.seconds:0;
        TRY(integer(c,&seconds,8));
        if(!c->encode)t->created.seconds=seconds<=INT64_MAX?(int64_t)seconds:-1-(int64_t)(UINT64_MAX-seconds);
        U32(t->created.nanoseconds);
        return t->cluster_id && !(t->mode & ~07777u) && t->created.nanoseconds<1000000000u?0:-EINVAL;
    }
    case HG_OP_RESERVE_IDS_INTERNAL: {
        struct RaftAllocationTxn *t=&cmd->u.allocation;
        U16(t->request_length);
        if(!t->request_length || t->request_length>sizeof(t->request))return -EINVAL;
        TRY(blob(c,t->request,t->request_length));U64(t->cluster_id);U8(t->kind);U64(t->origin_volume_id);U64(t->count);
        return t->cluster_id && t->count && (t->kind==1 || t->kind==2) &&
            (t->kind==1?t->origin_volume_id==0:t->origin_volume_id!=0)?0:-EINVAL;
    }
    case HG_OP_SETTINGS_TXN: {
        struct RaftSettingsTxn *t=&cmd->u.settings_txn;
        U16(t->request_length);
        if(!t->request_length || t->request_length>sizeof(t->request))return -EINVAL;
        TRY(blob(c,t->request,t->request_length));U64(t->cluster_id);U8(t->count);
        if(!t->cluster_id || !t->count || t->count>HG_SETTING_EDITS_MAX)return -EINVAL;
        char previous[HG_CLUSTER_SETTING_KEY_MAX]={0};
        for(unsigned i=0;i<t->count && i<HG_SETTING_EDITS_MAX;++i) {
            struct RaftSettingEdit *e=&t->edits[i];
            U8(e->action);U8(e->condition);TEXT(e->key);
            if((e->action!=HG_SETTING_PUT && e->action!=HG_SETTING_DELETE) || e->condition>HG_SETTING_EXISTS ||
                !e->key[0] || (i && strcmp(previous,e->key)>=0))return -EINVAL;
            memcpy(previous,e->key,sizeof(previous));
            if(e->action==HG_SETTING_PUT) { TEXT(e->value); }
            else if(e->value[0])return -EINVAL;
            if(e->condition==HG_SETTING_MATCH) { TEXT(e->expected); }
            else if(e->expected[0])return -EINVAL;
        }
        return 0;
    }
    case HG_OP_PUT_SETTING_TXN: {
        struct RaftSettingTxn *t = &cmd->u.setting_txn;
        U16(t->request_length);
        if (!t->request_length || t->request_length > sizeof(t->request)) return -EINVAL;
        TRY(blob(c, t->request, t->request_length));
        U64(t->setting.cluster_id); U32(t->setting.flags);
        TEXT(t->setting.key); TEXT(t->setting.value);
        return t->setting.cluster_id && !t->setting.flags && t->setting.key[0] ? 0 : -EINVAL;
    }
    case HG_OP_STORAGE_NODE_UPDATE: {
        struct hive_guard_storage_update_cmd *s = &cmd->u.storage_update;
        U64(s->cluster_id); U64(s->node_id); TRY(storage_node(c, &s->node));
        U32(s->hive_version); U32(s->hive_patch_level);
        return 0;
    }
    case HG_OP_SNAPSHOT_MARK: {
        struct RaftSnapshotMeta *s = &cmd->u.snapshot;
        U32(s->magic); U16(s->opcode); U64(s->snap_id); U64(s->ss_time); U64(s->type); U64(s->last_index_idx);
        return s->magic == SNAPSHOT_MAGIC ? 0 : -EINVAL;
    }
    case HG_OP_LEASE_MAKE: case HG_OP_LEASE_RENEW: case HG_OP_LEASE_RELEASE: {
        struct RaftLeaseCommand *l = &cmd->u.lease;
        TEXT(l->key); U64(l->token); U64(l->ttl_ms); U64(l->timestamp_ms);
        U32(l->owner_node_id); U32(l->requester_node_id); U32(l->flags); U8(l->mode);
        if (l->mode > 2 || (cmd->op_type == HG_OP_LEASE_MAKE && !l->mode)) return -EINVAL;
        /* Prevent the existing handlers' local-clock fallback during replay. */
        if (cmd->op_type != HG_OP_LEASE_RELEASE) {
            uint64_t ttl = l->ttl_ms;
            if (!ttl && cmd->op_type == HG_OP_LEASE_RENEW) ttl = 30000;
            if (!l->timestamp_ms || ttl > UINT64_MAX - l->timestamp_ms) return -EINVAL;
        }
        return 0;
    }
    case HG_OP_CACHE_CHECK: case HG_OP_CACHE_CLEAR: case HG_OP_CACHE_EVICTION: case HG_OP_CACHE_PURGE: {
        struct RaftCacheCommand *s = &cmd->u.cache;
        U64(s->cluster_id); U64(s->node_id); U64(s->shard_id); U64(s->volume_id);
        U64(s->inode_id); U64(s->block_no); U32(s->flags); TEXT(s->tag);
        return 0;
    }
    case HG_OP_NEW_TOKEN: {
        struct RaftTokenCommand *t = &cmd->u.new_token;
        U64(t->token_id); U64(t->expires_ns); U32(t->token_type); U32(t->flags);
        TEXT(t->machine_uid); TEXT(t->token); return token_metadata(c, &t->meta);
    }
    case HG_OP_EXPIRE_TOKEN: {
        struct RaftTokenExpireCommand *t = &cmd->u.expire_token;
        U64(t->token_id); U32(t->flags); TEXT(t->token);
        return 0;
    }
    default: return -EOPNOTSUPP;
    }
}

int hg_raft_command_encode(const struct RaftCmd *cmd, uint8_t **out, size_t *length)
{
    if (!out || !length) return -EINVAL;
    *out = NULL; *length = 0;
    if (!cmd) return -EINVAL;
    if (!hg_raft_opcode_name(cmd->op_type)) return -EOPNOTSUPP;
    uint8_t *bytes = malloc(HG_RAFT_COMMAND_MAX_SIZE);
    if (!bytes) return -ENOMEM;
    struct cursor c = {.bytes = bytes, .pos = HG_RAFT_COMMAND_HEADER_SIZE,
        .length = HG_RAFT_COMMAND_MAX_SIZE, .encode = true};
    /* The shared visitor only reads native fields in encode mode. */
    int rc = payload(&c, (struct RaftCmd *)cmd);
    if (rc) { free(bytes); return rc; }
    size_t total = c.pos;
    memcpy(bytes, "HGRC", 4);
    c.pos = 4;
    uint64_t version = HG_RAFT_COMMAND_VERSION, op = cmd->op_type;
    uint64_t count = total - HG_RAFT_COMMAND_HEADER_SIZE, flags = 0;
    rc = integer(&c, &version, 2);
    if (!rc) rc = integer(&c, &op, 2);
    if (!rc) rc = integer(&c, &count, 4);
    if (!rc) rc = integer(&c, &flags, 4);
    if (rc) { free(bytes); return rc; }
    *out = bytes; *length = total;
    return 0;
}

int hg_raft_command_decode(const void *data, size_t length, struct RaftCmd *out)
{
    if (!data || !out) return -EINVAL;
    if (length < HG_RAFT_COMMAND_HEADER_SIZE) return -EMSGSIZE;
    const uint8_t *bytes = data;
    if (memcmp(bytes, "HGRC", 4)) return -EPROTONOSUPPORT;
    struct cursor c = {.bytes = (uint8_t *)data, .pos = 4, .length = length};
    uint64_t version = 0, op = 0, count = 0, flags = 0;
    TRY(integer(&c, &version, 2)); TRY(integer(&c, &op, 2));
    TRY(integer(&c, &count, 4)); TRY(integer(&c, &flags, 4));
    if (version != HG_RAFT_COMMAND_VERSION) return -EPROTONOSUPPORT;
    if (!hg_raft_opcode_name((uint16_t)op)) return -EOPNOTSUPP;
    if (count > HG_RAFT_COMMAND_MAX_PAYLOAD || length > HG_RAFT_COMMAND_MAX_SIZE) return -E2BIG;
    if (flags) return -EBADMSG;
    if (count > length - HG_RAFT_COMMAND_HEADER_SIZE) return -EMSGSIZE;
    if (count != length - HG_RAFT_COMMAND_HEADER_SIZE) return -EBADMSG;
    struct RaftCmd decoded = {0};
    decoded.op_type = (uint8_t)op;
    int rc = payload(&c, &decoded);
    if (rc) return rc == -EINVAL ? -EBADMSG : rc;
    if (c.pos != length) return -EBADMSG;
    *out = decoded;
    return 0;
}

int hg_raft_command_validate(const struct RaftCmd *cmd)
{
    uint8_t *bytes = NULL;
    size_t length;
    int rc = hg_raft_command_encode(cmd, &bytes, &length);
    free(bytes);
    return rc;
}

int hg_raft_command_dispatch(const void *data, size_t length, uint64_t index,
                             hg_raft_command_handler handler, void *context)
{
    if (!handler) return -EINVAL;
    struct RaftCmd decoded;
    int rc = hg_raft_command_decode(data, length, &decoded);
    return rc ? rc : handler(&decoded, index, context);
}
