#include "userlib.h"
#include <stdarg.h>

long syscall0(long n) {
    long ret;
    __asm__ volatile ("syscall"
                      : "=a"(ret)
                      : "a"(n)
                      : "rcx", "r11", "memory");
    return ret;
}

long syscall1(long n, long a) {
    long ret;
    __asm__ volatile ("syscall"
                      : "=a"(ret)
                      : "a"(n), "D"(a)
                      : "rcx", "r11", "memory");
    return ret;
}

long syscall2(long n, long a, long b) {
    long ret;
    __asm__ volatile ("syscall"
                      : "=a"(ret)
                      : "a"(n), "D"(a), "S"(b)
                      : "rcx", "r11", "memory");
    return ret;
}

long syscall3(long n, long a, long b, long c) {
    long ret;
    __asm__ volatile ("syscall"
                      : "=a"(ret)
                      : "a"(n), "D"(a), "S"(b), "d"(c)
                      : "rcx", "r11", "memory");
    return ret;
}

long syscall4(long n, long a, long b, long c, long d) {
    long ret;
    register long r10 __asm__("r10") = d;
    __asm__ volatile ("syscall"
                      : "=a"(ret)
                      : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10)
                      : "rcx", "r11", "memory");
    return ret;
}

long syscall6(long n, long a, long b, long c, long d, long e, long f) {
    long ret;
    register long r10_value __asm__("r10") = d;
    register long r8_value __asm__("r8") = e;
    register long r9_value __asm__("r9") = f;

    __asm__ volatile ("syscall"
                      : "=a"(ret)
                      : "a"(n), "D"(a), "S"(b), "d"(c),
                        "r"(r10_value), "r"(r8_value), "r"(r9_value)
                      : "rcx", "r11", "memory");
    return ret;
}

void _exit(int status) {
    syscall1(SYS_exit, status);
    for (;;);
}

int write(int fd, const void *buf, size_t count) {
    return (int)syscall3(SYS_write, fd, (long)buf, (long)count);
}

int read(int fd, void *buf, size_t count) {
    return (int)syscall3(SYS_read, fd, (long)buf, (long)count);
}

int open(const char *path, int flags, ...) {
    mode_t mode = 0;

    if (flags & O_CREAT) {
        va_list args;
        va_start(args, flags);
        mode = va_arg(args, mode_t);
        va_end(args);
    }

    return (int)syscall3(SYS_open, (long)path, flags, mode);
}

void *mmap(void *addr, size_t length, int prot, int flags, int fd, off_t offset) {
    return (void *)syscall6(SYS_mmap, (long)addr, (long)length, prot, flags, fd, offset);
}

int munmap(void *addr, size_t length) {
    return (int)syscall2(SYS_munmap, (long)addr, (long)length);
}

int mkdir(const char *path, mode_t mode) {
    return (int)syscall2(SYS_mkdir, (long)path, mode);
}

int unlink(const char *path) {
    return (int)syscall1(SYS_unlink, (long)path);
}

int chmod(const char *path, mode_t mode) {
    return (int)syscall2(SYS_chmod, (long)path, (long)mode);
}

int chown(const char *path, uid_t owner, gid_t group) {
    return (int)syscall3(SYS_chown, (long)path, (long)owner, (long)group);
}

int close(int fd) {
    return (int)syscall1(SYS_close, fd);
}

int ioctl(int fd, unsigned long request, void *arg) {
    return (int)syscall3(SYS_ioctl, fd, (long)request, (long)arg);
}

off_t lseek(int fd, off_t offset, int whence) {
    return (off_t)syscall3(SYS_lseek, fd, offset, whence);
}

int fork(void) {
    return (int)syscall0(SYS_fork);
}

void execv(const char *path, const char *const argv[]) {
    syscall2(SYS_exec, (long)path, (long)argv);
    _exit(127);
}

int exec(const char *path, const char *const argv[]) {
    syscall2(SYS_exec, (long)path, (long)argv);
    _exit(127);
    return -1;
}

int wait(int pid) {
    return (int)syscall1(SYS_wait, pid);
}

int getpid(void) {
    return (int)syscall0(SYS_getpid);
}

int getppid(void) {
    return (int)syscall0(SYS_getppid);
}

int readdir(const char *path, int index, char *name, size_t name_len) {
    return (int)syscall4(SYS_readdir, (long)path, index,
                         (long)name, (long)name_len);
}

size_t strlen(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}
