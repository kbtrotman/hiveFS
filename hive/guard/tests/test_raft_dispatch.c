/* The old direct-apply gateway cannot bypass real commitment. */
#include "../hive_guard_raft_codec.h"
#include "raft_command_samples.h"
#include <assert.h>
int main(void)
{
    for (size_t i = 0; i < sizeof(sample_opcodes); ++i) {
        struct RaftCmd cmd; sample_command(&cmd, sample_opcodes[i]);
        uint8_t *bytes; size_t n;
        assert(hg_raft_command_encode(&cmd, &bytes, &n) == 0);
        assert(hg_raft_apply_encoded(bytes,n-1,42) != 0);
        assert(hg_raft_apply_encoded(bytes,n,42) == -EOPNOTSUPP);
        assert(!hg_raft_opcode_has_handler(cmd.op_type)); free(bytes);
    }
    uint8_t legacy[128] = {9};
    assert(hg_raft_apply_encoded(legacy,sizeof(legacy),42) == -EPROTONOSUPPORT);
    assert(hg_guard_setting_store(NULL) == -EOPNOTSUPP);
    assert(hg_raft_init(NULL) == -EOPNOTSUPP);
    assert(hifs_raft_submit_put_block(NULL) == -EOPNOTSUPP);
    assert(hifs_raft_submit_put_dirent(NULL) == -EOPNOTSUPP);
    assert(hifs_raft_submit_snapshot_mark(1) == -EOPNOTSUPP);
    puts("PASS all 41 direct-apply gateways reject mutation; legacy submissions cannot bypass Raft");
}
