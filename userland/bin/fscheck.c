#include "userlib.h"

static void say(const char *text) {
    write(1, text, strlen(text));
}

static int append_char(char *dst, size_t capacity, char c) {
    size_t len = strlen(dst);
    if (len + 1 >= capacity) return -1;
    dst[len] = c;
    dst[len + 1] = 0;
    return 0;
}

static int append_text(char *dst, size_t capacity, const char *text) {
    while (*text) {
        if (append_char(dst, capacity, *text++) != 0) return -1;
    }
    return 0;
}

static int append_number(char *dst, size_t capacity, unsigned int value) {
    char digits[10];
    int count = 0;

    do {
        digits[count++] = '0' + value % 10;
        value /= 10;
    } while (value && count < (int)sizeof(digits));

    while (count > 0) {
        if (append_char(dst, capacity, digits[--count]) != 0) return -1;
    }
    return 0;
}

static int matches(const char *actual, const char *expected, size_t length) {
    for (size_t i = 0; i < length; i++) {
        if (actual[i] != expected[i]) return 0;
    }
    return 1;
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    char dir[64] = "/home/Crafty/fscheck-";
    char file[96] = "/home/Crafty/fscheck-";
    char data[16];

    unsigned int pid = (unsigned int)getpid();
    if (append_number(dir, sizeof(dir), pid) != 0 ||
        append_number(file, sizeof(file), pid) != 0 ||
        append_text(file, sizeof(file), "/data.txt") != 0) {
        say("fscheck: path construction failed\n");
        return 1;
    }

    if (mkdir(dir, 0700) != 0) {
        say("fscheck: mkdir failed\n");
        return 1;
    }
    if (mkdir(dir, 0700) == 0) {
        say("fscheck: duplicate mkdir unexpectedly succeeded\n");
        return 1;
    }

    int fd = open(file, O_CREAT | O_EXCL | O_RDWR, 0600);
    if (fd < 0) {
        say("fscheck: create/open failed\n");
        return 1;
    }

    if (chmod(file, 0600) != 0) {
        close(fd);
        say("fscheck: chmod syscall failed\n");
        return 1;
    }

    if (chown(file, (uid_t)-1, (gid_t)-1) != 0) {
        close(fd);
        say("fscheck: chown syscall failed\n");
        return 1;
    }

    int duplicate = open(file, O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (duplicate >= 0) {
        close(duplicate);
        close(fd);
        say("fscheck: O_EXCL failed\n");
        return 1;
    }

    if (write(fd, "alpha", 5) != 5 ||
        lseek(fd, 0, SEEK_SET) != 0 ||
        read(fd, data, 5) != 5 ||
        !matches(data, "alpha", 5)) {
        close(fd);
        say("fscheck: write/read failed\n");
        return 1;
    }
    close(fd);

    fd = open(file, O_WRONLY | O_APPEND);
    if (fd < 0 || write(fd, "beta", 4) != 4) {
        if (fd >= 0) close(fd);
        say("fscheck: append failed\n");
        return 1;
    }
    close(fd);

    fd = open(file, O_RDONLY);
    if (fd < 0 || read(fd, data, 9) != 9 ||
        !matches(data, "alphabeta", 9)) {
        if (fd >= 0) close(fd);
        say("fscheck: appended contents failed\n");
        return 1;
    }
    close(fd);

    fd = open(file, O_WRONLY | O_TRUNC);
    if (fd < 0) {
        say("fscheck: truncate open failed\n");
        return 1;
    }
    close(fd);

    fd = open(file, O_RDONLY);
    if (fd < 0 || read(fd, data, 1) != 0) {
        if (fd >= 0) close(fd);
        say("fscheck: truncate verification failed\n");
        return 1;
    }
    close(fd);

    fd = open(file, O_RDWR);
    if (fd < 0 || write(fd, "live", 4) != 4 ||
        lseek(fd, 0, SEEK_SET) != 0 || unlink(file) != 0 ||
        read(fd, data, 4) != 4 || !matches(data, "live", 4)) {
        if (fd >= 0) close(fd);
        say("fscheck: open-file unlink lifetime failed\n");
        return 1;
    }
    close(fd);

    fd = open(file, O_RDONLY);
    if (fd >= 0) {
        close(fd);
        say("fscheck: unlinked path still opens\n");
        return 1;
    }

    if (unlink(dir) == 0) {
        say("fscheck: unlink incorrectly removed a directory\n");
        return 1;
    }

    say("fscheck: PASS\n");
    return 0;
}