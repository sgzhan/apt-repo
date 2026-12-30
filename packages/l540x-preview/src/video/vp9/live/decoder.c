/* SPDX-License-Identifier: MIT
 * One local peer and one independent decoder in a private namespace.
 * No path names, file descriptors or hardware commands supplied by clients. */
#include "omx.h"
#include "wire.h"
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/ioctl.h>
#include <linux/dma-buf.h>
#include <fcntl.h>
#include <signal.h>
#include "il-output.h"
#include "validate.h"
#include "isolate.h"
#include "input-gap.h"

static int memory_sync(int fd, uint64_t flags)
{
    struct dma_buf_sync s = {.flags = flags | DMA_BUF_SYNC_WRITE};
    int rc;
    do {
        rc = ioctl(fd, DMA_BUF_IOCTL_SYNC, &s);
    } while (rc < 0 && errno == EINTR);
    return rc;
}
/* Wipe every allocation, including padding, before the device owns it.
 * A new context never inherits a previous tab's pool. */
static int clear_output(const OMX_BUFFERHEADERTYPE *b)
{
    CHECK(b && b->pBuffer && b->nAllocLen && b->nAllocLen <= 4096 * 2304 * 3 / 2);
    int fd = fd_for(b);
    CHECK(fd >= 0 && !memory_sync(fd, DMA_BUF_SYNC_START));
    memset(b->pBuffer, 0, b->nAllocLen);
    int rc = memory_sync(fd, DMA_BUF_SYNC_END);
    close(fd);
    return rc;
}
static int begin_decoder(void)
{
    nfree = 0;
    memset(held, 0, sizeof(held));
    memset(output_busy, 0, sizeof(output_busy));
    memset(output_fd, -1, sizeof(output_fd));
    memset(headers, 0, sizeof(headers));
    CHECK(!init_omx());
    for (unsigned i = 0; i < def[0].nBufferCountActual; i++)
        CHECK(!submit(headers[0][i]));
    return 0;
}
static int end_decoder(void)
{
    for (unsigned i = 0; i < MAX_SLOTS; i++)
        CHECK(!release_slot(i));
    for (int j = 0; j < NBUF; j++)
        if (output_fd[j] >= 0)
            close(output_fd[j]);
    return stop_omx();
}
static void summary(struct stream_check *state, unsigned epoch, unsigned seq, const char *reason)
{
    struct timespec cpu, now;
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &cpu) || clock_gettime(CLOCK_MONOTONIC, &now))
        return;
    fprintf(
        stderr,
        "STREAM epoch=%u w=%u h=%u frames=%u hidden=%lu keys=%lu cpu_us=%lu mono_ms=%lu state=%s\n",
        epoch, width, height, seq, state->hidden, state->keys,
        cpu.tv_sec * 1000000UL + cpu.tv_nsec / 1000, now.tv_sec * 1000UL + now.tv_nsec / 1000000,
        reason);
}
/* The producer is synchronous: while waiting for FILL it cannot read
 * RELEASE. A recycled buffer may not be available to the hardware yet.
 * Keep one output queued even when the consumer changes surface indices.
 * Do not submit a frame that would exhaust the port and lose the worker.
 * A status without an fd is a decode error to the existing VA client.
 * Keep references alive and require a fresh epoch before decoding again. */
static unsigned pool_held(void)
{
    unsigned count = 0;
    for (unsigned i = 0; i < NBUF; i++)
        count += !!output_busy[i];
    return count;
}
static void pool_note(unsigned epoch, unsigned seq, unsigned used, const char *state)
{
    fprintf(stderr, "PRESSURE epoch=%u frames=%u used=%u capacity=%u state=%s\n",
            epoch, seq, used, (unsigned)def[1].nBufferCountActual, state);
}
static int run_peer(int c)
{
    static uint8_t packet[MAX_BYTES];
    for (unsigned epoch = 0;; epoch++) {
        unsigned seq = 0, peak = 0;
        int blocked = 0;
        struct stream_check state = {0};
        struct input_gap input = {0};
        int restart = 0, opened = 0, canceled = 0;
        width = height = 0;
        for (;;) {
            struct request q;
            struct pollfd p = {.fd = c, .events = POLLIN};
            int n;
            do {
                n = poll(&p, 1, gap_poll_ms(&input, epoch, seq));
            } while (!n || (n < 0 && errno == EINTR));
            CHECK(n == 1);
            if (!(p.revents & POLLIN) || recv(c, &q, 1, MSG_PEEK) <= 0)
                break;
            alarm(12);
            if (transfer(c, &q, sizeof(q), 0)) {
                CHECK(errno == ECONNRESET);
                canceled = 1;
                break;
            }
            CHECK(q.magic == MAGIC && q.slot < MAX_SLOTS &&
                  q.sequence == seq && stream_size(q.width, q.height) &&
                  (!seq || (q.width == width && q.height == height)));
            if (q.op == FINISH || q.op == RESTART) {
                CHECK(!q.size && !q.slot);
                restart = q.op == RESTART;
                break;
            }
            if (q.op == RELEASE) {
                CHECK(!q.size && seq && !release_slot(q.slot));
                alarm(0);
                continue;
            }
            CHECK(q.op == FRAME && q.size && q.size <= MAX_BYTES && seq < UINT32_MAX);
            if (transfer(c, packet, q.size, 0)) {
                CHECK(errno == ECONNRESET);
                canceled = 1;
                break;
            }
            if (blocked ||
                (seq && !held[q.slot] && pool_held() + 1 >= def[1].nBufferCountActual)) {
                if (!blocked)
                    pool_note(epoch, seq, pool_held(), "full");
                blocked = 1;
                struct response error = {MAGIC, q.slot, seq, width, height, 0, 0, 0};
                if (transfer(c, &error, sizeof(error), 1)) {
                    canceled = 1;
                    break;
                }
                alarm(0);
                continue;
            }
            int rc = check_group(&state, packet, q.size, q.width, q.height);
            if (rc) {
                fprintf(stderr, "REJECT epoch=%u seq=%u header=%d\n", epoch, seq, rc);
                return 4;
            }
            if (!seq) {
                width = q.width;
                height = q.height;
                CHECK(!begin_decoder());
                opened = 1;
            }
            gap_input(&input, epoch, seq);
            rc = picture(c, &q, packet);
            if (rc == -ECANCELED) {
                canceled = 1;
                break;
            }
            CHECK(!rc);
            seq++;
            unsigned used = pool_held();
            if (used > peak) {
                peak = used;
                if (used >= 12)
                    pool_note(epoch, seq, used, "peak");
            }
            gap_output(&input, epoch, seq);
            if (seq == 1 || !(seq % 48))
                summary(&state, epoch, seq, "progress");
            alarm(0);
        }
        alarm(12);
        if (opened) {
            pool_note(epoch, seq, peak, "end");
            CHECK(!end_decoder());
        }
        summary(&state, epoch, seq, canceled ? "canceled" : restart ? "retired" : "closed");
        end_check(&state);
        alarm(0);
        if (!restart)
            return 0;
    }
}
int main(void)
{
    if (!getuid() || !access("/dev/dri/card0", F_OK) || !access("/dev/input", F_OK) ||
        !access("/home", F_OK) || !access("/dev/hvgr0", F_OK) ||
        access("/dev/vcodec_vdec", R_OK | W_OK))
        return 1;
    umask(077);
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    CHECK(s >= 0 && !bind(s, (const struct sockaddr *)&address, sizeof(address)) && !listen(s, 1));
    CHECK(!restrict_worker());
    fputs("ISOLATED filter=active socket_creation=denied\n", stderr);
    for (;;) {
        int c = accept4(s, NULL, NULL, SOCK_CLOEXEC);
        if (c < 0 && errno == EINTR)
            continue;
        CHECK(c >= 0 && !limits(c));
        int rc = run_peer(c);
        close(c);
        if (rc)
            return rc;
    }
}
