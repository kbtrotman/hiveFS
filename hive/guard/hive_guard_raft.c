/* Legacy mutation entry points are deliberately closed until Commit 6.
 * The in-memory log, commit counters and replay handlers have been removed. */
#include "hive_guard_raft.h"
#include "hive_guard_raft_codec.h"
#include "hive_guard_consensus.h"
bool hg_guard_setting_key_is_valid(const char *key)
{
    if (!key)
        return false;

    size_t len = strnlen(key, HG_CLUSTER_SETTING_KEY_MAX);
    if (len == 0 || len >= HG_CLUSTER_SETTING_KEY_MAX)
        return false;

    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)key[i];
        bool alpha = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        bool digit = (c >= '0' && c <= '9');
        bool extra = (c == '_' || c == '.' || c == '-' || c == ':');
        if (!alpha && !digit && !extra)
            return false;
    }
    return true;
}

bool hg_guard_setting_value_is_valid(const char *value)
{
    if (!value)
        return false;

    size_t len = strnlen(value, HG_CLUSTER_SETTING_VALUE_MAX);
    if (len >= HG_CLUSTER_SETTING_VALUE_MAX)
        return false;

    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)value[i];
        if ((c < 0x20 && c != '\t') || c == 0x7f)
            return false;
    }
    return true;
}


int hg_raft_init(const struct hg_raft_config *cfg) { (void)cfg; return -EOPNOTSUPP; }
void hg_raft_shutdown(void) { hg_consensus_stop(); }
bool hg_guard_local_can_write(void) {
    struct hg_consensus_status s; hg_consensus_status(&s); return s.ready && s.leader;
}
int hg_guard_setting_store(const struct RaftClusterSetting *s) { (void)s; return -EOPNOTSUPP; }
int hg_raft_submit_cmd_sync(const struct RaftCmd *cmd, uint64_t *index) {
    struct hg_meta_result result;
    int rc = hg_consensus_submit(cmd, &result, index);
    return rc ? rc : result.code ? -EEXIST : 0;
}
/* Deliberately not an alternate state-machine entry point. */
int hg_raft_apply_encoded(const void *data, size_t length, uint64_t index) {
    (void)index; struct RaftCmd cmd;
    int rc = hg_raft_command_decode(data, length, &cmd);
    return rc ? rc : -EOPNOTSUPP;
}
bool hg_raft_opcode_has_handler(uint16_t opcode) { (void)opcode; return false; }
uint64_t hg_raft_last_committed_index(void) {
    struct hg_consensus_status s; hg_consensus_status(&s); return s.committed;
}
uint64_t hg_raft_last_applied_index(void) {
    struct hg_consensus_status s; hg_consensus_status(&s); return s.applied;
}
int hifs_raft_submit_put_block(const struct RaftPutBlock *c) { (void)c; return -EOPNOTSUPP; }
int hifs_raft_submit_put_dirent(const struct RaftPutDirent *c) { (void)c; return -EOPNOTSUPP; }
int hifs_raft_submit_session(const struct RaftPutSession *c) { (void)c; return -EOPNOTSUPP; }
int hifs_raft_submit_join_sec(const struct hive_guard_join_context *c) { (void)c; return -EOPNOTSUPP; }
int hifs_raft_submit_storage_update(const struct hive_guard_storage_update_cmd *c) { (void)c; return -EOPNOTSUPP; }
int hifs_raft_submit_snapshot_mark(uint64_t id) { (void)id; return -EOPNOTSUPP; }
int hg_raft_call_update_token(const struct hive_guard_token_metadata *m) { (void)m; return -EOPNOTSUPP; }
int hg_prepare_snapshot_for_new_node(const struct hg_raft_config *cfg, uint64_t id,
 const char *addr, struct hg_snapshot_source *out) {
    (void)cfg; (void)id; (void)addr; (void)out; return -EOPNOTSUPP;
}
