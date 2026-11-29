#include "../hive_guard_raft_codec.h"
#include "raft_command_samples.h"
#include <assert.h>

static unsigned calls;
static int observe(const struct RaftCmd *cmd, uint64_t index, void *context)
{
    assert(cmd->op_type == *(uint8_t *)context && index == UINT64_MAX);
    ++calls;
    return -ECANCELED;
}

static void bad(const void *bytes, size_t length, int expected)
{
    struct RaftCmd out, saved;
    memset(&out, 0x5a, sizeof(out)); saved = out;
    int rc = hg_raft_command_decode(bytes, length, &out);
    assert(rc != 0 && (!expected || rc == expected));
    assert(memcmp(&out, &saved, sizeof(out)) == 0);
    unsigned before = calls;
    uint8_t op = 0;
    assert(hg_raft_command_dispatch(bytes, length, UINT64_MAX, observe, &op) == rc);
    assert(calls == before);
}

static void roundtrips(bool vectors)
{
    assert(sizeof(sample_opcodes) == 41);
    assert(HG_OP_DELETE_INODE == 9 && HG_OP_ATOMIC_RENAME == 52);
    for (size_t i = 0; i < sizeof(sample_opcodes); ++i) {
        uint8_t op = sample_opcodes[i];
        for (size_t j = i + 1; j < sizeof(sample_opcodes); ++j) assert(op != sample_opcodes[j]);
        assert(hg_raft_opcode_name(op));
        struct RaftCmd input, output;
        sample_command(&input, op);
        uint8_t *bytes = NULL, *again = NULL;
        size_t length = 0, length2 = 0;
        assert(hg_raft_command_encode(&input, &bytes, &length) == 0);
        assert(hg_raft_command_decode(bytes, length, &output) == 0);
        assert(memcmp(&input, &output, sizeof(input)) == 0);
        assert(hg_raft_command_encode(&output, &again, &length2) == 0);
        assert(length == length2 && memcmp(bytes, again, length) == 0);
        assert(hg_raft_command_dispatch(bytes, length, UINT64_MAX, observe, &op) == -ECANCELED);
        if (vectors) {
            printf("%u:", op);
            for (size_t j = 0; j < length; ++j) printf("%02x", bytes[j]);
            putchar('\n');
        } else {
            /* Every prefix of every opcode is tested, not just one short input. */
            for (size_t j = 0; j < length; ++j) bad(bytes, j, 0);
        }
        free(bytes); free(again);
    }
    if (!vectors) puts("PASS all 41 opcodes: field-preserving round trips, deterministic bytes, every truncated prefix");
}

static void golden_and_boundaries(void)
{
    /* Independent byte-level oracle: no structure offsets or host endian casts. */
    const uint8_t golden[] = {
        'H','G','R','C', 0,1, 0,9, 0,0,0,28, 0,0,0,0,
        1,2,3,4,5,6,7,8, 255,255,255,255,255,255,255,255,
        0,0,0,0,0,0,0,0, 0x89,0xab,0xcd,0xef
    };
    struct RaftCmd input = {.op_type = HG_OP_DELETE_INODE}, output;
    input.u.delete_inode.volume_id = UINT64_C(0x0102030405060708);
    input.u.delete_inode.inode_id = UINT64_MAX;
    input.u.delete_inode.flags = UINT32_C(0x89abcdef);
    uint8_t *bytes; size_t length;
    assert(hg_raft_command_encode(&input, &bytes, &length) == 0);
    assert(length == sizeof(golden) && memcmp(bytes, golden, length) == 0);
    free(bytes);
    assert(hg_raft_command_decode(golden, sizeof(golden), &output) == 0);
    assert(output.u.delete_inode.inode_id == UINT64_MAX && output.u.delete_inode.version == 0);
    input.u.delete_inode.flags = UINT32_MAX;
    assert(hg_raft_command_encode(&input, &bytes, &length) == 0);
    assert(hg_raft_command_decode(bytes, length, &output) == 0);
    assert(output.u.delete_inode.flags == UINT32_MAX);
    free(bytes);
    sample_command(&input, HG_OP_PUT_INODE);
    input.u.inode.inode.i_version = input.u.inode.inode.i_flags = input.u.inode.inode.i_links = UINT8_MAX;
    assert(hg_raft_command_encode(&input, &bytes, &length) == 0);
    /* volume, inode, version precede the explicitly encoded inode fields. */
    size_t start = 16 + 24;
    assert(bytes[start + 14] == 1 && bytes[start + 15] == 2); /* i_ino begins here */
    assert(bytes[start + 22] == 255 && bytes[start + 23] == 255); /* uid u16 */
    free(bytes);
    /* Native reserved bytes and inactive union bytes never affect the wire. */
    sample_command(&input, HG_OP_DELETE_INODE);
    assert(hg_raft_command_encode(&input, &bytes, &length) == 0);
    memset(input.reserved, 0xa5, sizeof(input.reserved));
    input.u.delete_inode.reserved = UINT32_MAX;
    memset((uint8_t *)&input.u + sizeof(input.u.delete_inode), 0x5a,
           sizeof(input.u) - sizeof(input.u.delete_inode));
    uint8_t *again; size_t length2;
    assert(hg_raft_command_encode(&input, &again, &length2) == 0);
    assert(length == length2 && memcmp(bytes, again, length) == 0);
    free(bytes); free(again);
    puts("PASS independent golden vector, u16/u32/u64 boundaries, LE inode adapter and native padding isolation");
}

static void malformed(void)
{
    struct RaftCmd cmd;
    sample_command(&cmd, HG_OP_PUT_SETTING);
    uint8_t *bytes; size_t length;
    assert(hg_raft_command_encode(&cmd, &bytes, &length) == 0);
    bytes[5] = 0; bad(bytes, length, -EPROTONOSUPPORT); bytes[5] = 1;
    bytes[4] = 1; bad(bytes, length, -EPROTONOSUPPORT); bytes[4] = 0;
    bytes[6] = 1; bad(bytes, length, -EOPNOTSUPP); bytes[6] = 0;
    uint8_t opcode = bytes[7]; bytes[7] = 255; bad(bytes, length, -EOPNOTSUPP); bytes[7] = opcode;
    bytes[15] = 1; bad(bytes, length, -EBADMSG); bytes[15] = 0;
    bytes[0] = 9; bad(bytes, length, -EPROTONOSUPPORT); bytes[0] = 'H';
    bytes[8] = 1; bad(bytes, length, -E2BIG); bytes[8] = 0;
    bytes[28] = 255; bad(bytes, length, -EBADMSG); bytes[28] = 0;
    bytes[30] = 0; bad(bytes, length, -EBADMSG); bytes[30] = 's';
    /* Overlong payload with both envelope and actual length enlarged. */
    uint8_t extended[HG_RAFT_COMMAND_MAX_SIZE + 1] = {0};
    memcpy(extended, bytes, length); extended[11]++;
    bad(extended, length + 1, -EBADMSG);
    bad(extended, sizeof(extended), -E2BIG);
    free(bytes);
    const uint8_t legacy_op9[64] = {9};
    bad(legacy_op9, sizeof(legacy_op9), -EPROTONOSUPPORT);
    for (uint8_t op = 0; op != 255; ++op) {
        if (hg_raft_opcode_name(op)) continue;
        memset(&cmd, 0, sizeof(cmd)); cmd.op_type = op;
        bytes = (void *)1; length = 1;
        assert(hg_raft_command_encode(&cmd, &bytes, &length) == -EOPNOTSUPP);
        assert(bytes == NULL && length == 0);
    }
    sample_command(&cmd, HG_OP_ATOMIC_RENAME);
    cmd.u.atomic_rename.src_name_len = 257;
    assert(hg_raft_command_validate(&cmd) != 0);
    cmd.u.atomic_rename.src_name_len = UINT32_MAX;
    assert(hg_raft_command_validate(&cmd) != 0);
    cmd.u.atomic_rename.src_name_len = 0;
    assert(hg_raft_command_validate(&cmd) != 0);
    sample_command(&cmd, HG_OP_PUT_DIRENT);
    assert(hg_raft_command_encode(&cmd, &bytes, &length) == 0);
    bytes[52] = 0xff; bad(bytes, length, -EBADMSG); free(bytes);
    cmd.u.dirent.dirent.name[0] = '/'; assert(hg_raft_command_validate(&cmd) != 0);
    memset(cmd.u.dirent.dirent.name, 'x', sizeof(cmd.u.dirent.dirent.name));
    cmd.u.dirent.dirent.name_len = 256; assert(hg_raft_command_validate(&cmd) == 0);
    sample_command(&cmd, HG_OP_PUT_SETTING);
    memset(cmd.u.setting.key, 'x', sizeof(cmd.u.setting.key));
    assert(hg_raft_command_validate(&cmd) == -EINVAL);
    cmd.u.setting.key[sizeof(cmd.u.setting.key) - 1] = 0;
    assert(hg_raft_command_validate(&cmd) == 0);
    sample_command(&cmd, HG_OP_PUT_INODE);
    cmd.u.inode.fp_index = 128; assert(hg_raft_command_validate(&cmd) == -EINVAL);
    cmd.u.inode.fp_index = 0;
    cmd.u.inode.inode.i_hash_count = htole16(129); assert(hg_raft_command_validate(&cmd) == -EINVAL);
    cmd.u.inode.inode.i_hash_count = 0;
    cmd.u.inode.inode.i_hash_head = htole16(128); assert(hg_raft_command_validate(&cmd) == -EINVAL);
    sample_command(&cmd, HG_OP_PUT_INODE);
    ++cmd.u.inode.inode_id; assert(hg_raft_command_validate(&cmd) == -EINVAL);
    sample_command(&cmd, HG_OP_PUT_BLOCK);
    cmd.u.block.hash_algo = 255; assert(hg_raft_command_validate(&cmd) == -EOPNOTSUPP);
    sample_command(&cmd, HG_OP_PUT_JOIN_NODE);
    cmd.u.join_sec.raft_replay = -1; assert(hg_raft_command_validate(&cmd) == -EINVAL);
    sample_command(&cmd, HG_OP_STORAGE_NODE_UPDATE);
    cmd.u.storage_update.node.online = 2; assert(hg_raft_command_validate(&cmd) == -EINVAL);
    sample_command(&cmd, HG_OP_NEW_TOKEN);
    assert(hg_raft_command_encode(&cmd, &bytes, &length) == 0);
    /* 24 fixed bytes, two length-delimited 6-byte strings, then cluster_id. */
    bytes[16 + 24 + 8 + 8 + 8] = 2;
    bad(bytes, length, -EBADMSG); free(bytes);
    sample_command(&cmd, HG_OP_LEASE_MAKE);
    cmd.u.lease.timestamp_ms = 0; assert(hg_raft_command_validate(&cmd) == -EINVAL);
    cmd.u.lease.timestamp_ms = UINT64_MAX; assert(hg_raft_command_validate(&cmd) == -EINVAL);
    sample_command(&cmd, HG_OP_LEASE_MAKE);
    cmd.u.lease.mode = 3; assert(hg_raft_command_validate(&cmd) == -EINVAL);
    sample_command(&cmd, HG_OP_LEASE_RENEW);
    cmd.u.lease.timestamp_ms = 0; assert(hg_raft_command_validate(&cmd) == -EINVAL);
    sample_command(&cmd, HG_OP_SNAPSHOT_MARK);
    cmd.u.snapshot.magic = 0; assert(hg_raft_command_validate(&cmd) == -EINVAL);
    puts("PASS unsupported versions/opcodes, sizes, names, strings, enums and ambiguous unversioned opcode 9");
}

static void fuzz(void)
{
    uint8_t input[HG_RAFT_COMMAND_MAX_SIZE + 1];
    uint32_t state = 123;
    for (unsigned i = 0; i < 5000; ++i) {
        state = state * 1664525u + 1013904223u;
        size_t length = state % sizeof(input);
        for (size_t j = 0; j < length; ++j) {
            state = state * 1664525u + 1013904223u;
            input[j] = (uint8_t)(state >> 24);
        }
        bad(input, length, 0);
    }
    /* Mutate valid, deep payloads to exercise beyond magic/header rejection. */
    for (size_t i = 0; i < sizeof(sample_opcodes); ++i) {
        struct RaftCmd cmd, decoded;
        sample_command(&cmd, sample_opcodes[i]);
        uint8_t *bytes; size_t length;
        assert(hg_raft_command_encode(&cmd, &bytes, &length) == 0);
        for (unsigned j = 0; j < 200; ++j) {
            state = state * 1664525u + 1013904223u;
            size_t at = state % length;
            uint8_t saved = bytes[at]; bytes[at] ^= (uint8_t)(1u << (j % 8));
            int rc = hg_raft_command_decode(bytes, length, &decoded);
            if (rc) bad(bytes, length, rc);
            else {
                uint8_t *canonical; size_t size;
                assert(hg_raft_command_encode(&decoded, &canonical, &size) == 0);
                assert(size == length && memcmp(bytes, canonical, size) == 0);
                free(canonical);
            }
            bytes[at] = saved;
        }
        free(bytes);
    }
    puts("PASS 5,000 arbitrary frames and 7,200 valid-frame mutations; failures publish no output or callbacks");
}

static void metadata_batch_validation(void)
{
    struct RaftCmd cmd;uint8_t *bytes=NULL;size_t n=0;
    sample_command(&cmd,HG_OP_SETTINGS_TXN);
    assert(hg_raft_command_encode(&cmd,&bytes,&n)==0);
    uint8_t *copy=malloc(n);assert(copy);
    memcpy(copy,bytes,n);copy[32]=5;bad(copy,n,0);
    memcpy(copy,bytes,n);copy[33]=99;bad(copy,n,0);
    memcpy(copy,bytes,n);copy[34]=99;bad(copy,n,0);
    free(copy);free(bytes);
    cmd.u.settings_txn.count=0;assert(hg_raft_command_encode(&cmd,&bytes,&n)!=0);
    sample_command(&cmd,HG_OP_SETTINGS_TXN);cmd.u.settings_txn.request_length=129;
    assert(hg_raft_command_encode(&cmd,&bytes,&n)!=0);
    sample_command(&cmd,HG_OP_SETTINGS_TXN);strcpy(cmd.u.settings_txn.edits[1].key,"alpha");
    assert(hg_raft_command_encode(&cmd,&bytes,&n)!=0);
    sample_command(&cmd,HG_OP_SETTINGS_TXN);strcpy(cmd.u.settings_txn.edits[0].expected,"unused");
    assert(hg_raft_command_encode(&cmd,&bytes,&n)!=0);
    puts("PASS bounded canonical settings batches: counts, request IDs, actions/conditions and duplicate keys");
}

static void allocation_validation(void)
{
    struct RaftCmd cmd;uint8_t *bytes;size_t n;
    sample_command(&cmd,HG_OP_RESERVE_IDS_INTERNAL);cmd.u.allocation.kind=1;cmd.u.allocation.origin_volume_id=0;cmd.u.allocation.count=1;
    assert(!hg_raft_command_encode(&cmd,&bytes,&n));free(bytes);
    cmd.u.allocation.origin_volume_id=1;assert(hg_raft_command_encode(&cmd,&bytes,&n)<0);
    sample_command(&cmd,HG_OP_RESERVE_IDS_INTERNAL);cmd.u.allocation.origin_volume_id=0;assert(hg_raft_command_encode(&cmd,&bytes,&n)<0);
    sample_command(&cmd,HG_OP_RESERVE_IDS_INTERNAL);cmd.u.allocation.count=0;assert(hg_raft_command_encode(&cmd,&bytes,&n)<0);
    sample_command(&cmd,HG_OP_RESERVE_IDS_INTERNAL);cmd.u.allocation.kind=3;assert(hg_raft_command_encode(&cmd,&bytes,&n)<0);
    sample_command(&cmd,HG_OP_RESERVE_IDS_INTERNAL);cmd.u.allocation.cluster_id=0;assert(hg_raft_command_encode(&cmd,&bytes,&n)<0);
    sample_command(&cmd,HG_OP_RESERVE_IDS_INTERNAL);cmd.u.allocation.request_length=129;assert(hg_raft_command_encode(&cmd,&bytes,&n)<0);
    puts("PASS explicit allocation widths/scopes, reserved volume, kind, count and request validation");
}

int main(int argc, char **argv)
{
    bool vectors = argc == 2 && !strcmp(argv[1], "--vectors");
    roundtrips(vectors);
    if (!vectors) { allocation_validation(); metadata_batch_validation(); golden_and_boundaries(); malformed(); fuzz(); }
    return 0;
}
