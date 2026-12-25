// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#include <erofs/blobchunk.h>
#include <erofs/err.h>

// The pinned mkfs frontend also references tar imports and external blob
// stores. Kairna only builds from directories. Exclude blobchunk.c and its
// GPL-2.0-only hashmap dependency, and refuse those optional writer paths.
int erofs_blob_init(const char *path, erofs_off_t size) { return -EOPNOTSUPP; }
int erofs_mkfs_dump_blobs(struct erofs_sb_info *sbi) { return -EOPNOTSUPP; }
int erofs_blob_write_chunked_file(struct erofs_inode *inode, int fd, erofs_off_t off)
{
    return -EOPNOTSUPP;
}
int erofs_write_chunk_indexes(struct erofs_inode *inode, struct erofs_vfile *vf, erofs_off_t off)
{
    return -EOPNOTSUPP;
}
int tarerofs_write_chunkes(struct erofs_inode *inode, erofs_off_t off) { return -EOPNOTSUPP; }
int erofs_write_zero_inode(struct erofs_inode *inode) { return -EOPNOTSUPP; }
struct erofs_blobchunk *erofs_get_unhashed_chunk(unsigned int device, erofs_blk_t block,
                                                erofs_off_t offset)
{
    return ERR_PTR(-EOPNOTSUPP);
}
void erofs_inode_fixup_chunkformat(struct erofs_inode *inode) { }
void erofs_blob_exit(void) { }
