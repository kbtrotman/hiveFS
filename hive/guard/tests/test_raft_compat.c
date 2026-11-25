/* Representative existing persistent record, using the unchanged real KV API. */
#include "../hive_guard_raft_codec.h"
#include "../hive_guard_kv.h"
#include "raft_command_samples.h"
#include <assert.h>
#include <rocksdb/c.h>

int main(int argc, char **argv)
{
    assert(argc == 2);
    assert(HG_META_VERSION == 1 && HIFS_LAYOUT_VER == 1);
    struct RaftCmd cmd;
    sample_command(&cmd, HG_OP_PUT_INODE);
    struct hifs_inode_wire legacy = cmd.u.inode.inode;
    legacy.i_hash_reserved = htole16(0xbeef);
    memset(legacy.__pad, 0xa5, sizeof(legacy.__pad));
    assert(hg_kv_init(argv[1]) == 0);
    assert(hg_kv_put_volume_inode(cmd.u.inode.volume_id, &legacy) == 0);
    struct hifs_inode_wire before, after;
    assert(hg_kv_get_volume_inode(cmd.u.inode.volume_id, cmd.u.inode.inode_id, &before) == 0);
    for (size_t j = 0; j < sizeof(sample_opcodes); ++j) {
        struct RaftCmd decoded;
        sample_command(&cmd, sample_opcodes[j]);
        uint8_t *bytes; size_t length;
        assert(hg_raft_command_encode(&cmd, &bytes, &length) == 0);
        assert(hg_raft_command_decode(bytes, length, &decoded) == 0);
        assert(hg_raft_command_decode(bytes, length - 1, &decoded) != 0);
        free(bytes);
    }
    sample_command(&cmd, HG_OP_PUT_INODE);
    assert(hg_kv_get_volume_inode(cmd.u.inode.volume_id, cmd.u.inode.inode_id, &after) == 0);
    assert(memcmp(&legacy, &before, sizeof(legacy)) == 0 && memcmp(&before, &after, sizeof(before)) == 0);
    hg_kv_shutdown();

    /* Inspect the actual old key and raw record bytes after close/reopen. */
    char *error = NULL;
    rocksdb_options_t *opts = rocksdb_options_create();
    rocksdb_t *db = rocksdb_open(opts, argv[1], &error);
    assert(db && !error);
    uint8_t key[18] = {'i', 'w'};
    uint64_t volume_le = htole64(cmd.u.inode.volume_id);
    uint64_t inode_le = htole64(cmd.u.inode.inode_id);
    memcpy(key + 2, &volume_le, 8); memcpy(key + 10, &inode_le, 8);
    rocksdb_readoptions_t *read = rocksdb_readoptions_create();
    size_t length;
    char *bytes = rocksdb_get(db, read, (char *)key, sizeof(key), &length, &error);
    assert(!error && bytes && length == sizeof(legacy) && !memcmp(bytes, &legacy, length));
    rocksdb_free(bytes); rocksdb_readoptions_destroy(read); rocksdb_close(db); rocksdb_options_destroy(opts);
    puts("PASS real RocksDB legacy inode key and record bytes preserved, including native reserved fields, after all codec operations and reopen");
    return 0;
}
