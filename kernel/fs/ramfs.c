#include "ramfs.h"
#include "kmalloc.h"
#include "kprintf.h"
#include "spinlock.h"

struct ramfs_node {
    struct ramfs_node *parent;
    struct ramfs_node *first_child;
    struct ramfs_node *next_sibling;
    char name[256];
    uint8_t is_dir;
    uint32_t mode;
    uint32_t uid;
    uint32_t gid;
    uint8_t *data;
    uint64_t size;
    uint64_t capacity;
    uint32_t inode_refs;
    uint8_t unlinked;
    struct spinlock lock;
};

static struct ramfs_node *root_node;
static uint64_t next_ino = 1;

static struct ramfs_node *inode_node(struct inode *inode);
static struct ramfs_node *node_alloc(const char *name, int is_dir, uint32_t mode, uint32_t uid, uint32_t gid);
static int valid_name(const char *name);
static void node_attach(struct ramfs_node *parent, struct ramfs_node *child);
static struct ramfs_node *node_find(struct ramfs_node *parent, const char *name);
static void node_free_recursive(struct ramfs_node *node);
static void inode_fill_locked(struct inode *inode, struct ramfs_node *node);
static struct inode *ramfs_make_inode(struct ramfs_node *node);
static struct inode *ramfs_lookup(struct inode *dir, const char *name);
static int ramfs_readdir(struct inode *dir, uint64_t index, char *out_name, uint64_t name_len);
static int create_node(struct inode *dir, const char *name, int is_dir, uint32_t mode, uint32_t uid, uint32_t gid);
static int ramfs_create_op(struct inode *dir, const char *name, uint32_t mode, uid_t uid, gid_t gid, struct inode **out);
static int ramfs_mkdir_op(struct inode *dir, const char *name, uint32_t mode, uid_t uid, gid_t gid);
static int ramfs_unlink_op(struct inode *dir, const char *name);
static int node_reserve_locked(struct ramfs_node *node, uint64_t needed);
static int ramfs_truncate(struct inode *inode, uint64_t size);
static void ramfs_release_inode(struct inode *inode);
static int ramfs_read(struct file *file, void *buf, uint64_t count);
static int ramfs_write(struct file *file, const void *buf, uint64_t count);
static uint64_t ramfs_seek(struct file *file, uint64_t offset, int whence);
static int ramfs_setattr(struct inode *inode, const struct iattr *attr);

static struct inode_operations ramfs_i_op = {
    .lookup = ramfs_lookup,
    .readdir = ramfs_readdir,
    .create = ramfs_create_op,
    .mkdir = ramfs_mkdir_op,
    .unlink = ramfs_unlink_op,
    .truncate = ramfs_truncate,
    .release = ramfs_release_inode,
    .setattr = ramfs_setattr,
};

static struct file_operations ramfs_f_op = {
    .read = ramfs_read,
    .write = ramfs_write,
    .seek = ramfs_seek,
    .close = 0,
};

static struct ramfs_node *inode_node(struct inode *inode) {
    if (!inode || inode->i_op != &ramfs_i_op) return 0;
    return (struct ramfs_node *)inode->fs_data;
}

static struct ramfs_node *node_alloc(const char *name, int is_dir, uint32_t mode, uint32_t uid, uint32_t gid) {
    if (!name) return 0;

    int len = 0;
    while (len < 256 && name[len]) len++;
    if (len == 256) return 0;

    struct ramfs_node *node = (struct ramfs_node *)kmalloc(sizeof(*node));
    if (!node) return 0;

    uint8_t *bytes = (uint8_t *)node;
    for (uint64_t i = 0; i < sizeof(*node); i++) bytes[i] = 0;

    for (int i = 0; i <= len; i++) node->name[i] = name[i];
    node->is_dir = is_dir ? 1 : 0;
    node->mode = mode & 0777;
    node->uid = uid;
    node->gid = gid;
    return node;
}

static int valid_name(const char *name) {
    if (!name || !name[0]) return 0;
    if (name[0] == '.' && (!name[1] || (name[1] == '.' && !name[2]))) return 0;

    int len = 0;
    while (name[len]) {
        if (name[len] == '/') return 0;
        if (++len >= 256) return 0;
    }
    return 1;
}

static void node_attach(struct ramfs_node *parent, struct ramfs_node *child) {
    child->parent = parent;
    child->next_sibling = 0;

    if (!parent->first_child) {
        parent->first_child = child;
        return;
    }

    struct ramfs_node *tail = parent->first_child;
    while (tail->next_sibling) tail = tail->next_sibling;
    tail->next_sibling = child;
}

static struct ramfs_node *node_find(struct ramfs_node *parent, const char *name) {
    if (!parent || !name) return 0;

    for (struct ramfs_node *child = parent->first_child; child; child = child->next_sibling) {
        int i = 0;
        while (child->name[i] && name[i] && child->name[i] == name[i]) i++;
        if (!child->name[i] && !name[i]) return child;
    }
    return 0;
}

static void node_free_recursive(struct ramfs_node *node) {
    if (!node) return;

    struct ramfs_node *child = node->first_child;
    while (child) {
        struct ramfs_node *next = child->next_sibling;
        node_free_recursive(child);
        child = next;
    }

    if (node->data) kfree(node->data);
    kfree(node);
}

static void inode_fill_locked(struct inode *inode, struct ramfs_node *node) {
    inode->ino = __atomic_fetch_add(&next_ino, 1, __ATOMIC_RELAXED);
    inode->mode = (node->is_dir ? S_IFDIR : S_IFREG) | node->mode;
    inode->uid = node->uid;
    inode->gid = node->gid;
    inode->size = node->size;
    inode->nlink = node->is_dir ? 2 : 1;
    inode->i_op = &ramfs_i_op;
    inode->f_op = &ramfs_f_op;
    inode->fs_data = node;
}

static struct inode *ramfs_make_inode(struct ramfs_node *node) {
    if (!node) return 0;

    struct inode *inode = vfs_alloc_inode();
    if (!inode) return 0;

    irq_flags_t flags = spin_lock_irqsave(&node->lock);
    if (node->unlinked) {
        spin_unlock_irqrestore(&node->lock, flags);
        vfs_free_inode(inode);
        return 0;
    }

    node->inode_refs++;
    inode_fill_locked(inode, node);
    spin_unlock_irqrestore(&node->lock, flags);
    return inode;
}

static void ramfs_release_inode(struct inode *inode) {
    struct ramfs_node *node = inode_node(inode);
    if (!node) return;

    irq_flags_t flags = spin_lock_irqsave(&node->lock);
    if (node->inode_refs == 0) {
        spin_unlock_irqrestore(&node->lock, flags);
        return;
    }

    node->inode_refs--;
    int free_node = node->unlinked && node->inode_refs == 0;
    spin_unlock_irqrestore(&node->lock, flags);

    if (free_node) node_free_recursive(node);
}

static struct inode *ramfs_lookup(struct inode *dir, const char *name) {
    struct ramfs_node *parent = inode_node(dir);
    if (!parent || !parent->is_dir || !valid_name(name)) return 0;

    irq_flags_t flags = spin_lock_irqsave(&parent->lock);
    struct ramfs_node *child = node_find(parent, name);
    struct inode *inode = child ? ramfs_make_inode(child) : 0;
    spin_unlock_irqrestore(&parent->lock, flags);
    return inode;
}

static int ramfs_readdir(struct inode *dir, uint64_t index, char *out_name, uint64_t name_len) {
    struct ramfs_node *node = inode_node(dir);
    if (!node || !node->is_dir || !out_name || !name_len) return -1;

    irq_flags_t flags = spin_lock_irqsave(&node->lock);
    uint64_t seen = 0;

    for (struct ramfs_node *child = node->first_child; child; child = child->next_sibling) {
        if (seen++ != index) continue;

        uint64_t i = 0;
        while (child->name[i] && i + 1 < name_len) {
            out_name[i] = child->name[i];
            i++;
        }
        out_name[i] = 0;
        spin_unlock_irqrestore(&node->lock, flags);
        return (int)i;
    }

    spin_unlock_irqrestore(&node->lock, flags);
    return 0;
}

static int create_node(struct inode *dir, const char *name, int is_dir, uint32_t mode, uint32_t uid, uint32_t gid) {
    struct ramfs_node *parent = inode_node(dir);
    if (!parent || !parent->is_dir || !valid_name(name)) return -1;

    struct ramfs_node *node = node_alloc(name, is_dir, mode, uid, gid);
    if (!node) return -1;

    irq_flags_t flags = spin_lock_irqsave(&parent->lock);
    if (node_find(parent, name)) {
        spin_unlock_irqrestore(&parent->lock, flags);
        node_free_recursive(node);
        return -1;
    }

    node_attach(parent, node);
    spin_unlock_irqrestore(&parent->lock, flags);
    return 0;
}

int ramfs_mkdir(struct inode *parent, const char *name, uint32_t mode, uint32_t uid, uint32_t gid) {
    return create_node(parent, name, 1, mode, uid, gid);
}

int ramfs_create(struct inode *parent, const char *name, uint32_t mode, uint32_t uid, uint32_t gid) {
    return create_node(parent, name, 0, mode, uid, gid);
}

static int ramfs_create_op(struct inode *dir, const char *name, uint32_t mode, uid_t uid, gid_t gid, struct inode **out) {
    struct ramfs_node *parent = inode_node(dir);
    if (!out || !parent || !parent->is_dir || !valid_name(name)) return -1;
    *out = 0;

    struct ramfs_node *node = node_alloc(name, 0, mode, uid, gid);
    if (!node) return -1;

    struct inode *inode = vfs_alloc_inode();
    if (!inode) {
        node_free_recursive(node);
        return -1;
    }

    irq_flags_t parent_flags = spin_lock_irqsave(&parent->lock);
    if (node_find(parent, name)) {
        spin_unlock_irqrestore(&parent->lock, parent_flags);
        vfs_free_inode(inode);
        node_free_recursive(node);
        return -1;
    }

    irq_flags_t node_flags = spin_lock_irqsave(&node->lock);
    node->inode_refs = 1;
    inode_fill_locked(inode, node);
    node_attach(parent, node);
    spin_unlock_irqrestore(&node->lock, node_flags);
    spin_unlock_irqrestore(&parent->lock, parent_flags);

    *out = inode;
    return 0;
}

static int ramfs_mkdir_op(struct inode *dir, const char *name, uint32_t mode, uid_t uid, gid_t gid) {
    return create_node(dir, name, 1, mode, uid, gid);
}

static int ramfs_unlink_op(struct inode *dir, const char *name) {
    struct ramfs_node *parent = inode_node(dir);
    if (!parent || !parent->is_dir || !valid_name(name)) return -1;

    irq_flags_t parent_flags = spin_lock_irqsave(&parent->lock);
    struct ramfs_node *prev = 0;
    struct ramfs_node *child = parent->first_child;

    while (child) {
        int i = 0;
        while (child->name[i] && name[i] && child->name[i] == name[i]) i++;
        if (!child->name[i] && !name[i]) break;
        prev = child;
        child = child->next_sibling;
    }

    if (!child) {
        spin_unlock_irqrestore(&parent->lock, parent_flags);
        return -1;
    }

    irq_flags_t child_flags = spin_lock_irqsave(&child->lock);
    if (child->is_dir || child->first_child) {
        spin_unlock_irqrestore(&child->lock, child_flags);
        spin_unlock_irqrestore(&parent->lock, parent_flags);
        return -1;
    }

    if (prev) prev->next_sibling = child->next_sibling;
    else parent->first_child = child->next_sibling;

    child->parent = 0;
    child->next_sibling = 0;
    child->unlinked = 1;
    int free_node = child->inode_refs == 0;

    spin_unlock_irqrestore(&child->lock, child_flags);
    spin_unlock_irqrestore(&parent->lock, parent_flags);

    if (free_node) node_free_recursive(child);
    return 0;
}

static int node_reserve_locked(struct ramfs_node *node, uint64_t needed) {
    if (needed <= node->capacity) return 0;

    uint64_t capacity = node->capacity ? node->capacity : 256;
    while (capacity < needed) {
        if (capacity > (uint64_t)-1 / 2) {
            capacity = needed;
            break;
        }
        capacity *= 2;
    }

    uint8_t *data = (uint8_t *)kmalloc(capacity);
    if (!data) return -1;

    for (uint64_t i = 0; i < node->size; i++) data[i] = node->data[i];
    for (uint64_t i = node->size; i < capacity; i++) data[i] = 0;

    uint8_t *old_data = node->data;
    node->data = data;
    node->capacity = capacity;
    if (old_data) kfree(old_data);
    return 0;
}

static int ramfs_read(struct file *file, void *buf, uint64_t count) {
    if (!file || (!buf && count)) return -1;
    if (count == 0) return 0;

    struct ramfs_node *node = inode_node(file->inode);
    if (!node || node->is_dir) return -1;

    irq_flags_t flags = spin_lock_irqsave(&node->lock);
    if (file->pos >= node->size) {
        spin_unlock_irqrestore(&node->lock, flags);
        return 0;
    }

    uint64_t remaining = node->size - file->pos;
    uint64_t amount = count < remaining ? count : remaining;
    if (amount > 0x7FFFFFFF) {
        spin_unlock_irqrestore(&node->lock, flags);
        return -1;
    }

    for (uint64_t i = 0; i < amount; i++) {
        ((uint8_t *)buf)[i] = node->data[file->pos + i];
    }
    file->pos += amount;

    spin_unlock_irqrestore(&node->lock, flags);
    return (int)amount;
}

static int ramfs_write(struct file *file, const void *buf, uint64_t count) {
    if (!file || (!buf && count) || count > 0x7FFFFFFF) return -1;
    if (count == 0) return 0;

    struct ramfs_node *node = inode_node(file->inode);
    if (!node || node->is_dir) return -1;

    irq_flags_t flags = spin_lock_irqsave(&node->lock);
    if (file->flags & O_APPEND) file->pos = node->size;
    if (count > (uint64_t)-1 - file->pos) {
        spin_unlock_irqrestore(&node->lock, flags);
        return -1;
    }

    uint64_t end = file->pos + count;
    if (node_reserve_locked(node, end) != 0) {
        spin_unlock_irqrestore(&node->lock, flags);
        return -1;
    }

    for (uint64_t i = node->size; i < file->pos; i++) node->data[i] = 0;
    for (uint64_t i = 0; i < count; i++) {
        node->data[file->pos + i] = ((const uint8_t *)buf)[i];
    }

    file->pos = end;
    if (end > node->size) node->size = end;
    file->inode->size = node->size;

    spin_unlock_irqrestore(&node->lock, flags);
    return (int)count;
}

static int ramfs_truncate(struct inode *inode, uint64_t size) {
    struct ramfs_node *node = inode_node(inode);
    if (!node || node->is_dir) return -1;

    irq_flags_t flags = spin_lock_irqsave(&node->lock);
    if (size > node->size && node_reserve_locked(node, size) != 0) {
        spin_unlock_irqrestore(&node->lock, flags);
        return -1;
    }

    if (size > node->size) {
        for (uint64_t i = node->size; i < size; i++) node->data[i] = 0;
    } else {
        for (uint64_t i = size; i < node->size; i++) node->data[i] = 0;
    }

    node->size = size;
    inode->size = size;
    spin_unlock_irqrestore(&node->lock, flags);
    return 0;
}

static int ramfs_setattr(struct inode *inode, const struct iattr *attr) {
    struct ramfs_node *node = inode_node(inode);
    if (!node || !attr || (attr->valid & ~VFS_ATTR_ALL)) return -1;
    if((attr->valid & VFS_ATTR_MODE) && (attr->mode & ~0777u)) return -1;

    irq_flags_t flags = spin_lock_irqsave(&node->lock);

    uint32_t node_mode = (node->is_dir ? S_IFDIR : S_IFREG) | node->mode;
    uint32_t inode_mode = inode->mode & (S_IFMT | 0777);

    if (node->unlinked ||
        inode->uid != node->uid ||
        inode->gid != node->gid ||
        inode_mode != node_mode) {
        spin_unlock_irqrestore(&node->lock, flags);
        return -1;
    }

    if (attr->valid & VFS_ATTR_MODE) {
        node->mode = attr->mode & 0777;
        inode->mode = (inode->mode & S_IFMT) | node->mode;
    }
    if (attr->valid & VFS_ATTR_UID) {
        node->uid = attr->uid;
        inode->uid = attr->uid;
    }
    if (attr->valid & VFS_ATTR_GID) {
        node->gid = attr->gid;
        inode->gid = attr->gid;
    }

    spin_unlock_irqrestore(&node->lock, flags);
    return 0;
}

static uint64_t ramfs_seek(struct file *file, uint64_t offset, int whence) {
    if (!file) return (uint64_t)-1;

    struct ramfs_node *node = inode_node(file->inode);
    if (!node || node->is_dir) return (uint64_t)-1;

    irq_flags_t flags = spin_lock_irqsave(&node->lock);
    uint64_t position;

    if (whence == SEEK_SET) {
        position = offset;
    } else if (whence == SEEK_CUR) {
        if (offset > (uint64_t)-1 - file->pos) {
            spin_unlock_irqrestore(&node->lock, flags);
            return (uint64_t)-1;
        }
        position = file->pos + offset;
    } else if (whence == SEEK_END) {
        if (offset > (uint64_t)-1 - node->size) {
            spin_unlock_irqrestore(&node->lock, flags);
            return (uint64_t)-1;
        }
        position = node->size + offset;
    } else {
        spin_unlock_irqrestore(&node->lock, flags);
        return (uint64_t)-1;
    }

    if (position > node->size) position = node->size;
    file->pos = position;
    spin_unlock_irqrestore(&node->lock, flags);
    return position;
}

int ramfs_init(void) {
    if (root_node) return -1;

    struct ramfs_node *root = node_alloc("", 1, 0755, 0, 0);
    struct ramfs_node *etc = node_alloc("etc", 1, 0755, 0, 0);
    struct ramfs_node *home = node_alloc("home", 1, 0755, 0, 0);
    struct ramfs_node *dev = node_alloc("dev", 1, 0755, 0, 0);
    struct ramfs_node *version = node_alloc("version", 0, 0644, 0, 0);
    static const uint8_t version_text[] = "craftyOS 0.19.0\n";

    if (!root || !etc || !home || !dev || !version) {
        node_free_recursive(root);
        node_free_recursive(etc);
        node_free_recursive(home);
        node_free_recursive(dev);
        node_free_recursive(version);
        return -1;
    }

    version->data = (uint8_t *)kmalloc(sizeof(version_text) - 1);
    if (!version->data) {
        node_free_recursive(root);
        node_free_recursive(etc);
        node_free_recursive(home);
        node_free_recursive(dev);
        node_free_recursive(version);
        return -1;
    }
    for (uint64_t i = 0; i < sizeof(version_text) - 1; i++) version->data[i] = version_text[i];
    version->size = sizeof(version_text) - 1;
    version->capacity = version->size;

    node_attach(root, etc);
    node_attach(root, home);
    node_attach(root, dev);
    node_attach(etc, version);

    struct inode *root_inode = ramfs_make_inode(root);
    if (!root_inode) {
        node_free_recursive(root);
        return -1;
    }

    if (vfs_mount("/", root_inode) != 0) {
        vfs_free_inode(root_inode);
        node_free_recursive(root);
        return -1;
    }

    root_node = root;
    kprintf("  RAMFS: mounted at /\n");
    return 0;
}