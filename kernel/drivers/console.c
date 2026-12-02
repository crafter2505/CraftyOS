#include "console.h"
#include "line.h"
#include "terminal.h"
#include "vfs.h"
#include "kmalloc.h"
#include "serial.h"
#include <craftyos/ioctl.h>
#include <craftyos/termios.h>

static int console_read(struct file *f, void *buf, uint64_t count) {
    (void)f;
    if (!buf || count == 0) return -1;
    int n = line_readline((char *)buf, (int)count);
    if (n < 0) return -1;
    return n;
}

static int console_write(struct file *f, const void *buf, uint64_t count) {
    (void)f;
    if (!buf) return -1;
    const char *s = (const char *)buf;
    for (uint64_t i = 0; i < count; i++) {
        terminal_putchar(s[i]);
        serial_putchar(s[i]);
    }
    return (int)count;
}

static uint64_t console_seek(struct file *f, uint64_t offset, int whence) {
    (void)f;
    (void)offset;
    (void)whence;
    return 0;
}

static int console_close(struct file *f) {
    (void)f;
    return 0;
}

static int console_ioctl(struct file *f, uint64_t request, void *arg) {
    (void)f;
    if (!arg) return -1;

    struct termios *settings = (struct termios *)arg;

    if (request == TCGETS) {
        uint8_t *bytes = (uint8_t *)settings;
        for (uint64_t i = 0; i < sizeof(*settings); i++) bytes[i] = 0;
        if (line_get_echo()) settings->c_lflag |= ECHO;
        return 0;
    }

    if (request == TCSETS) {
        if (settings->c_iflag != 0 ||
            settings->c_oflag != 0 ||
            settings->c_cflag != 0 ||
            (settings->c_lflag & ~ECHO) != 0 ||
            settings->c_line != 0 ||
            settings->c_ispeed != 0 ||
            settings->c_ospeed != 0) {
            return -1;
        }

        for (uint64_t i = 0; i < NCCS; i++) {
            if (settings->c_cc[i] != 0) return -1;
        }

        line_set_echo((settings->c_lflag & ECHO) != 0);
        return 0;
    }

    return -1;
}

struct file_operations console_file_ops = {
    .read  = console_read,
    .write = console_write,
    .seek  = console_seek,
    .close = console_close,
    .ioctl = console_ioctl,
};

static struct inode console_inode;
static int console_inode_ready = 0;

struct file *console_file_create(void) {
    struct file *f = (struct file *)kmalloc(sizeof(struct file));
    if (!f) return 0;

    if (!console_inode_ready) {
        console_inode.f_op = &console_file_ops;
        console_inode_ready = 1;
    }

    f->inode = &console_inode;
    f->pos = 0;
    f->flags = O_RDWR;
    f->refcount = 1;
    return f;
}
