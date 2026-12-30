// What a sandboxed app may use: unix sockets at some paths, and an inherited one.
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
static int link_to(const char *p) {
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    strncpy(a.sun_path, p, sizeof a.sun_path - 1);
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (connect(s, (struct sockaddr *)&a, sizeof a)) { int e = errno; close(s); errno = e; return -1; }
    return s;
}
static void mapped(int s) { // the server sends a shared memory descriptor
    char b; struct iovec v = {&b, 1}; char room[CMSG_SPACE(4)]; struct msghdr m = {.msg_iov = &v, .msg_iovlen = 1, .msg_control = room, .msg_controllen = sizeof room};
    if (recvmsg(s, &m, 0) != 1 || !CMSG_FIRSTHDR(&m)) { printf("  no descriptor (%s)\n", strerror(errno)); return; }
    int f; memcpy(&f, CMSG_DATA(CMSG_FIRSTHDR(&m)), 4);
    char *p = mmap(0, 16384, PROT_READ | PROT_WRITE, MAP_SHARED, f, 0);
    if (p == MAP_FAILED) printf("  map: %s\n", strerror(errno)); else p[0]++, printf("  shared memory mapped and written\n");
}
int main(int argc, char **argv) {
    printf("home %s\n", getenv("HOME"));
    for (int i = 1; i < argc; i++) {
        int s = argv[i][0] == '#' ? atoi(argv[i] + 1) : link_to(argv[i]);
        printf("%s: %s\n", argv[i], s < 0 ? strerror(errno) : "connected");
        if (s >= 0) mapped(s);
    }
}
