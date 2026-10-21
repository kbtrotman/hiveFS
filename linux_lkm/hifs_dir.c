/**
 * HiveFS
 *
 * Hive Mind Filesystem
 * By K. B. Trotman
 * License: GNU GPL as of 2023
 *
 */
#include "hifs.h"

int hifs_readdir(struct file *filp, struct dir_context *ctx)
{
    struct inode *inode = file_inode(filp);
    struct super_block *sb = inode->i_sb;
    struct hifs_inode *dinode = inode->i_private;
    loff_t block_pos = 0;
    size_t slots = sb->s_blocksize / sizeof(struct hifs_dir_entry);
    unsigned int i;

    if (!dinode || !S_ISDIR(inode->i_mode))
        return -ENOTDIR;
    if (ctx->pos < 0)
        return -EINVAL;
    hifs_dir_epoch_touch(inode);
    for (i = 0; i < HIFS_INODE_TSIZE; ++i) {
        const struct hifs_extent *ext = &dinode->extents[i];
        u32 n;
        for (n = 0; n < ext->block_count; ++n, block_pos += sb->s_blocksize) {
            u64 blk = (u64)ext->block_start + n;
            struct buffer_head *bh;
            size_t j;

            if (ctx->pos >= block_pos + (loff_t)sb->s_blocksize)
                continue;
            if (hifs_fetch_block(sb, blk) < 0)
                return -EIO;
            bh = sb_bread(sb, blk);
            if (!bh)
                return -EIO;
            j = (ctx->pos - block_pos) / sizeof(struct hifs_dir_entry);
            for (; j < slots; ++j) {
                const struct hifs_dir_entry *entry =
                    (const struct hifs_dir_entry *)bh->b_data + j;
                ctx->pos = block_pos + j * sizeof(*entry);
                if (entry->inode_nr != HIFS_EMPTY_ENTRY) {
                    if (!entry->name_len || entry->name_len > sizeof(entry->name)) {
                        brelse(bh);
                        return -EUCLEAN;
                    }
                    if (!dir_emit(ctx, entry->name, entry->name_len,
                                  entry->inode_nr, DT_UNKNOWN)) {
                        brelse(bh);
                        return 0;
                    }
                }
                ctx->pos += sizeof(*entry);
            }
            ctx->pos = block_pos + sb->s_blocksize;
            brelse(bh);
        }
    }
    return 0;
}
