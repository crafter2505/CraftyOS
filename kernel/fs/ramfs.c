#include "ramfs.h"
#include "kmalloc.h"
#include "kprintf.h"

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
};

static struct ramfs_node *root_node;
static uint64_t next_ino = 1;

static struct inode *ramfs_lookup(struct inode *dir, const char *name);
static int ramfs_readdir(struct inode *dir, uint64_t index,
                         char *out_name, uint64_t name_len);
static int ramfs_create_op(struct inode *dir, const char *name, uint32_t mode);
static int ramfs_unlink_op(struct inode *dir, const char *name);
static void ramfs_release_inode(struct inode *inode);
static int ramfs_read(struct file *f, void *buf, uint64_t count);
static int ramfs_write(struct file *f, const void *buf, uint64_t count);
static uint64_t ramfs_seek(struct file *f, uint64_t offset, int whence);

static struct inode_operations ramfs_i_op = {
    .lookup = ramfs_lookup,
    .readdir = ramfs_readdir,
    .create = ramfs_create_op,
    .unlink = ramfs_unlink_op,
    .release = ramfs_release_inode,
};

static struct file_operations ramfs_f_op = {
    .read = ramfs_read,
    .write = ramfs_write,
    .seek = ramfs_seek,
    .close = 0,
};

static struct ramfs_node *node_alloc(const char *name, int is_dir,
                                     uint32_t mode, uint32_t uid, uint32_t gid) {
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

static int node_set_data(struct ramfs_node *node, const uint8_t *data,
                         uint64_t size) {
    if (!node || node->is_dir || (!data && size)) return -1;
    if (!size) return 0;

    uint8_t *copy = (uint8_t *)kmalloc(size);
    if (!copy) return -1;
    for (uint64_t i = 0; i < size; i++) copy[i] = data[i];
    node->data = copy;
    node->size = size;
    node->capacity = size;
    return 0;
}

static int valid_name(const char *name) {
    if (!name || !name[0]) return 0;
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

static struct ramfs_node *node_find(struct ramfs_node *parent,
                                    const char *name) {
    if (!parent || !name) return 0;
    for (struct ramfs_node *child = parent->first_child; child;
         child = child->next_sibling) {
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

static struct ramfs_node *inode_node(struct inode *inode) {
    if (!inode || inode->i_op != &ramfs_i_op) return 0;
    return (struct ramfs_node *)inode->fs_data;
}

static struct inode *ramfs_make_inode(struct ramfs_node *node) {
    if (!node) return 0;
    struct inode *inode = vfs_alloc_inode();
    if (!inode) return 0;

    inode->ino = next_ino++;
    inode->mode = (node->is_dir ? S_IFDIR : S_IFREG) | node->mode;
    inode->uid = node->uid;
    inode->gid = node->gid;
    inode->size = node->size;
    inode->nlink = node->is_dir ? 2 : 1;
    inode->i_op = &ramfs_i_op;
    inode->f_op = &ramfs_f_op;
    inode->fs_data = node;
    node->inode_refs++;
    return inode;
}

static void ramfs_release_inode(struct inode *inode) {
    struct ramfs_node *node = inode_node(inode);
    if (!node || !node->inode_refs) return;
    node->inode_refs--;
    if (node->unlinked && !node->inode_refs) node_free_recursive(node);
}

static struct inode *ramfs_lookup(struct inode *dir, const char *name) {
    struct ramfs_node *parent = inode_node(dir);
    if (!parent || !parent->is_dir) return 0;
    return ramfs_make_inode(node_find(parent, name));
}

static int ramfs_readdir(struct inode *dir, uint64_t index,
                         char *out_name, uint64_t name_len) {
    struct ramfs_node *node = inode_node(dir);
    if (!node || !node->is_dir || !out_name || !name_len) return -1;

    uint64_t seen = 0;
    for (struct ramfs_node *child = node->first_child; child;
         child = child->next_sibling) {
        if (seen++ != index) continue;
        uint64_t i = 0;
        while (child->name[i] && i + 1 < name_len) {
            out_name[i] = child->name[i];
            i++;
        }
        out_name[i] = 0;
        return (int)i;
    }
    return 0;
}

static int create_node(struct inode *dir, const char *name, int is_dir,
                       uint32_t mode, uint32_t uid, uint32_t gid) {
    struct ramfs_node *parent = inode_node(dir);
    if (!parent || !parent->is_dir || !valid_name(name) ||
        node_find(parent, name)) return -1;

    struct ramfs_node *node = node_alloc(name, is_dir, mode, uid, gid);
    if (!node) return -1;
    node_attach(parent, node);
    return 0;
}

int ramfs_mkdir(struct inode *parent, const char *name,
                uint32_t mode, uint32_t uid, uint32_t gid) {
    return create_node(parent, name, 1, mode, uid, gid);
}

int ramfs_create(struct inode *parent, const char *name,
                 uint32_t mode, uint32_t uid, uint32_t gid) {
    return create_node(parent, name, 0, mode, uid, gid);
}

static int ramfs_create_op(struct inode *dir, const char *name, uint32_t mode) {
    if (!dir) return -1;
    return ramfs_create(dir, name, mode, dir->uid, dir->gid);
}

static int ramfs_unlink_op(struct inode *dir, const char *name) {
    struct ramfs_node *parent = inode_node(dir);
    if (!parent || !parent->is_dir || !name) return -1;

    struct ramfs_node *prev = 0;
    for (struct ramfs_node *child = parent->first_child; child;
         child = child->next_sibling) {
        int i = 0;
        while (child->name[i] && name[i] && child->name[i] == name[i]) i++;
        if (!child->name[i] && !name[i]) {
            if (child->first_child) return -1;
            if (prev) prev->next_sibling = child->next_sibling;
            else parent->first_child = child->next_sibling;
            child->parent = 0;
            child->next_sibling = 0;
            child->unlinked = 1;
            if (!child->inode_refs) node_free_recursive(child);
            return 0;
        }
        prev = child;
    }
    return -1;
}

static int ramfs_read(struct file *file, void *buf, uint64_t count) {
    if (!file || !buf) return -1;
    struct ramfs_node *node = inode_node(file->inode);
    if (!node || node->is_dir) return -1;
    if (file->pos >= node->size) return 0;

    uint64_t remaining = node->size - file->pos;
    uint64_t to_read = count < remaining ? count : remaining;
    if (to_read > 0x7FFFFFFF) return -1;
    for (uint64_t i = 0; i < to_read; i++) {
        ((uint8_t *)buf)[i] = node->data[file->pos + i];
    }
    file->pos += to_read;
    return (int)to_read;
}

static int ramfs_write(struct file *file, const void *buf, uint64_t count) {
    if (!file || !buf) return -1;
    struct ramfs_node *node = inode_node(file->inode);
    if (!node || node->is_dir || count > 0x7FFFFFFF ||
        count > (uint64_t)-1 - file->pos) return -1;

    uint64_t needed = file->pos + count;
    if (needed > node->capacity) {
        uint64_t new_capacity = node->capacity ? node->capacity : 256;
        while (new_capacity < needed) {
            if (new_capacity > (uint64_t)-1 / 2) {
                new_capacity = needed;
                break;
            }
            new_capacity *= 2;
        }
        uint8_t *new_data = (uint8_t *)kmalloc(new_capacity);
        if (!new_data) return -1;
        for (uint64_t i = 0; i < node->size; i++) new_data[i] = node->data[i];
        for (uint64_t i = node->size; i < new_capacity; i++) new_data[i] = 0;
        if (node->data) kfree(node->data);
        node->data = new_data;
        node->capacity = new_capacity;
    }

    for (uint64_t i = 0; i < count; i++) {
        node->data[file->pos + i] = ((const uint8_t *)buf)[i];
    }
    file->pos += count;
    if (file->pos > node->size) node->size = file->pos;
    file->inode->size = node->size;
    return (int)count;
}

static uint64_t ramfs_seek(struct file *file, uint64_t offset, int whence) {
    if (!file) return (uint64_t)-1;
    struct ramfs_node *node = inode_node(file->inode);
    if (!node || node->is_dir) return (uint64_t)-1;

    uint64_t new_pos;
    if (whence == SEEK_SET) new_pos = offset;
    else if (whence == SEEK_CUR) {
        if (offset > (uint64_t)-1 - file->pos) return (uint64_t)-1;
        new_pos = file->pos + offset;
    } else if (whence == SEEK_END) {
        if (offset > (uint64_t)-1 - node->size) return (uint64_t)-1;
        new_pos = node->size + offset;
    } else {
        return (uint64_t)-1;
    }

    if (new_pos > node->size) new_pos = node->size;
    file->pos = new_pos;
    return new_pos;
}

int ramfs_init(void) {
    if (root_node) return -1;

    struct ramfs_node *root = node_alloc("", 1, 0755, 0, 0);
    struct ramfs_node *etc = node_alloc("etc", 1, 0755, 0, 0);
    struct ramfs_node *home = node_alloc("home", 1, 0755, 0, 0);
    struct ramfs_node *dev = node_alloc("dev", 1, 0755, 0, 0);
    struct ramfs_node *version = node_alloc("version", 0, 0644, 0, 0);
    static const uint8_t version_text[] = "craftyOS 0.19.0\n";

    if (!root || !etc || !home || !dev || !version ||
        node_set_data(version, version_text, sizeof(version_text) - 1) != 0) {
        node_free_recursive(root);
        node_free_recursive(etc);
        node_free_recursive(home);
        node_free_recursive(dev);
        node_free_recursive(version);
        return -1;
    }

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
