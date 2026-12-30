/* SPDX-License-Identifier: MIT
 * Common OMX output and DMA-BUF lifecycle for the fixture and streaming workers. */
static OMX_BUFFERHEADERTYPE *available[NBUF], *held[MAX_SLOTS];
static unsigned output_busy[NBUF], nfree;
static int output_fd[NBUF];

/* The component owns these fds. Identify our own OMX allocation by its complete
 * mapping and inode. Never reopen an external process or read another process. */
static int fd_for(const OMX_BUFFERHEADERTYPE *b)
{
    long page = sysconf(_SC_PAGESIZE);
    if (page <= 0 || !b || !b->nAllocLen)
        return -1;
    // Temporary OMX negotiation buffers need not end on a page boundary.
    // Only match the exact page-rounded span and inode. The final exported
    // allocation is still checked separately for exact pitch, rows and size.
    unsigned long span = ((unsigned long)b->nAllocLen + page - 1) / page * page;
    FILE *fp = fopen("/proc/self/maps", "r");
    char line[580];
    if (!fp)
        return -1;
    int result = -1;
    while (fgets(line, sizeof(line), fp)) {
        unsigned long a, z, off, ino;
        unsigned ma, mi;
        if (sscanf(line, "%lx-%lx %*s %lx %x:%x %lu", &a, &z, &off, &ma, &mi, &ino) != 6 || !ino ||
            off || a != (uintptr_t)b->pBuffer || z - a != span)
            continue;
        for (int fd = 3; fd < 256; fd++) {
            struct stat st;
            if (fstat(fd, &st) || st.st_ino != ino || st.st_dev != makedev(ma, mi) ||
                (st.st_size != b->nAllocLen && (unsigned long)st.st_size != span))
                continue;
            char filename[64], target[100] = {0};
            snprintf(filename, sizeof(filename), "/proc/self/fd/%d", fd);
            if (readlink(filename, target, sizeof(target) - 1) > 0 &&
                !strncmp(target, "/dmabuf:", 8)) {
                result = fcntl(fd, F_DUPFD_CLOEXEC, 256);
                break;
            }
        }
        break;
    }
    fclose(fp);
    return result;
}
static int index_for(unsigned port, OMX_BUFFERHEADERTYPE *b)
{
    for (unsigned i = 0; i < def[port].nBufferCountActual; i++)
        if (b && headers[port][i] == b)
            return (int)i;
    return -1;
}
// EmptyBufferDone is asynchronous, even during the output port handshake.
static int submit(OMX_BUFFERHEADERTYPE *b)
{
    CHECK(index_for(0, b) >= 0 && nfree < def[0].nBufferCountActual && nfree < NBUF);
    for (unsigned j = 0; j < nfree; j++)
        CHECK(b != available[j]);
    available[nfree++] = b;
    return 0;
}
static int release_slot(unsigned slot)
{
    OMX_BUFFERHEADERTYPE *b = held[slot];
    if (!b)
        return 0;
    int index = index_for(1, b);
    CHECK(index >= 0 && output_busy[index]);
    output_busy[index] = 0;
    held[slot] = NULL;
    return queue_output(b);
}
static int picture(int c, const struct request *q, const uint8_t *packet)
{
    CHECK(!release_slot(q->slot));
    if (!nfree) {
        struct message m;
        CHECK(!receive(&m) && m.kind == EMPTY && !submit(m.buf));
    }
    OMX_BUFFERHEADERTYPE *b = available[--nfree];
    CHECK(b && b->pBuffer && q->size <= b->nAllocLen);
    memcpy(b->pBuffer, packet, q->size);
    b->nOffset = 0;
    b->nTimeStamp = (int64_t)q->sequence * 1000000 / 24;
    b->nFilledLen = q->size;
    b->nFlags = OMX_BUFFERFLAG_ENDOFFRAME;
    const int64_t pts = b->nTimeStamp;
    TRY(OMX_EmptyThisBuffer(h, b));
    for (;;) {
        struct message m;
        CHECK(!receive(&m));
        if (m.kind == EMPTY) {
            CHECK(!submit(m.buf));
            continue;
        }
        if (m.kind == OMX_EventPortSettingsChanged) {
            CHECK(q->sequence == 0 && m.a == 1 && !reconfigure());
            continue;
        }
        CHECK(m.kind == FILL);
        int idx = index_for(1, m.buf);
        b = m.buf;
        CHECK(idx >= 0 && !output_busy[idx] && b->pBuffer && !b->nFlags && !b->nOffset &&
              b->nTimeStamp == pts && b->nFilledLen == b->nAllocLen &&
              b->nAllocLen == 4096 * 2304 * 3 / 2);
        const OMX_VIDEO_PORTDEFINITIONTYPE *v = &def[1].format.video;
        CHECK(v->eColorFormat == OMX_COLOR_FormatYUV420SemiPlanar && v->nStride == 4096 &&
              v->nSliceHeight == 2304 && v->nFrameWidth == width && v->nFrameHeight == height);
        if (output_fd[idx] < 0)
            output_fd[idx] = fd_for(b);
        CHECK(output_fd[idx] >= 0);
        held[q->slot] = b;
        output_busy[idx] = 1;
        struct response r = {MAGIC,  q->slot,    q->sequence,     width,
                             height, v->nStride, v->nSliceHeight, b->nAllocLen};
#ifdef L540_STREAM
        if (send_frame(c, &r, output_fd[idx])) {
            // The peer can leave while a picture is in flight. Keep the held
            // slot for teardown, but never account it as delivered.
            if (errno == EPIPE || errno == ECONNRESET)
                return -ECANCELED;
            fprintf(stderr, "send_frame failed errno=%d\n", errno);
            return 3;
        }
#else
        CHECK(!send_frame(c, &r, output_fd[idx]));
        fprintf(stderr, "IL out seq=%u slot=%u buffer=%d\n", q->sequence, q->slot, idx);
#endif
        return 0;
    }
}
