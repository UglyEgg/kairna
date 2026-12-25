// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#pragma once
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
// The engine shares libEROFS configuration across its read-only handles. No upstream structs cross this ABI.
struct kairna_erofs;
struct kairna_erofs_entry {
    uint64_t nid, mtime, size;
    uint32_t nsec, mode, links, length, uid, gid, device;
    char target[4096];
};
int kairna_erofs_verify(struct kairna_erofs *);
int kairna_erofs_stat(struct kairna_erofs *, const char *, struct kairna_erofs_entry *);
struct kairna_erofs_info {
    uint64_t blocks, inodes, created;
    uint32_t block_size;
    int checksum, fragments, tail_packing, chunks;
};
struct kairna_erofs_info kairna_erofs_metadata(struct kairna_erofs *);
typedef int (*kairna_visit)(void *, const char *, size_t, uint32_t, uint64_t);
struct kairna_erofs *kairna_erofs_open(const char *path);
void kairna_erofs_close(struct kairna_erofs *);
int kairna_erofs_list(struct kairna_erofs *, const char *, kairna_visit, void *);
int kairna_erofs_size(struct kairna_erofs *, const char *, uint64_t *);
int kairna_erofs_read(struct kairna_erofs *, const char *, void *, size_t, uint64_t);
#ifdef __cplusplus
}
#endif
