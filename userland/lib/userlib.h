#ifndef USERLIB_H
#define USERLIB_H

#include <craftyos/syscall.h>
#include <craftyos/fcntl.h>
#include <craftyos/types.h>

typedef unsigned long  size_t;
typedef long           ssize_t;
typedef long           off_t;

long syscall0(long n);
long syscall1(long n, long a);
long syscall2(long n, long a, long b);
long syscall3(long n, long a, long b, long c);
long syscall4(long n, long a, long b, long c, long d);

int main(int argc, char **argv);
void _exit(int status) __attribute__((noreturn));
int  write(int fd, const void *buf, size_t count);
int  read(int fd, void *buf, size_t count);
int  open(const char *path, int flags, ...);
int  mkdir(const char *path, mode_t mode);
int  unlink(const char *path);
int  close(int fd);
off_t lseek(int fd, off_t offset, int whence);
int  fork(void);
void execv(const char *path, const char *const argv[]) __attribute__((noreturn));
int  exec(const char *path, const char *const argv[]) __attribute__((noreturn));
int  wait(int pid);
int  getpid(void);
int  getppid(void);
int  readdir(const char *path, int index, char *name, size_t name_len);
int  chmod(const char *path, mode_t mode);
int  chown(const char *path, uid_t owner, gid_t group);

size_t strlen(const char *s);
int    strcmp(const char *a, const char *b);

#endif
