/* Exercise the production directory iterator without loading a kernel module. */
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "hifs_shared_defs.h"

typedef uint32_t u32;
typedef uint64_t u64;
struct super_block { unsigned long s_blocksize; };
struct inode { struct super_block *i_sb; struct hifs_inode *i_private; unsigned i_mode; };
struct file { struct inode *inode; };
struct dir_context { loff_t pos; unsigned capacity; uint64_t seen; };
struct buffer_head { char *b_data; };
static struct buffer_head blocks[2];
static unsigned held;
static int fetch_error;
static bool read_error;
#define file_inode(file) ((file)->inode)
static void hifs_dir_epoch_touch(struct inode *inode) { (void)inode; }
static int hifs_fetch_block(struct super_block *sb, u64 block)
{
    (void)sb;
    assert(block == 10 || block == 20);
    return fetch_error;
}
static struct buffer_head *sb_bread(struct super_block *sb, u64 block)
{
    (void)sb;
    if (read_error)
        return NULL;
    ++held;
    return &blocks[block == 10 ? 0 : 1];
}
static void brelse(struct buffer_head *bh)
{
    assert(bh && held);
    --held;
}
static bool dir_emit(struct dir_context *ctx, const char *name, size_t len,
                     uint64_t ino, unsigned type)
{
    (void)type;
    if (!ctx->capacity)
        return false;
    assert(len == 1 && name[0] == 'x' && ino < 64);
    assert(!(ctx->seen & (UINT64_C(1) << ino)));
    ctx->seen |= UINT64_C(1) << ino;
    --ctx->capacity;
    return true;
}
#include "readdir_under_test.inc"

int main(void)
{
    struct super_block sb = {.s_blocksize = 4096};
    struct hifs_inode private_inode = {0};
    struct inode inode = {.i_sb = &sb, .i_private = &private_inode, .i_mode = S_IFDIR};
    struct file file = {.inode = &inode};
    struct dir_context ctx = {0};
    uint64_t expected = 0;
    size_t slots = sb.s_blocksize / sizeof(struct hifs_dir_entry);
    assert(slots * sizeof(struct hifs_dir_entry) < sb.s_blocksize);
    private_inode.extents[0].block_start = 10;
    private_inode.extents[0].block_count = 1;
    private_inode.extents[1].block_start = 20;
    private_inode.extents[1].block_count = 1;
    for (unsigned b = 0; b < 2; ++b) {
        blocks[b].b_data = calloc(1, sb.s_blocksize);
        assert(blocks[b].b_data);
        struct hifs_dir_entry *entries = (struct hifs_dir_entry *)blocks[b].b_data;
        for (size_t j = 0; j < slots; ++j) {
            entries[j].inode_nr = b * slots + j + 1;
            entries[j].name_len = 1;
            entries[j].name[0] = 'x';
            if (j == 3) /* Deleted entries must not hide later live entries. */
                entries[j].inode_nr = HIFS_EMPTY_ENTRY;
            else
                expected |= UINT64_C(1) << entries[j].inode_nr;
        }
    }
    for (unsigned calls = 0; ctx.pos < (loff_t)(2 * sb.s_blocksize); ++calls) {
        assert(calls < 64);
        ctx.capacity = 1; /* Simulate getdents() with a small userspace buffer. */
        assert(!hifs_readdir(&file, &ctx));
        assert(!held);
    }
    assert(ctx.seen == expected);
    assert(!hifs_readdir(&file, &ctx));
    assert(ctx.seen == expected && !held);
    ctx.pos = 0;
    struct hifs_dir_entry *first = (struct hifs_dir_entry *)blocks[0].b_data;
    first->name_len = sizeof(first->name) + 1;
    assert(hifs_readdir(&file, &ctx) == -EUCLEAN && !held);
    first->name_len = 1;
    fetch_error = -EIO;
    assert(hifs_readdir(&file, &ctx) == -EIO && !held);
    fetch_error = 0;
    read_error = true;
    assert(hifs_readdir(&file, &ctx) == -EIO && !held);
    ctx.pos = -1;
    assert(hifs_readdir(&file, &ctx) == -EINVAL);
    free(blocks[0].b_data);
    free(blocks[1].b_data);
    puts("PASS: directory bounds, resumable iteration, holes, malformed names and I/O errors");
    return 0;
}
