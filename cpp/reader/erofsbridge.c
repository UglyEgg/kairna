// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#include "erofsbridge.h"
#include <erofs/config.h>
#include <erofs/dir.h>
#include <erofs/io.h>
#include <erofs/inode.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>

struct kairna_erofs { struct erofs_sb_info sb; int checking; };

// Comparison opens two handles in the same single-threaded reader process.
static unsigned int handles;

void kairna_erofs_close(struct kairna_erofs *fs)
{
    erofs_put_super(&fs->sb);
    erofs_dev_close(&fs->sb);
    if (!--handles) erofs_exit_configure();
    free(fs);
}

struct kairna_erofs *kairna_erofs_open(const char *path)
{
    struct kairna_erofs *fs = calloc(1, sizeof(*fs));
    if (!fs) return NULL;
    if (!handles++) erofs_init_configure();
    if (erofs_dev_open(&fs->sb, path, O_RDONLY)) goto fail;
    if (erofs_read_superblock(&fs->sb)) {
        erofs_dev_close(&fs->sb);
        goto fail;
    }
    struct erofs_inode root = { .sbi = &fs->sb };
    if (fs->sb.extra_devices || erofs_ilookup("/", &root) || !S_ISDIR(root.i_mode)) {
        kairna_erofs_close(fs);
        return NULL;
    }
    return fs;
fail:
    if (!--handles) erofs_exit_configure();
    free(fs);
    return NULL;
}

int kairna_erofs_verify(struct kairna_erofs *fs)
{
    if (erofs_sb_has_sb_chksum(&fs->sb) && erofs_superblock_csum_verify(&fs->sb))
        return -EBADMSG;
    fs->checking = 1;
    return 0;
}

struct listing {
    struct erofs_dir_context context;
    kairna_visit visit;
    void *data;
};

static int visit_entry(struct erofs_dir_context *ctx)
{
    if (ctx->dot_dotdot) return 0;
    struct listing *list = (struct listing *)ctx;
    struct erofs_inode child = { .sbi = ctx->dir->sbi, .nid = ctx->de_nid };
    int rc = erofs_read_inode_from_disk(&child);
    if (rc) return rc;
    if (ctx->de_ftype != EROFS_FT_UNKNOWN && ctx->de_ftype != erofs_mode_to_ftype(child.i_mode))
        return -EIO;
    return list->visit(list->data, ctx->dname, ctx->de_namelen, child.i_mode, child.i_size);
}

int kairna_erofs_list(struct kairna_erofs *fs, const char *path, kairna_visit visit, void *data)
{
    struct erofs_inode dir = { .sbi = &fs->sb };
    int rc = erofs_ilookup(path, &dir);
    if (rc || !S_ISDIR(dir.i_mode)) return rc ? rc : -ENOTDIR;
    struct listing list = { .context = { .dir = &dir, .cb = visit_entry },
                            .visit = visit, .data = data };
    return erofs_iterate_dir(&list.context, fs->checking);
}

int kairna_erofs_size(struct kairna_erofs *fs, const char *path, uint64_t *size)
{
    struct erofs_inode inode = { .sbi = &fs->sb };
    int rc = erofs_ilookup(path, &inode);
    if (rc) return rc;
    if (!S_ISREG(inode.i_mode)) return -EINVAL;
    *size = inode.i_size;
    return 0;
}

int kairna_erofs_read(struct kairna_erofs *fs, const char *path, void *buf, size_t len, uint64_t off)
{
    struct erofs_inode inode = { .sbi = &fs->sb };
    struct erofs_vfile file;
    int rc = erofs_ilookup(path, &inode);
    if (rc) return rc;
    if (!S_ISREG(inode.i_mode) || off > inode.i_size || len > inode.i_size - off) return -EINVAL;
    rc = erofs_iopen(&file, &inode);
    return rc ? rc : erofs_pread(&file, buf, len, off);
}

struct kairna_erofs_info kairna_erofs_metadata(struct kairna_erofs *fs)
{
    struct erofs_sb_info *sb = &fs->sb;
    return (struct kairna_erofs_info){
        .blocks = sb->total_blocks, .inodes = sb->inos,
        .created = sb->epoch + sb->build_time, .block_size = erofs_blksiz(sb),
        .checksum = erofs_sb_has_sb_chksum(sb), .fragments = erofs_sb_has_fragments(sb),
        .tail_packing = erofs_sb_has_ztailpacking(sb),
        .chunks = erofs_sb_has_chunked_file(sb)
    };
}

int kairna_erofs_stat(struct kairna_erofs *fs, const char *path, struct kairna_erofs_entry *entry)
{
    struct erofs_inode inode = { .sbi = &fs->sb };
    int rc = erofs_ilookup(path, &inode);
    if (rc) return rc;
    *entry = (struct kairna_erofs_entry){
        .nid = inode.nid, .size = inode.i_size, .mtime = inode.i_mtime, .nsec = inode.i_mtime_nsec,
        .mode = inode.i_mode, .links = inode.i_nlink, .uid = inode.i_uid, .gid = inode.i_gid,
        .device = (S_ISCHR(inode.i_mode) || S_ISBLK(inode.i_mode)) ? inode.u.i_rdev : 0
    };
    if (!S_ISLNK(inode.i_mode)) return 0;
    if (!inode.i_size || inode.i_size > sizeof(entry->target)) return -EINVAL;
    entry->length = inode.i_size;
    struct erofs_vfile file;
    rc = erofs_iopen(&file, &inode);
    return rc ? rc : erofs_pread(&file, entry->target, entry->length, 0);
}
