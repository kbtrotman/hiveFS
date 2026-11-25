/* Execute the production decoder and switch. Backend sentinels count calls and
 * inject failures; they are not a simulated Raft or persistence implementation. */
#include "../hive_guard_raft_codec.h"
#include "../hive_guard_sql.h"
#include "../hive_guard_kv.h"
#include "../hive_guard_leasing.h"
#include "raft_command_samples.h"
#include <assert.h>

unsigned int storage_node_id = 1;
const char *g_snapshot_dir = "/unused";
const char *g_mysqldump_path = "/unused";
const char *g_mysql_defaults_file = "/unused";
const char *g_mysql_db_name = "unused";
static unsigned backend_calls, last_handler;
static bool block_ok;
static struct hifs_volume_dentry received_dentry;
static int hit(unsigned handler) { ++backend_calls; last_handler = handler; return -ECANCELED; }

bool hifs_volume_inode_store(uint64_t v, const struct hifs_inode_wire *i)
{ (void)v; (void)i; hit(HG_OP_PUT_INODE); return false; }
bool hifs_volume_inode_fp_replace(uint64_t v, uint64_t i, uint16_t x, const struct hifs_block_fingerprint_wire *f)
{ (void)v; (void)i; (void)x; (void)f; hit(101); return false; }
int hg_kv_apply_put_block(const struct RaftPutBlock *b)
{ (void)b; hit(HG_OP_PUT_BLOCK); return block_ok ? 0 : -ECANCELED; }
bool hifs_store_block_to_stripe_locations(uint64_t v, uint64_t n, uint8_t a, const uint8_t h[HIFS_BLOCK_HASH_SIZE],
                                         const struct stripe_location *l, size_t c)
{ (void)v; (void)n; (void)a; (void)h; (void)l; (void)c; hit(102); return false; }
bool hifs_volume_dentry_store(uint64_t v, const struct hifs_volume_dentry *d)
{ (void)v; received_dentry = *d; hit(HG_OP_PUT_DIRENT); return false; }
int hg_sql_store_cluster_setting(const struct RaftClusterSetting *s)
{ (void)s; return hit(HG_OP_PUT_SETTING); }
int hive_guard_apply_join_sec(const struct hive_guard_sock_join_sec *s)
{ (void)s; return hit(HG_OP_PUT_JOIN_NODE); }
int hive_guard_apply_storage_node_update(const struct hive_guard_storage_update_cmd *s)
{ (void)s; return hit(HG_OP_STORAGE_NODE_UPDATE); }
int hg_leasing_apply_lease_make(const struct RaftLeaseCommand *s)
{ (void)s; return hit(HG_OP_LEASE_MAKE); }
int hg_leasing_apply_lease_renew(const struct RaftLeaseCommand *s)
{ (void)s; return hit(HG_OP_LEASE_RENEW); }
int hg_leasing_apply_lease_release(const struct RaftLeaseCommand *s)
{ (void)s; return hit(HG_OP_LEASE_RELEASE); }
int hg_sql_update_token_entry(const struct hive_guard_token_metadata *s)
{ (void)s; return hit(HG_OP_NEW_TOKEN); }
int hg_sql_delete_token_entry(const char *t)
{ (void)t; return hit(HG_OP_EXPIRE_TOKEN); }
int hg_sql_load_tokens(struct RaftTokenCommand **t, size_t *c)
{ (void)t; (void)c; return hit(103); }
MYSQL *hg_sql_get_db(void)
{ hit(HG_OP_SNAPSHOT_MARK); return NULL; }
int hg_sql_snapshot_take(MYSQL *db, uint64_t id, uint64_t index)
{ (void)db; (void)id; (void)index; return hit(104); }
int hg_sql_snapshot_create_artifact(const char *d, const char *m, const char *f, const char *db,
                                    uint64_t id, uint64_t index, char *out, size_t cap)
{ (void)d; (void)m; (void)f; (void)db; (void)id; (void)index; (void)out; (void)cap; return hit(105); }

static int apply(const struct RaftCmd *cmd)
{
    uint8_t *bytes; size_t length;
    assert(hg_raft_command_encode(cmd, &bytes, &length) == 0);
    unsigned before = backend_calls;
    /* The final byte missing must prevent *all* dispatch, for every opcode. */
    assert(hg_raft_apply_encoded(bytes, length - 1, 42) != 0);
    assert(backend_calls == before);
    int rc = hg_raft_apply_encoded(bytes, length, 42);
    free(bytes);
    return rc;
}

int main(void)
{
    size_t supported = 0, rejected = 0;
    for (size_t j = 0; j < sizeof(sample_opcodes); ++j) {
        struct RaftCmd cmd;
        uint8_t op = sample_opcodes[j];
        sample_command(&cmd, op);
        backend_calls = last_handler = 0;
        int rc = apply(&cmd);
        if (!hg_raft_opcode_has_handler(op)) {
            assert(rc == -EOPNOTSUPP && backend_calls == 0);
            ++rejected;
            continue;
        }
        ++supported;
        switch (op) {
        case HG_OP_PUT_SESSION: case HG_OP_SESSION_CLEANUP:
            assert(rc == 0 && backend_calls == 0); break;
        case HG_OP_EXPIRE_TOKEN:
            assert(rc == -ENOENT && backend_calls == 0); break;
        case HG_OP_PUT_INODE: case HG_OP_PUT_DIRENT: case HG_OP_SNAPSHOT_MARK:
            assert(rc == -EIO && backend_calls == 1 && last_handler == op); break;
        default:
            assert(rc == -ECANCELED && backend_calls == 1 && last_handler == op); break;
        }
        if (op == HG_OP_PUT_DIRENT) {
            assert(received_dentry.de_parent == cmd.u.dirent.dirent.parent_inode);
            assert(received_dentry.de_inode == cmd.u.dirent.dirent.inode_nr);
            assert(received_dentry.d_generational_epoch == cmd.u.dirent.dirent.d_generational_epoch);
            assert(received_dentry.de_name_len == 6 && !memcmp(received_dentry.de_name, "sample", 6));
            assert(received_dentry.de_type == 0 && received_dentry.de_flags == 0 && received_dentry.de_epoch == 0);
        }
    }
    assert(supported == 14 && rejected == 19);
    /* A KV error must stop block handling; SQL errors must propagate as well. */
    struct RaftCmd cmd;
    sample_command(&cmd, HG_OP_PUT_BLOCK);
    cmd.u.block.ec_stripes[0].storage_node_id = storage_node_id;
    block_ok = false; backend_calls = 0;
    assert(apply(&cmd) == -ECANCELED && backend_calls == 1);
    block_ok = true; backend_calls = 0;
    assert(apply(&cmd) == -EIO && backend_calls == 2 && last_handler == 102);
    uint8_t legacy[128] = {9}; backend_calls = 0;
    assert(hg_raft_apply_encoded(legacy, sizeof(legacy), 42) == -EPROTONOSUPPORT);
    assert(backend_calls == 0);
    puts("PASS production dispatch: 14 existing handlers isolated, 19 unfinished operations rejected, decode-before-apply and backend errors preserved");
    return 0;
}
