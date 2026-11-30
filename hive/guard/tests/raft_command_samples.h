/* Logical fixtures shared by codec and dispatch tests, never wire layouts. */
#pragma once
#include "../hive_guard_raft.h"
#include <endian.h>

static const uint8_t sample_opcodes[] = {
#define HG_RAFT_OPCODE(name, number) HG_OP_##name,
#include "../hive_guard_raft_opcodes.def"
#undef HG_RAFT_OPCODE
};

#define N8(x) (x) = (uint8_t)(++seed)
#define N16(x) (x) = (uint16_t)(++seed)
#define N32(x) (x) = (uint32_t)(++seed)
#define N64(x) (x) = ++seed
#define S(x) strcpy((char *)(x), "sample")
#define B(x) do { for (size_t k = 0; k < sizeof(x); ++k) (x)[k] = (uint8_t)(++seed); } while (0)

static void sample_inode(struct hifs_inode_wire *i)
{
    uint64_t seed = UINT64_C(0x0102030405060708);
    i->i_generational_epoch = htole32((uint32_t)++seed);
    i->i_msg_flags = htole32((uint32_t)++seed);
    N8(i->i_version); N8(i->i_flags);
    i->i_mode = htole32((uint32_t)++seed); i->i_ino = htole64(++seed);
    i->i_uid = htole16(UINT16_MAX); i->i_gid = htole16(123); i->i_hrd_lnk = htole16(124);
    i->i_atime = htole32(100); i->i_mtime = htole32(101); i->i_ctime = htole32(102);
    i->i_size = htole64(UINT64_MAX); B(i->i_name);
    for (size_t j = 0; j < 4; ++j) {
        i->extents[j].block_start = htole32(1000 + (uint32_t)j);
        i->extents[j].block_count = htole32(2000 + (uint32_t)j);
    }
    i->i_blocks = htole32(200); i->i_bytes = htole32(201); N8(i->i_links);
    for (size_t j = 0; j < 128; ++j) {
        i->i_block_fingerprints[j].block_no = htole32((uint32_t)j * 10);
        B(i->i_block_fingerprints[j].hash);
        i->i_block_fingerprints[j].hash_algo = (uint8_t)(j % 3);
    }
    i->i_hash_count = htole16(128); i->i_hash_head = htole16(127);
}

static void sample_node_management(struct RaftClusterNodeMgmtCmd *m)
{
    uint64_t seed = UINT64_C(0x0102030405060708);
    N64(m->cluster_id); N64(m->node_id); N64(m->timestamp_ns);
    N64(m->arg0); N64(m->arg1); N32(m->flags);
}

static void sample_cluster_management(struct RaftClusterMgmtCmd *m)
{
    uint64_t seed = UINT64_C(0x0102030405060708);
    N64(m->cluster_id); N64(m->timestamp_ns); N64(m->arg0); N64(m->arg1); N32(m->flags);
}

static void sample_command(struct RaftCmd *cmd, uint8_t opcode)
{
    memset(cmd, 0, sizeof(*cmd));
    cmd->op_type = opcode;
    uint64_t seed = UINT64_C(0x0102030405060708);
    switch (opcode) {
    case HG_OP_FS_UNLINK:case HG_OP_FS_RMDIR:
        cmd->u.fs_remove=(struct RaftFsRemoveTxn){.request_length=1,.request="x",.cluster_id=1,.parent={1,11},.name={.length=1,.bytes="n"},
            .conditions=7,.expected_parent=1,.expected_child={1,12},.expected_child_generation=UINT64_MAX,.changed={INT64_MIN,999999999}};break;
    case HG_OP_FS_RENAME_REPLACE:
        cmd->u.fs_replace.common=(struct RaftFsRenameTxn){.request_length=1,.request="x",.cluster_id=1,.source_parent={1,11},.destination_parent={1,13},
            .source_name={.length=1,.bytes="a"},.destination_name={.length=1,.bytes="b"},.changed={INT64_MAX,0}};
        cmd->u.fs_replace.destination_presence=2;cmd->u.fs_replace.destination_conditions=3;
        cmd->u.fs_replace.expected_destination=(struct hg_fs_oid){1,14};cmd->u.fs_replace.expected_destination_generation=UINT64_MAX;break;
    case HG_OP_FS_LINK:
        cmd->u.fs_link=(struct RaftFsLinkTxn){.request_length=1,.request="x",.cluster_id=1,.target={1,12},.parent={1,11},.name={.length=1,.bytes="l"},
            .conditions=3,.expected_target=UINT64_MAX,.expected_parent=1,.changed={INT64_MIN,999999999}};break;
    case HG_OP_FS_RENAME:
        cmd->u.fs_rename=(struct RaftFsRenameTxn){.request_length=1,.request="x",.cluster_id=1,.source_parent={1,11},.destination_parent={2,12},
            .source_name={.length=1,.bytes="a"},.destination_name={.length=1,.bytes="b"},.conditions=15,
            .expected_source_parent=1,.expected_destination_parent=2,.expected_child={1,13},.expected_child_generation=UINT64_MAX,.changed={INT64_MAX,0}};break;
    case HG_OP_FS_CREATE_SPECIAL: {
        struct RaftFsSpecialTxn *t=&cmd->u.fs_special;
        t->common=(struct RaftFsCreateTxn){.request_length=1,.request="x",.cluster_id=1,.parent={1,11},.type=HG_FS_SYMLINK,.name={.length=1,.bytes="l"},.mode=0777,.created={INT64_MIN,999999999}};
        t->target_length=3;memcpy(t->target,"../",3);break;
    }
    case HG_OP_FS_SETATTR:
        cmd->u.fs_attr=(struct RaftFsAttrTxn){.request_length=1,.request="x",.cluster_id=1,.oid={UINT64_MAX,UINT64_MAX},.mask=31,
            .has_expected_generation=1,.expected_generation=UINT64_MAX,.mode=07777,.uid=UINT32_MAX,.gid=UINT32_MAX,
            .atime={INT64_MIN,999999999},.mtime={INT64_MAX,0},.changed={-1,1}};break;
    case HG_OP_FS_CREATE_OBJECT:
        cmd->u.fs_create.request_length=6;memcpy(cmd->u.fs_create.request,"sample",6);cmd->u.fs_create.cluster_id=1;
        cmd->u.fs_create.parent=(struct hg_fs_oid){UINT64_MAX,11};cmd->u.fs_create.type=HG_FS_DIRECTORY;
        cmd->u.fs_create.has_expected_generation=1;cmd->u.fs_create.expected_generation=UINT64_MAX;
        cmd->u.fs_create.name.length=1;cmd->u.fs_create.name.bytes[0]=255;cmd->u.fs_create.mode=0755;
        cmd->u.fs_create.uid=UINT32_MAX;cmd->u.fs_create.created.seconds=INT64_MIN;cmd->u.fs_create.created.nanoseconds=999999999;break;
    case HG_OP_FS_BOOTSTRAP: case HG_OP_FS_CREATE_VOLUME:
        cmd->u.fs_volume.request_length=6;memcpy(cmd->u.fs_volume.request,"sample",6);
        cmd->u.fs_volume.cluster_id=1;cmd->u.fs_volume.mode=0755;cmd->u.fs_volume.uid=UINT32_MAX;
        cmd->u.fs_volume.created.seconds=INT64_MIN;cmd->u.fs_volume.created.nanoseconds=999999999;break;
    case HG_OP_RESERVE_IDS_INTERNAL:
        cmd->u.allocation.request_length=6;memcpy(cmd->u.allocation.request,"sample",6);
        cmd->u.allocation.cluster_id=1;cmd->u.allocation.kind=2;cmd->u.allocation.origin_volume_id=UINT64_MAX;
        cmd->u.allocation.count=UINT64_MAX;break;
    case HG_OP_SETTINGS_TXN:
        cmd->u.settings_txn.request_length=6;memcpy(cmd->u.settings_txn.request,"sample",6);
        cmd->u.settings_txn.cluster_id=1;cmd->u.settings_txn.count=2;
        cmd->u.settings_txn.edits[0].action=HG_SETTING_PUT;
        cmd->u.settings_txn.edits[0].condition=HG_SETTING_ABSENT;
        strcpy(cmd->u.settings_txn.edits[0].key,"alpha");strcpy(cmd->u.settings_txn.edits[0].value,"value");
        cmd->u.settings_txn.edits[1].action=HG_SETTING_DELETE;
        cmd->u.settings_txn.edits[1].condition=HG_SETTING_MATCH;
        strcpy(cmd->u.settings_txn.edits[1].key,"zeta");strcpy(cmd->u.settings_txn.edits[1].expected,"before");break;
    case HG_OP_PUT_SETTING_TXN:
        cmd->u.setting_txn.request_length = 6;
        memcpy(cmd->u.setting_txn.request, "sample", 6);
        N64(cmd->u.setting_txn.setting.cluster_id);
        S(cmd->u.setting_txn.setting.key); S(cmd->u.setting_txn.setting.value); break;
    case HG_OP_PUT_BLOCK: {
        struct RaftPutBlock *b = &cmd->u.block;
        b->hash_algo = 1; N64(b->volume_id); N64(b->block_no); N64(b->version);
        B(b->hash); b->stripe_id_algo = 2; B(b->stripe_id); N32(b->placement_epoch);
        for (size_t j = 0; j < 6; ++j) {
            N32(b->ec_stripes[j].storage_node_id); N32(b->ec_stripes[j].shard_id);
            N64(b->ec_stripes[j].estripe_id); N64(b->ec_stripes[j].block_offset);
        }
        break;
    }
    case HG_OP_PUT_INODE:
        N64(cmd->u.inode.volume_id); N64(cmd->u.inode.version);
        sample_inode(&cmd->u.inode.inode);
        cmd->u.inode.inode_id = le64toh(cmd->u.inode.inode.i_ino);
        cmd->u.inode.fp_index = UINT16_MAX;
        break;
    case HG_OP_PUT_DIRENT:
        N64(cmd->u.dirent.volume_id); N64(cmd->u.dirent.dir_id); N64(cmd->u.dirent.version);
        N32(cmd->u.dirent.dirent.parent_inode); N32(cmd->u.dirent.dirent.d_generational_epoch);
        N32(cmd->u.dirent.dirent.inode_nr); S(cmd->u.dirent.dirent.name);
        cmd->u.dirent.dirent.name_len = 6;
        break;
    case HG_OP_PUT_SETTING:
        N64(cmd->u.setting.cluster_id); N32(cmd->u.setting.flags);
        S(cmd->u.setting.key); S(cmd->u.setting.value); break;
    case HG_OP_PUT_CLUSTER_CERT:
        N64(cmd->u.cluster_cert.cluster_id); N64(cmd->u.cluster_cert.node_id);
        N32(cmd->u.cluster_cert.version); B(cmd->u.cluster_cert.fingerprint); S(cmd->u.cluster_cert.label); break;
    case HG_OP_PUT_CLUSTER_AUDIT:
        N64(cmd->u.cluster_audit.cluster_id); N64(cmd->u.cluster_audit.node_id);
        N64(cmd->u.cluster_audit.timestamp_ns); N32(cmd->u.cluster_audit.severity); S(cmd->u.cluster_audit.message); break;
    case HG_OP_ATOMIC_INODE_UPDATE:
        N64(cmd->u.atomic_inode.volume_id); N64(cmd->u.atomic_inode.expect_version);
        N64(cmd->u.atomic_inode.new_version); N64(cmd->u.atomic_inode.field_mask);
        sample_inode(&cmd->u.atomic_inode.inode);
        cmd->u.atomic_inode.inode_id = le64toh(cmd->u.atomic_inode.inode.i_ino);
        cmd->u.atomic_inode.fp_index = 127; break;
    case HG_OP_DELETE_BLOCK:
        N64(cmd->u.delete_block.volume_id); N64(cmd->u.delete_block.block_no);
        N64(cmd->u.delete_block.version); cmd->u.delete_block.hash_algo = 1; B(cmd->u.delete_block.hash); break;
    case HG_OP_DELETE_INODE:
        N64(cmd->u.delete_inode.volume_id); N64(cmd->u.delete_inode.inode_id);
        N64(cmd->u.delete_inode.version); N32(cmd->u.delete_inode.flags); break;
    case HG_OP_ATOMIC_RENAME:
        N64(cmd->u.atomic_rename.volume_id); N64(cmd->u.atomic_rename.src_parent_inode);
        N64(cmd->u.atomic_rename.dst_parent_inode); N64(cmd->u.atomic_rename.src_inode);
        N64(cmd->u.atomic_rename.dst_inode); N32(cmd->u.atomic_rename.flags);
        strcpy(cmd->u.atomic_rename.src_name, "before"); strcpy(cmd->u.atomic_rename.dst_name, "after");
        cmd->u.atomic_rename.src_name_len = 6; cmd->u.atomic_rename.dst_name_len = 5; break;
    case HG_OP_PUT_SESSION:
        N64(cmd->u.session_put.session_id); N64(cmd->u.session_put.node_id); N64(cmd->u.session_put.owner_uid);
        N64(cmd->u.session_put.created_ns); N64(cmd->u.session_put.expires_ns); N32(cmd->u.session_put.flags);
        S(cmd->u.session_put.user_name); S(cmd->u.session_put.token); S(cmd->u.session_put.context); break;
    case HG_OP_SESSION_CLEANUP:
        N64(cmd->u.session_cleanup.session_id); N64(cmd->u.session_cleanup.node_id);
        N64(cmd->u.session_cleanup.timestamp_ns); N32(cmd->u.session_cleanup.reason); S(cmd->u.session_cleanup.user_name); break;
    case HG_OP_SET_NODE_FULL_SYNC: sample_node_management(&cmd->u.node_full_sync); break;
    case HG_OP_SET_NODE_TO_LEARNER: sample_node_management(&cmd->u.node_to_learner); break;
    case HG_OP_PUT_NODE_DOWN: sample_node_management(&cmd->u.node_down); break;
    case HG_OP_CLUSTER_NODE_UP: sample_node_management(&cmd->u.cluster_node_up); break;
    case HG_OP_CLUSTER_NODE_FENCE: sample_node_management(&cmd->u.cluster_node_fence); break;
    case HG_OP_CLUSTER_FORCE_HEARTBEAT: sample_cluster_management(&cmd->u.cluster_force_heartbeat); break;
    case HG_OP_CLUSTER_DOWN: sample_cluster_management(&cmd->u.cluster_down); break;
    case HG_OP_CLUSTER_UP: sample_cluster_management(&cmd->u.cluster_up); break;
    case HG_OP_CLUSTER_INIT: sample_cluster_management(&cmd->u.cluster_init); break;
    case HG_OP_PUT_JOIN_NODE: {
        struct RaftJoinSec *j = &cmd->u.join_sec;
        N64(j->cluster_id); N64(j->node_id); N64(j->min_nodes_req); N32(j->flags);
        S(j->cluster_name); S(j->cluster_desc); S(j->cluster_state); S(j->database_state);
        S(j->kv_state); S(j->cont1_state); S(j->cont2_state); S(j->bootstrap_token);
        S(j->first_boot_ts); S(j->config_status); S(j->config_progress); S(j->config_msg);
        S(j->hive_version); S(j->hive_patch_level); S(j->pub_key); S(j->cduid); S(j->machine_uid);
        S(j->action); S(j->user_id); j->raft_replay = 1; break;
    }
    case HG_OP_STORAGE_NODE_UPDATE: {
        struct hive_guard_storage_update_cmd *s = &cmd->u.storage_update;
        N64(s->cluster_id); N64(s->node_id); N32(s->hive_version); N32(s->hive_patch_level);
        struct hive_storage_node *n = &s->node;
        N32(n->id); S(n->name); S(n->address); S(n->uid); S(n->serial);
        N16(n->guard_port); N16(n->stripe_port); N64(n->last_heartbeat); n->online = n->fenced = 1;
        N32(n->hive_version); N32(n->hive_patch_level); N64(n->last_maintenance); S(n->maintenance_reason);
        N64(n->maintenance_started_at); N64(n->maintenance_ended_at); N64(n->date_added_to_cluster);
        N64(n->storage_capacity_bytes); N64(n->storage_used_bytes); N64(n->storage_reserved_bytes);
        N64(n->storage_overhead_bytes); N32(n->client_connect_timeout_ms); N32(n->storage_node_connect_timeout_ms); break;
    }
    case HG_OP_SNAPSHOT_MARK:
        cmd->u.snapshot.magic = SNAPSHOT_MAGIC; N16(cmd->u.snapshot.opcode); N64(cmd->u.snapshot.snap_id);
        N64(cmd->u.snapshot.ss_time); N64(cmd->u.snapshot.type); N64(cmd->u.snapshot.last_index_idx); break;
    case HG_OP_LEASE_MAKE: case HG_OP_LEASE_RENEW: case HG_OP_LEASE_RELEASE:
        S(cmd->u.lease.key); N64(cmd->u.lease.token); cmd->u.lease.ttl_ms = 100;
        N64(cmd->u.lease.timestamp_ms); N32(cmd->u.lease.owner_node_id);
        N32(cmd->u.lease.requester_node_id); N32(cmd->u.lease.flags); cmd->u.lease.mode = 2; break;
    case HG_OP_CACHE_CHECK: case HG_OP_CACHE_CLEAR: case HG_OP_CACHE_EVICTION: case HG_OP_CACHE_PURGE:
        N64(cmd->u.cache.cluster_id); N64(cmd->u.cache.node_id); N64(cmd->u.cache.shard_id);
        N64(cmd->u.cache.volume_id); N64(cmd->u.cache.inode_id); N64(cmd->u.cache.block_no);
        N32(cmd->u.cache.flags); S(cmd->u.cache.tag); break;
    case HG_OP_NEW_TOKEN: {
        struct RaftTokenCommand *t = &cmd->u.new_token;
        N64(t->token_id); N64(t->expires_ns); N32(t->token_type); N32(t->flags); S(t->machine_uid); S(t->token);
        struct hive_guard_token_metadata *m = &t->meta;
        N64(m->cluster_id); m->has_cluster_id = true; S(m->bootstrap_token); S(m->first_boot_ts);
        S(m->tid); S(m->token_type); S(m->host_uuid); S(m->host_mid); S(m->issued_at);
        S(m->expires_at); S(m->approved_at); S(m->approved_by); break;
    }
    case HG_OP_EXPIRE_TOKEN:
        N64(cmd->u.expire_token.token_id); N32(cmd->u.expire_token.flags); S(cmd->u.expire_token.token); break;
    default: abort();
    }
}
#undef N8
#undef N16
#undef N32
#undef N64
#undef S
#undef B
