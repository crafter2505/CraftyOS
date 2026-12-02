#ifndef VFS_H
#define VFS_H

#include "types.h"
#include "cred.h"
#include <craftyos/fcntl.h>

#define S_IFMT   0170000
#define S_IFREG  0100000
#define S_IFDIR  0040000
#define S_IFCHR  0020000
#define S_IFBLK  0060000
#define S_IFIFO  0010000
#define S_IFLNK  0120000
#define S_IFSOCK 0140000

#define S_IRWXU  00700
#define S_IRUSR  00400
#define S_IWUSR  00200
#define S_IXUSR  00100
#define S_IRWXG  00070
#define S_IRGRP  00040
#define S_IWGRP  00020
#define S_IXGRP  00010
#define S_IRWXO  00007
#define S_IROTH  00004
#define S_IWOTH  00002
#define S_IXOTH  00001

#define VFS_ATTR_MODE 0x01u
#define VFS_ATTR_UID  0x02u
#define VFS_ATTR_GID  0x04u
#define VFS_ATTR_ALL  (VFS_ATTR_MODE | VFS_ATTR_UID | VFS_ATTR_GID)

struct inode;
struct file;
struct vfs_mount;
struct inode_operations;
struct file_operations;

struct file_operations {
    int (*read)(struct file *f, void *buf, uint64_t count);
    int (*write)(struct file *f, const void *buf, uint64_t count);
    uint64_t (*seek)(struct file *f, uint64_t offset, int whence);
    int (*close)(struct file *f);
    int (*ioctl)(struct file *f, uint64_t request, void *arg);
};

struct iattr {
    uint32_t valid;
    mode_t mode;
    uid_t uid;
    gid_t gid;
};

struct inode_operations {
    struct inode *(*lookup)(struct inode *dir, const char *name);
    int (*readdir)(struct inode *dir, uint64_t index, char *out_name, uint64_t name_len);
    int (*create)(struct inode *dir, const char *name, uint32_t mode, uid_t uid, gid_t gid, struct inode **out);
    int (*mkdir)(struct inode *dir, const char *name, uint32_t mode, uid_t uid, gid_t gid);
    int (*unlink)(struct inode *dir, const char *name);
    int (*truncate)(struct inode *inode, uint64_t size);
    int (*setattr)(struct inode *inode, const struct iattr *attr);
    void (*release)(struct inode *inode);
};


struct file {
    struct inode *inode;
    uint64_t pos;
    uint32_t flags;
    uint32_t refcount;
};


struct vfs_mount {
    struct inode *root;
    char path[256];
    struct vfs_mount *next;
    void (*free_inode_data)(void *);
};

struct inode {
    uint64_t ino;
    uint32_t mode;
    uint32_t uid;
    uint32_t gid;
    uint32_t _pad;
    uint64_t size;
    uint64_t nlink;
    uint64_t mtime;
    uint64_t atime;
    uint64_t ctime;

    struct inode_operations *i_op;
    struct file_operations  *f_op;

    void *fs_data;
    struct vfs_mount *mount;

    uint32_t refcount;
    uint32_t _pad2;
};

struct vfs_stat {
    uint64_t size;
    uint32_t mode;
    uint32_t uid;
    uint32_t gid;
    uint64_t mtime;
    uint64_t atime;
    uint64_t ctime;
};


int vfs_stat(const char *path, struct vfs_stat *out, struct cred *cred);
int vfs_fstat(struct file *f, struct vfs_stat *out);
void vfs_init(void);
int vfs_mount(const char *path, struct inode *root);
void vfs_mount_set_free_hook(const char *path, void (*hook)(void *));
struct inode *vfs_lookup(const char *path, struct cred *cred);
struct file *vfs_open(const char *path, uint32_t flags, uint32_t mode, struct cred *cred);
int vfs_mkdir(const char *path, uint32_t mode, struct cred *cred);
int vfs_unlink(const char *path, struct cred *cred);
int vfs_read(struct file *f, void *buf, uint64_t count);
int vfs_write(struct file *f, const void *buf, uint64_t count);
int vfs_ioctl(struct file *f, uint64_t request, void *arg);
int vfs_close(struct file *f);
uint64_t vfs_seek(struct file *f, uint64_t offset, int whence);
int vfs_readdir(struct inode *dir, uint64_t index,  char *out_name, uint64_t name_len, struct cred *cred);
struct inode *vfs_alloc_inode(void);
void vfs_free_inode(struct inode *i);
int vfs_chmod(const char *path, mode_t mode, struct cred *cred);
int vfs_chown(const char *path, uid_t uid, gid_t gid, struct cred *cred);

#endif
