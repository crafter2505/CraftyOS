#ifndef RAMFS_H
#define RAMFS_H

#include "types.h"
#include "vfs.h"

int ramfs_init(void);
int ramfs_mkdir(struct inode *parent, const char *name,
                uint32_t mode, uint32_t uid, uint32_t gid);
int ramfs_create(struct inode *parent, const char *name,
                 uint32_t mode, uint32_t uid, uint32_t gid);

#endif