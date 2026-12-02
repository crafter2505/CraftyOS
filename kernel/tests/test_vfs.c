#include "tests.h"
#include "vfs.h"
#include "kprintf.h"
#include "cred.h"
#include "ramfs.h"

void test_vfs(void) {
    kprintf("\n=== VFS test ===\n");

    /* Test 1: root directory is a directory */
    struct inode *root = vfs_lookup("/", current_cred());
    if (root && (root->mode & S_IFDIR)) {
        kprintf("  [1] PASS: / is a directory\n");
    } else {
        kprintf("  [1] FAIL: / is not a directory\n");
        return;
    }

    /* Test 2: lookup a nested path */
    struct inode *ver = vfs_lookup("/etc/version", current_cred());
    if (ver && (ver->mode & S_IFREG)) {
        kprintf("  [2] PASS: /etc/version is a regular file\n");
    } else {
        kprintf("  [2] FAIL: /etc/version not found\n");
        vfs_free_inode(ver);
        return;
    }
    vfs_free_inode(ver);

    /* Test 3: open and read /etc/version */
    struct file *f = vfs_open("/etc/version", O_RDONLY, 0, current_cred());
    if (!f) {
        kprintf("  [3] FAIL: open failed\n");
        return;
    }

    char buf[64];
    for (int i = 0; i < 64; i++) buf[i] = 0;

    int n = vfs_read(f, buf, sizeof(buf) - 1);
    if (n > 0) {
        kprintf("  [3] PASS: read %d bytes: '%s'\n", (uint64_t)n, buf);
    } else {
        kprintf("  [3] FAIL: read returned %d\n", (uint64_t)n);
        vfs_close(f);
        return;
    }

    vfs_close(f);

    struct inode *crafty_home = vfs_lookup("/home/Crafty", current_cred());
    if (crafty_home && (crafty_home->mode & S_IFDIR) &&
        crafty_home->uid == 1000) {
        if (ramfs_create(crafty_home, "dynamic.txt", 0600, 1000, 1000) != 0) {
            kprintf("  [4] FAIL: could not create a RAMFS file\n");
            vfs_free_inode(crafty_home);
            return;
        }
    } else {
        kprintf("  [4] FAIL: /home/Crafty was not initialized\n");
        vfs_free_inode(crafty_home);
        return;
    }
    vfs_free_inode(crafty_home);

    f = vfs_open("/home/Crafty/dynamic.txt", O_RDWR, 0, current_cred());
    static const char dynamic_text[] = "dynamic RAMFS";
    if (!f || vfs_write(f, dynamic_text, sizeof(dynamic_text)) !=
              (int)sizeof(dynamic_text)) {
        kprintf("  [4] FAIL: write to a dynamic RAMFS file\n");
        if (f) vfs_close(f);
        return;
    }
    vfs_close(f);

    f = vfs_open("/home/Crafty/dynamic.txt", O_RDONLY, 0, current_cred());
    for (int i = 0; i < 64; i++) buf[i] = 0;
    n = f ? vfs_read(f, buf, sizeof(buf) - 1) : -1;
    if (f) vfs_close(f);
    int contents_match = n == (int)sizeof(dynamic_text);
    for (uint64_t i = 0; contents_match && i < sizeof(dynamic_text); i++) {
        if (buf[i] != dynamic_text[i]) contents_match = 0;
    }
    if (contents_match) {
        kprintf("  [4] PASS: dynamic RAMFS file can be written and read\n");
    } else {
        kprintf("  [4] FAIL: dynamic RAMFS file contents\n");
        return;
    }

    /* Test 5: readdir / */
    kprintf("  [5] / contains:\n");
    char name[64];
    int idx = 0;
    while (vfs_readdir(root, idx, name, sizeof(name), current_cred()) > 0) {
        kprintf("       %s\n", name);
        idx++;
    }
    kprintf("  [5] PASS: readdir works\n");

    /* Test 6: lookup a nonexistent path */
    if (!vfs_lookup("/does/not/exist", current_cred())) {
        kprintf("  [6] PASS: nonexistent path returns NULL\n");
    } else {
        kprintf("  [6] FAIL: nonexistent path returned an inode\n");
    }

    kprintf("=== VFS test done ===\n");
}