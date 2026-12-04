// SPDX-License-Identifier: GPL-2.0-or-later

#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

static int address(struct sockaddr_un *addr, const char *name)
{
    const char *directory = getenv("XDG_RUNTIME_DIR");
    if (!directory || !*directory) return -1;
    addr->sun_family = AF_UNIX;
    int length = snprintf(addr->sun_path, sizeof(addr->sun_path), "%s/%s", directory, name);
    if (length < 0 || (size_t)length >= sizeof(addr->sun_path)) return -1;
    return (int)offsetof(struct sockaddr_un, sun_path) + length + 1;
}

static void cancel_transition(void)
{
    struct sockaddr_un addr = {0};
    int length = address(&addr, "launch-transition.sock");
    if (length < 0) return;
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return;
    (void)sendto(fd, "cancel", 6, MSG_NOSIGNAL, (struct sockaddr *)&addr, (socklen_t)length);
    close(fd);
}

static int send_argument(int fd, const char *argument)
{
    // The request is a sequence of NUL-terminated filesystem byte strings.
    size_t remaining = strlen(argument) + 1;
    while (remaining) {
        ssize_t written = send(fd, argument, remaining, MSG_NOSIGNAL);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) return -1;
        argument += written;
        remaining -= (size_t)written;
    }
    return 0;
}

int main(int argc, char **argv)
{
    struct sockaddr_un addr = {0};
    const struct timeval timeout = {.tv_sec = 8};
    char reply[4096];
    size_t received = 0;
    int fd = -1;
    int length = address(&addr, "app-launch.sock");
    if (argc < 2 || length < 0) goto failed;
    fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0 || setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) ||
        connect(fd, (struct sockaddr *)&addr, (socklen_t)length)) goto failed;
    for (int index = 1; index < argc; ++index)
        if (send_argument(fd, argv[index])) goto failed;
    if (shutdown(fd, SHUT_WR)) goto failed;
    while (received < sizeof(reply) - 1) {
        ssize_t count = recv(fd, reply + received, sizeof(reply) - 1 - received, 0);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) goto failed;
        if (!count) break;
        received += (size_t)count;
    }
    close(fd);
    reply[received] = '\0';
    if (!strcmp(reply, "OK\n")) return 0;
    if (reply[0]) fputs(reply, stderr);
    else fputs("Desktop application launch failed\n", stderr);
    cancel_transition();
    return 1;

failed:
    if (fd >= 0) close(fd);
    fputs("Desktop application launcher is unavailable\n", stderr);
    cancel_transition();
    return 1;
}
