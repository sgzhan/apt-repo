/* SPDX-License-Identifier: MIT
 * One local stream, fixed protocol. Only the decoder may send a descriptor. */
#ifndef L540_VP9_WIRE
#define L540_VP9_WIRE
#include <stdint.h>
#include <stddef.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/time.h>
#include <unistd.h>
#include <string.h>

enum {
    MAGIC = 0x56395031,
    MAX_SLOTS = 64,
    MAX_BYTES = 2 * 1024 * 1024,
    FRAME = 1,
    RELEASE = 2,
    FINISH = 3,
    RESTART = 4
};
static const struct sockaddr_un address = {.sun_family = AF_UNIX,
                                           .sun_path = "/run/l540-vp9/decode"};
struct request {
    uint32_t magic, op, slot, sequence, width, height, size;
};
struct response {
    uint32_t magic, slot, sequence, width, height, pitch, rows, allocation;
};

static inline int transfer(int s, void *buf, size_t n, int write_out)
{
    unsigned char *p = buf;
    while (n) {
        ssize_t k = write_out ? send(s, p, n, MSG_NOSIGNAL) : recv(s, p, n, 0);
        if (k < 0 && errno == EINTR)
            continue;
        if (!k)
            errno = ECONNRESET;
        if (k <= 0)
            return -1;
        p += k;
        n -= k;
    }
    return 0;
}
static inline int limits(int s)
{
    struct timeval t = {.tv_sec = 6};
    struct ucred u = {0};
    socklen_t n = sizeof(u);
    return getsockopt(s, SOL_SOCKET, SO_PEERCRED, &u, &n) || n != sizeof(u) || u.uid != getuid() ||
           setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof(t)) ||
           setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof(t));
}
static inline int send_frame(int s, struct response *r, int fd)
{
    struct iovec io = {.iov_base = r, .iov_len = sizeof(*r)};
    union {
        struct cmsghdr align;
        char bytes[CMSG_SPACE(sizeof(int))];
    } c = {0};
    struct msghdr msg = {
        .msg_iov = &io, .msg_iovlen = 1, .msg_control = c.bytes, .msg_controllen = sizeof(c.bytes)};
    struct cmsghdr *m = CMSG_FIRSTHDR(&msg);
    m->cmsg_level = SOL_SOCKET;
    m->cmsg_type = SCM_RIGHTS;
    m->cmsg_len = CMSG_LEN(sizeof(fd));
    memcpy(CMSG_DATA(m), &fd, sizeof(fd));
    ssize_t n;
    do {
        n = sendmsg(s, &msg, MSG_NOSIGNAL);
    } while (n < 0 && errno == EINTR);
    if (n == sizeof(*r))
        return 0;
    if (n >= 0)
        errno = EIO;
    return -1;
}
static inline int get_frame(int s, struct response *r)
{
    struct iovec io = {.iov_base = r, .iov_len = sizeof(*r)};
    union {
        struct cmsghdr align;
        char bytes[CMSG_SPACE(sizeof(int))];
    } c = {0};
    struct msghdr msg = {
        .msg_iov = &io, .msg_iovlen = 1, .msg_control = c.bytes, .msg_controllen = sizeof(c.bytes)};
    ssize_t n = recvmsg(s, &msg, MSG_CMSG_CLOEXEC | MSG_WAITALL);
    if (n <= 0)
        return -1;
    int good = n == (ssize_t)sizeof(*r) && !(msg.msg_flags & (MSG_CTRUNC | MSG_TRUNC)), fd = -1;
    for (struct cmsghdr *m = CMSG_FIRSTHDR(&msg); m; m = CMSG_NXTHDR(&msg, m)) {
        if (m->cmsg_level != SOL_SOCKET || m->cmsg_type != SCM_RIGHTS ||
            m->cmsg_len < CMSG_LEN(0)) {
            good = 0;
            continue;
        }
        unsigned count = (m->cmsg_len - CMSG_LEN(0)) / sizeof(int);
        for (unsigned i = 0; i < count; i++) {
            int tmp;
            memcpy(&tmp, CMSG_DATA(m) + i * sizeof(int), sizeof(int));
            if (fd < 0)
                fd = tmp;
            else {
                close(tmp);
                good = 0;
            }
        }
    }
    if (!good && fd >= 0) {
        close(fd);
        fd = -1;
    }
    return fd;
}
#endif
