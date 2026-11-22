#include "userlib.h"

int main(int argc, char **argv) {
    const char *path = (argc >= 2) ? argv[1] : "/mnt";
    char name[256];
    for (int i = 0; ; i++) {
        int rc = readdir(path, i, name, sizeof(name));
        if (rc < 0) {
            const char prefix[] = "ls: ";
            const char suffix[] = ": no such file or directory\n";
            write(2, prefix, sizeof(prefix) - 1);
            write(2, path, strlen(path));
            write(2, suffix, sizeof(suffix) - 1);
            return 1;
        }
        if (rc == 0) break;
        write(1, name, strlen(name));
        write(1, "\n", 1);
    }
    return 0;
}
