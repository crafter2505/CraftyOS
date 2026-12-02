#include "vfs.h"
#include "kmalloc.h"
#include "kprintf.h"

#define VFS_PATH_MAX 4096
#define VFS_NAME_MAX 256

static struct vfs_mount *root_mount = 0;

static struct vfs_mount *mounts = 0;

static int vfs_is_mount_root(struct inode *inode) {
    return inode && inode->mount && inode->mount->root == inode;
}

void vfs_init(void) {
    root_mount = 0;
    mounts = 0;
    kprintf("  VFS: initialized\n");
}

int vfs_mount(const char *path, struct inode *root) {
    if (!path || !root) return -1;
    if (!(root->mode & S_IFDIR)) return -1;

    struct vfs_mount *m = (struct vfs_mount *)kmalloc(sizeof(struct vfs_mount));
    if (!m) return -1;

    int i = 0;
    while (path[i] && i < 255) {
        m->path[i] = path[i];
        i++;
    }
    m->path[i] = 0;

    m->root = root;
    m->next = 0;
    m->free_inode_data = 0;

    root->mount = m;

    if (path[0] == '/' && path[1] == 0) {
        root_mount = m;
    }

    if (!mounts) {
        mounts = m;
    } else {
        struct vfs_mount *last = mounts;
        while (last->next) last = last->next;
        last->next = m;
    }

    kprintf("  VFS: mounted '%s'\n", path);
    return 0;
}

void vfs_mount_set_free_hook(const char *path, void (*hook)(void *)) {
    for (struct vfs_mount *m = mounts; m; m = m->next) {
        int i = 0;
        while (m->path[i] && path[i] && m->path[i] == path[i]) i++;
        if (m->path[i] == 0 && path[i] == 0) {
            m->free_inode_data = hook;
            return;
        }
    }
}

struct inode *vfs_lookup(const char *path, struct cred *cred) {
    if (!path || !root_mount) return 0;
    if (!cred) return 0;

    struct inode *cur = root_mount->root;
    const char *rest = path;
    struct vfs_mount *m;
    struct vfs_mount *best = 0;
    uint64_t best_len = 0;

    for (m = mounts; m; m = m->next) {
        uint64_t len = 0;
        while (m->path[len] && path[len] && m->path[len] == path[len]) len++;
        if (m->path[len] == 0 && len > best_len &&
            (path[len] == 0 || path[len] == '/' ||
             (len > 0 && m->path[len - 1] == '/'))) {
            best = m;
            best_len = len;
        }
    }

    if (best && best_len > 0) {
        cur = best->root;
        rest = path + best_len;
    }

    if (rest[0] == 0) return cur;
    if (rest[0] == '/' && rest[1] == 0) return cur;

    if (*rest == '/') rest++;

    char name[256];

    while (*rest) {
        int n = 0;
        while (*rest && *rest != '/') {
            if (n < (int)sizeof(name) - 1) name[n++] = *rest;
            rest++;
        }
        name[n] = 0;
        while (*rest == '/') rest++;

        if (name[0] == 0) break;

        if (cred_check(cred, cur, CRED_X) != 0) {
            vfs_free_inode(cur);
            return 0;
        }
        if (!cur->i_op || !cur->i_op->lookup) {
            vfs_free_inode(cur);
            return 0;
        }

        struct inode *next = cur->i_op->lookup(cur, name);
        if (!next) {
            vfs_free_inode(cur);
            return 0;
        }
        next->mount = cur->mount;
        if (next != cur) vfs_free_inode(cur);
        cur = next;
    }

    return cur;
}

static int vfs_split_parent(const char *path, char *parent, char *name) {
    if (!path || !path[0] || !parent || !name) return -1;

    uint64_t len = 0;
    while (path[len] && len < VFS_PATH_MAX) len++;
    if (len == 0 || len >= VFS_PATH_MAX || path[len - 1] == '/') return -1;

    uint64_t slash = (uint64_t)-1;
    for (uint64_t i = 0; i < len; i++) {
        if (path[i] == '/') slash = i;
    }

    uint64_t name_start = slash == (uint64_t)-1 ? 0 : slash + 1;
    uint64_t name_len = len - name_start;
    if (name_len == 0 || name_len >= VFS_NAME_MAX) return -1;

    for (uint64_t i = 0; i < name_len; i++) name[i] = path[name_start + i];
    name[name_len] = 0;
    if (name_len == 1 && name[0] == '.') return -1;
    if (name_len == 2 && name[0] == '.' && name[1] == '.') return -1;

    if (slash == (uint64_t)-1 || slash == 0) {
        parent[0] = '/';
        parent[1] = 0;
    } else {
        for (uint64_t i = 0; i < slash; i++) parent[i] = path[i];
        parent[slash] = 0;
    }

    return 0;
}
struct file *vfs_open(const char *path, uint32_t flags, uint32_t mode, struct cred *cred) {
    if (!path || !cred || (flags & ~(uint32_t)O_KNOWN_MASK)) return 0;
    if ((flags & O_EXCL) && !(flags & O_CREAT)) return 0;
    if ((flags & O_CREAT) && (flags & O_DIRECTORY)) return 0;

    struct inode *inode = vfs_lookup(path, cred);

    if (inode && (flags & O_CREAT) && (flags & O_EXCL)) {
        vfs_free_inode(inode);
        return 0;
    }

    if (!inode && (flags & O_CREAT)) {
        char parent_path[VFS_PATH_MAX];
        char name[VFS_NAME_MAX];

        if (vfs_split_parent(path, parent_path, name) != 0) return 0;

        struct inode *parent = vfs_lookup(parent_path, cred);
        if (!parent) return 0;

        if (!(parent->mode & S_IFDIR) ||
            cred_check(cred, parent, CRED_W | CRED_X) != 0 ||
            !parent->i_op || !parent->i_op->create) {
            vfs_free_inode(parent);
            return 0;
        }

        uint32_t create_mode = mode & ~cred->umask & 0777;
        int rc = parent->i_op->create(parent, name, create_mode,
                                      cred->euid, cred->egid, &inode);
        if (rc != 0 || !inode) {
            vfs_free_inode(parent);
            return 0;
        }

        inode->mount = parent->mount;
        vfs_free_inode(parent);
    }

    if (!inode) return 0;

    uint32_t want;
    switch (flags & O_ACCMODE) {
    case O_RDONLY: want = CRED_R; break;
    case O_WRONLY: want = CRED_W; break;
    case O_RDWR:   want = CRED_R | CRED_W; break;
    default:
        vfs_free_inode(inode);
        return 0;
    }

    if (flags & O_TRUNC) want |= CRED_W;
    if (cred_check(cred, inode, want) != 0) {
        vfs_free_inode(inode);
        return 0;
    }

    if ((flags & O_DIRECTORY) && !(inode->mode & S_IFDIR)) {
        vfs_free_inode(inode);
        return 0;
    }
    if (!(flags & O_DIRECTORY) && (inode->mode & S_IFDIR)) {
        vfs_free_inode(inode);
        return 0;
    }

    struct file *file = (struct file *)kmalloc(sizeof(*file));
    if (!file) {
        vfs_free_inode(inode);
        return 0;
    }

    if (flags & O_TRUNC) {
        if (!inode->i_op || !inode->i_op->truncate ||
            inode->i_op->truncate(inode, 0) != 0) {
            kfree(file);
            vfs_free_inode(inode);
            return 0;
        }
    }

    file->inode = inode;
    file->pos = 0;
    file->flags = flags;
    file->refcount = 1;
    inode->refcount++;

    return file;
}

int vfs_mkdir(const char *path, uint32_t mode, struct cred *cred) {
    if (!path || !cred) return -1;

    char parent_path[VFS_PATH_MAX];
    char name[VFS_NAME_MAX];
    if (vfs_split_parent(path, parent_path, name) != 0) return -1;

    struct inode *parent = vfs_lookup(parent_path, cred);
    if (!parent) return -1;

    if (!(parent->mode & S_IFDIR) ||
        cred_check(cred, parent, CRED_W | CRED_X) != 0 ||
        !parent->i_op || !parent->i_op->mkdir) {
        vfs_free_inode(parent);
        return -1;
    }

    uint32_t create_mode = mode & ~cred->umask & 0777;
    int rc = parent->i_op->mkdir(parent, name, create_mode,
                                 cred->euid, cred->egid);
    vfs_free_inode(parent);
    return rc;
}

int vfs_unlink(const char *path, struct cred *cred) {
    if (!path || !cred) return -1;

    char parent_path[VFS_PATH_MAX];
    char name[VFS_NAME_MAX];
    if (vfs_split_parent(path, parent_path, name) != 0) return -1;

    struct inode *target = vfs_lookup(path, cred);
    if (!target) return -1;
    if (vfs_is_mount_root(target)) {
        vfs_free_inode(target);
        return -1;
    }
    vfs_free_inode(target);

    struct inode *parent = vfs_lookup(parent_path, cred);
    if (!parent) return -1;

    if (!(parent->mode & S_IFDIR) ||
        cred_check(cred, parent, CRED_W | CRED_X) != 0 ||
        !parent->i_op || !parent->i_op->unlink) {
        vfs_free_inode(parent);
        return -1;
    }

    int rc = parent->i_op->unlink(parent, name);
    vfs_free_inode(parent);
    return rc;
}

static int vfs_setattr(struct inode *inode, const struct iattr *attr) {
    if (!inode || !attr || (attr->valid & ~VFS_ATTR_ALL)) return -1;
    if (!inode->i_op || !inode->i_op->setattr) return -1;

    return inode->i_op->setattr(inode, attr);
}

int vfs_chmod(const char *path, mode_t mode, struct cred *cred) {
    if (!path || !cred || (mode & ~0777u)) return -1;

    struct inode *inode = vfs_lookup(path, cred);
    if (!inode) return -1;

    if (cred->euid != 0 && cred->euid != inode->uid) {
        vfs_free_inode(inode);
        return -1;
    }

    /*
     * TODO: support setuid, setgid, and sticky bits after their
     * execution and directory semantics are implemented.
     */
    struct iattr attr = {
        .valid = VFS_ATTR_MODE,
        .mode = mode,
        .uid = 0,
        .gid = 0,
    };

    int rc = vfs_setattr(inode, &attr);
    vfs_free_inode(inode);
    return rc;
}

int vfs_chown(const char *path, uid_t uid, gid_t gid, struct cred *cred) {
    if (!path || !cred) return -1;

    struct inode *inode = vfs_lookup(path, cred);
    if (!inode) return -1;

    if (cred->euid != 0) {
        if (cred->euid != inode->uid ||
            uid != (uid_t)-1 ||
            (gid != (gid_t)-1 && gid != cred->egid)) {
            vfs_free_inode(inode);
            return -1;
        }
    }

    if (uid == (uid_t)-1 && gid == (gid_t)-1) {
        vfs_free_inode(inode);
        return 0;
    }

    struct iattr attr = {
        .valid = 0,
        .mode = 0,
        .uid = uid,
        .gid = gid,
    };

    if (uid != (uid_t)-1) attr.valid |= VFS_ATTR_UID;
    if (gid != (gid_t)-1) attr.valid |= VFS_ATTR_GID;

    int rc = vfs_setattr(inode, &attr);
    vfs_free_inode(inode);
    return rc;
}

int vfs_read(struct file *f, void *buf, uint64_t count) {
    if (!f || !f->inode || !buf) return -1;
    if ((f->flags & 3) == O_WRONLY) return -1;
    if (!f->inode->f_op || !f->inode->f_op->read) return -1;
    return f->inode->f_op->read(f, buf, count);
}

int vfs_write(struct file *f, const void *buf, uint64_t count) {
    if (!f || !f->inode || !buf) return -1;
    if ((f->flags & 3) == O_RDONLY) return -1;
    if (!f->inode->f_op || !f->inode->f_op->write) return -1;
    return f->inode->f_op->write(f, buf, count);
}

int vfs_ioctl(struct file *f, uint64_t request, void *arg) {
    if (!f || !f->inode) return -1;
    if (!f->inode->f_op || !f->inode->f_op->ioctl) return -1;
    return f->inode->f_op->ioctl(f, request, arg);
}

int vfs_close(struct file *f) {
    if (!f) return -1;
    if (f->inode) {
        if (f->inode->f_op && f->inode->f_op->close) {
            f->inode->f_op->close(f);
        }
        if (f->inode->refcount > 0) f->inode->refcount--;
        if (f->inode->refcount == 0) vfs_free_inode(f->inode);
    }
    kfree(f);
    return 0;
}

uint64_t vfs_seek(struct file *f, uint64_t offset, int whence) {
    if (!f || !f->inode) return (uint64_t)-1;

    if (f->inode->f_op && f->inode->f_op->seek) {
        return f->inode->f_op->seek(f, offset, whence);
    }

    uint64_t new_pos;
    if (whence == SEEK_SET)      new_pos = offset;
    else if (whence == SEEK_CUR) new_pos = f->pos + offset;
    else if (whence == SEEK_END) new_pos = f->inode->size + offset;
    else return (uint64_t)-1;

    if (new_pos > f->inode->size) new_pos = f->inode->size;
    f->pos = new_pos;
    return new_pos;
}

int vfs_readdir(struct inode *dir, uint64_t index, char *out_name, uint64_t name_len, struct cred *cred) {
    if (!dir || !out_name || name_len == 0 || !cred) return -1;
    if (!(dir->mode & S_IFDIR)) return -1;
    if (!dir->i_op || !dir->i_op->readdir) return -1;

    if (cred_check(cred, dir, CRED_R) != 0) return -1;
    return dir->i_op->readdir(dir, index, out_name, name_len);
}

int vfs_stat(const char *path, struct vfs_stat *out, struct cred *cred) {
    if (!path || !out || !cred) return -1;
    struct inode *i = vfs_lookup(path, cred);
    if (!i) return -1;
    out->size  = i->size;
    out->mode  = i->mode;
    out->uid   = i->uid;
    out->gid   = i->gid;
    out->mtime = i->mtime;
    out->atime = i->atime;
    out->ctime = i->ctime;
    vfs_free_inode(i);
    return 0;
}

int vfs_fstat(struct file *f, struct vfs_stat *out) {
    if (!f || !f->inode || !out) return -1;
    struct inode *i = f->inode;
    out->size  = i->size;
    out->mode  = i->mode;
    out->uid   = i->uid;
    out->gid   = i->gid;
    out->mtime = i->mtime;
    out->atime = i->atime;
    out->ctime = i->ctime;
    return 0;
}

struct inode *vfs_alloc_inode(void) {
    struct inode *i = (struct inode *)kmalloc(sizeof(struct inode));
    if (!i) return 0;
    uint8_t *p = (uint8_t *)i;
    for (unsigned long j = 0; j < sizeof(struct inode); j++) p[j] = 0;
    return i;
}

void vfs_free_inode(struct inode *i) {
    if (!i) return;
    if (vfs_is_mount_root(i)) return;
    if (i->i_op && i->i_op->release) i->i_op->release(i);
    if (i->fs_data && i->mount && i->mount->free_inode_data) {
        i->mount->free_inode_data(i->fs_data);
        i->fs_data = 0;
    }
    kfree(i);
}
