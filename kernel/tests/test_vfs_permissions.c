#include "tests.h"
#include "cred.h"
#include "kprintf.h"
#include "vfs.h"

static const char *root_probe_path = "/root/.vfs_lookup_probe";
static const char *home_probe_path = "/home/Crafty/.vfs_lookup_probe";

static void init_test_cred(struct cred *cred, uid_t uid, gid_t gid) {
    cred_init_kernel(cred);
    cred->ruid = uid;
    cred->euid = uid;
    cred->suid = uid;
    cred->rgid = gid;
    cred->egid = gid;
    cred->sgid = gid;
}

static int check_lookup(const char *path, struct cred *cred, int should_exist, const char *label) {
    struct inode *inode = vfs_lookup(path, cred);
    int exists = inode != 0;
    int passed = exists == should_exist;

    if (inode) vfs_free_inode(inode);

    kprintf("  [%s] %s\n", passed ? "PASS" : "FAIL", label);
    return passed;
}

static int create_probe(const char *path, struct cred *cred) {
    struct file *file = vfs_open(path, O_CREAT | O_EXCL | O_WRONLY, 0600, cred);
    if (!file) return -1;
    return vfs_close(file);
}

void test_vfs_permissions(void) {
    kprintf("\n=== VFS path permission test ===\n");

    struct cred root_cred;
    struct cred crafty_cred;
    struct cred other_cred;

    init_test_cred(&root_cred, 0, 0);
    init_test_cred(&crafty_cred, 1000, 1000);
    init_test_cred(&other_cred, 100, 100);

    int passed = 1;
    int root_probe_created = 0;
    int home_probe_created = 0;

    if (create_probe(root_probe_path, &root_cred) != 0) {
        kprintf("  [FAIL] could not create root path probe\n");
        passed = 0;
        goto cleanup;
    }
    root_probe_created = 1;

    if (create_probe(home_probe_path, &crafty_cred) != 0) {
        kprintf("  [FAIL] could not create home path probe\n");
        passed = 0;
        goto cleanup;
    }
    home_probe_created = 1;

    if (!check_lookup(root_probe_path, &root_cred, 1,
                      "root resolves a file beneath /root")) passed = 0;

    if (!check_lookup(root_probe_path, &crafty_cred, 0,
                      "uid 1000 cannot traverse /root")) passed = 0;

    if (!check_lookup(home_probe_path, &crafty_cred, 1,
                      "uid 1000 resolves a file beneath /home/Crafty")) passed = 0;

    if (!check_lookup(home_probe_path, &other_cred, 0,
                      "uid 100 cannot traverse /home/Crafty")) passed = 0;

    if (!check_lookup("/etc/version", &other_cred, 1,
                      "uid 100 can traverse the public /etc path")) passed = 0;

    if (!check_lookup("/etc/version", 0, 0,
                      "lookup rejects a NULL credential")) passed = 0;

cleanup:
    if (home_probe_created && vfs_unlink(home_probe_path, &root_cred) != 0) {
        kprintf("  [FAIL] could not remove home path probe\n");
        passed = 0;
    }

    if (root_probe_created && vfs_unlink(root_probe_path, &root_cred) != 0) {
        kprintf("  [FAIL] could not remove root path probe\n");
        passed = 0;
    }

    if (root_probe_created &&
        !check_lookup(root_probe_path, &root_cred, 0,
                      "root path probe was removed")) passed = 0;

    if (home_probe_created &&
        !check_lookup(home_probe_path, &root_cred, 0,
                      "home path probe was removed")) passed = 0;

    kprintf("=== VFS path permission test %s ===\n",
            passed ? "PASSED" : "FAILED");
}

static const char *open_probe_path = "/etc/.vfs_open_probe";
static const char *readdir_probe_path = "/home/Crafty/.vfs_readdir_probe";
static const char open_probe_contents[] = "permission probe";

static int create_access_probe(const char *path, struct cred *cred, int *created) {
    struct file *file = vfs_open(path, O_CREAT | O_EXCL | O_WRONLY, 0600, cred);
    if (!file) return -1;

    *created = 1;

    int written = vfs_write(file, open_probe_contents, sizeof(open_probe_contents) - 1);
    int close_result = vfs_close(file);

    if (written != (int)(sizeof(open_probe_contents) - 1) || close_result != 0) {
        return -1;
    }

    return 0;
}

static int check_open(const char *path, uint32_t flags, struct cred *cred, int should_open, const char *label) {
    struct file *file = vfs_open(path, flags, 0, cred);
    int opened = file != 0;
    int passed = opened == should_open;

    if (file && vfs_close(file) != 0) passed = 0;

    kprintf("  [%s] %s\n", passed ? "PASS" : "FAIL", label);
    return passed;
}

static int check_open_probe_contents(struct cred *cred) {
    char buffer[sizeof(open_probe_contents)] = {0};
    struct file *file = vfs_open(open_probe_path, O_RDONLY, 0, cred);

    if (!file) {
        kprintf("  [FAIL] root can reopen the private probe\n");
        return 0;
    }

    int count = vfs_read(file, buffer, sizeof(buffer) - 1);
    int close_result = vfs_close(file);
    int passed = count == (int)(sizeof(open_probe_contents) - 1) && close_result == 0;

    for (uint64_t i = 0; passed && i < sizeof(open_probe_contents) - 1; i++) {
        if (buffer[i] != open_probe_contents[i]) passed = 0;
    }

    kprintf("  [%s] denied O_TRUNC left file contents unchanged\n",
            passed ? "PASS" : "FAIL");
    return passed;
}

static int check_readdir(const char *path, struct cred *lookup_cred, struct cred *read_cred, int expected_result, const char *label) {
    char name[64] = {0};
    struct inode *dir = vfs_lookup(path, lookup_cred);

    if (!dir) {
        kprintf("  [FAIL] could not resolve directory for: %s\n", label);
        return 0;
    }

    int result = vfs_readdir(dir, 0, name, sizeof(name), read_cred);
    vfs_free_inode(dir);

    int actual_result = result > 0 ? 1 : result;
    int passed = actual_result == expected_result;

    kprintf("  [%s] %s\n", passed ? "PASS" : "FAIL", label);
    return passed;
}

void test_vfs_open_readdir(void) {
    kprintf("\n=== VFS open/readdir permission test ===\n");

    struct cred root_cred;
    struct cred crafty_cred;
    struct cred other_cred;

    init_test_cred(&root_cred, 0, 0);
    init_test_cred(&crafty_cred, 1000, 1000);
    init_test_cred(&other_cred, 100, 100);

    int passed = 1;
    int open_probe_created = 0;
    int readdir_probe_created = 0;

    if (create_access_probe(open_probe_path, &root_cred, &open_probe_created) != 0) {
        kprintf("  [FAIL] could not create private /etc open probe\n");
        passed = 0;
        goto cleanup;
    }

    if (create_access_probe(readdir_probe_path, &crafty_cred, &readdir_probe_created) != 0) {
        kprintf("  [FAIL] could not create /home/Crafty readdir probe\n");
        passed = 0;
        goto cleanup;
    }

    if (!check_open(open_probe_path, O_RDONLY, &root_cred, 1,
                    "root can open the private file")) passed = 0;

    if (!check_open(open_probe_path, O_RDONLY, &other_cred, 0,
                    "uid 100 cannot read the private file")) passed = 0;

    if (!check_open(open_probe_path, O_WRONLY, &other_cred, 0,
                    "uid 100 cannot write the private file")) passed = 0;

    if (!check_open(open_probe_path, O_RDWR, &other_cred, 0,
                    "uid 100 cannot open the private file read/write")) passed = 0;

    if (!check_open(open_probe_path, O_WRONLY | O_TRUNC, &other_cred, 0,
                    "uid 100 cannot truncate the private file")) passed = 0;

    if (!check_open_probe_contents(&root_cred)) passed = 0;

    if (!check_open("/etc/version", O_RDONLY, &other_cred, 1,
                    "uid 100 can read a public file")) passed = 0;

    if (!check_open("/etc/version", O_WRONLY, &other_cred, 0,
                    "uid 100 cannot write a read-only public file")) passed = 0;

    if (!check_open("/etc/version", O_RDONLY, 0, 0,
                    "open rejects a NULL credential")) passed = 0;

    if (!check_readdir("/home/Crafty", &root_cred, &crafty_cred, 1,
                       "uid 1000 can read entries in their home directory")) passed = 0;

    if (!check_readdir("/home/Crafty", &root_cred, &other_cred, -1,
                       "uid 100 cannot read entries in /home/Crafty")) passed = 0;

    if (!check_readdir("/root", &root_cred, &root_cred, 0,
                       "root gets EOF for the empty /root directory")) passed = 0;

    if (!check_readdir("/root", &root_cred, &other_cred, -1,
                       "uid 100 cannot read entries in /root")) passed = 0;

    if (!check_readdir("/root", &root_cred, 0, -1,
                       "readdir rejects a NULL credential")) passed = 0;

cleanup:
    if (readdir_probe_created && vfs_unlink(readdir_probe_path, &root_cred) != 0) {
        kprintf("  [FAIL] could not remove /home/Crafty readdir probe\n");
        passed = 0;
    }

    if (open_probe_created && vfs_unlink(open_probe_path, &root_cred) != 0) {
        kprintf("  [FAIL] could not remove /etc open probe\n");
        passed = 0;
    }

    if (open_probe_created &&
        !check_lookup(open_probe_path, &root_cred, 0,
                      "open probe was removed")) passed = 0;

    if (readdir_probe_created &&
        !check_lookup(readdir_probe_path, &root_cred, 0,
                      "readdir probe was removed")) passed = 0;

    kprintf("=== VFS open/readdir permission test %s ===\n",
            passed ? "PASSED" : "FAILED");
}


static const char *setattr_probe_path = "/etc/.vfs_setattr_probe";

static int check_setattr_stat(struct cred *cred, uint32_t mode, uid_t uid, gid_t gid, const char *label) {
    struct vfs_stat st;
    int passed = vfs_stat(setattr_probe_path, &st, cred) == 0 &&
                 (st.mode & S_IFMT) == S_IFREG &&
                 (st.mode & 0777) == mode &&
                 st.uid == uid &&
                 st.gid == gid;

    kprintf("  [%s] %s\n", passed ? "PASS" : "FAIL", label);
    return passed;
}

void test_vfs_setattr(void) {
    kprintf("\n=== VFS chmod/chown test ===\n");

    struct cred root_cred;
    struct cred crafty_cred;
    struct cred other_cred;

    init_test_cred(&root_cred, 0, 0);
    init_test_cred(&crafty_cred, 1000, 1000);
    init_test_cred(&other_cred, 100, 100);
    crafty_cred.egid = 2000;

    int passed = 1;
    int probe_created = 0;

    struct file *file = vfs_open(setattr_probe_path,
                                 O_CREAT | O_EXCL | O_WRONLY,
                                 0600,
                                 &root_cred);
    if (!file) {
        kprintf("  [FAIL] could not create metadata probe\n");
        passed = 0;
        goto cleanup;
    }

    probe_created = 1;
    if (vfs_close(file) != 0) {
        kprintf("  [FAIL] could not close metadata probe\n");
        passed = 0;
        goto cleanup;
    }

    if (vfs_chmod(setattr_probe_path, 0640, &root_cred) != 0) {
        kprintf("  [FAIL] root chmod failed\n");
        passed = 0;
        goto cleanup;
    }
    if (!check_setattr_stat(&root_cred, 0640, 0, 0,
                            "chmod mode persists after a fresh lookup")) passed = 0;

    if (vfs_chmod(setattr_probe_path, 04755, &root_cred) == 0) {
        kprintf("  [FAIL] chmod accepted unsupported special bits\n");
        passed = 0;
    } else {
        kprintf("  [PASS] chmod rejects unsupported special bits\n");
    }

    if (vfs_chmod(setattr_probe_path, 0600, &crafty_cred) == 0) {
        kprintf("  [FAIL] non-owner chmod unexpectedly succeeded\n");
        passed = 0;
    } else {
        kprintf("  [PASS] non-owner cannot chmod the file\n");
    }

    if (vfs_chown(setattr_probe_path, 1000, 1000, &root_cred) != 0) {
        kprintf("  [FAIL] root chown failed\n");
        passed = 0;
        goto cleanup;
    }
    if (!check_setattr_stat(&root_cred, 0640, 1000, 1000,
                            "root chown metadata persists after a fresh lookup")) passed = 0;

    if (vfs_chown(setattr_probe_path, (uid_t)-1, 2000, &crafty_cred) != 0) {
        kprintf("  [FAIL] owner could not change group to effective GID\n");
        passed = 0;
    } else if (!check_setattr_stat(&root_cred, 0640, 1000, 2000,
                                   "owner group change persists after a fresh lookup")) {
        passed = 0;
    }

    if (vfs_chown(setattr_probe_path, (uid_t)-1, 3000, &crafty_cred) == 0) {
        kprintf("  [FAIL] owner changed group to a non-effective GID\n");
        passed = 0;
    } else {
        kprintf("  [PASS] owner cannot change to a different group\n");
    }

    if (vfs_chown(setattr_probe_path, 1000, (gid_t)-1, &crafty_cred) == 0) {
        kprintf("  [FAIL] non-root chown unexpectedly accepted a UID\n");
        passed = 0;
    } else {
        kprintf("  [PASS] non-root cannot change the file UID\n");
    }

    if (vfs_chown(setattr_probe_path, (uid_t)-1, 100, &other_cred) == 0) {
        kprintf("  [FAIL] non-owner chown unexpectedly succeeded\n");
        passed = 0;
    } else {
        kprintf("  [PASS] non-owner cannot change the file GID\n");
    }

    if (vfs_chown(setattr_probe_path, (uid_t)-1, (gid_t)-1, &crafty_cred) != 0) {
        kprintf("  [FAIL] owner no-op chown failed\n");
        passed = 0;
    } else {
        kprintf("  [PASS] owner can request an unchanged ownership\n");
    }

    if (vfs_chmod(setattr_probe_path, 0600, &crafty_cred) != 0) {
        kprintf("  [FAIL] file owner chmod failed\n");
        passed = 0;
    } else if (!check_setattr_stat(&root_cred, 0600, 1000, 2000,
                                   "owner chmod persists after a fresh lookup")) {
        passed = 0;
    }

    if (vfs_chmod(setattr_probe_path, 0600, 0) == 0) {
        kprintf("  [FAIL] chmod accepted a NULL credential\n");
        passed = 0;
    } else {
        kprintf("  [PASS] chmod rejects a NULL credential\n");
    }

    if (vfs_chown(setattr_probe_path, 2000, 3000, 0) == 0) {
        kprintf("  [FAIL] chown accepted a NULL credential\n");
        passed = 0;
    } else {
        kprintf("  [PASS] chown rejects a NULL credential\n");
    }

    if (vfs_chown(setattr_probe_path, 2000, 3000, &root_cred) != 0) {
        kprintf("  [FAIL] root could not change owner and group\n");
        passed = 0;
    } else if (!check_setattr_stat(&root_cred, 0600, 2000, 3000,
                                   "root owner and group change persists")) {
        passed = 0;
    }

cleanup:
    if (probe_created && vfs_unlink(setattr_probe_path, &root_cred) != 0) {
        kprintf("  [FAIL] could not remove metadata probe\n");
        passed = 0;
    }

    if (probe_created &&
        !check_lookup(setattr_probe_path, &root_cred, 0,
                      "metadata probe was removed")) {
        passed = 0;
    }

    kprintf("=== VFS chmod/chown test %s ===\n",
            passed ? "PASSED" : "FAILED");
}