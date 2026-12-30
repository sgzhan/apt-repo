/* SPDX-License-Identifier: MIT
 * Firefox shares one VA display across FFmpeg decoders. Object ids belong
 * to that display; bitstream state, surface reuse and media channels do not.
 */
#ifndef L540_VA_STATE_H
#define L540_VA_STATE_H
#include <pthread.h>

enum { MAX_BUF = 64, PLANAR = VA_RT_FORMAT_YUV420, CONFIG = 1 };
#ifdef L540_STREAM
enum { MAX_CTX = LANES };
#else
enum { MAX_CTX = 1 };
#endif
struct decode {
    unsigned w, h, seq, target;
    int sock, opened, has_pic, has_slice;
    uint32_t packet, bytes;
    int visible;
    struct vp9_group group;
};
struct surface {
    unsigned w, h;
    int fd;
    struct response r;
    struct decode *owner;
};
struct buffer {
    VABufferType type;
    void *p;
    size_t n;
    VAImage image;
    struct decode *owner;
};
struct driver {
    struct surface surf[MAX_SLOTS];
    struct buffer buf[MAX_BUF];
    struct decode streams[MAX_CTX];
};
static struct decode *decoder(CTX, VAContextID id)
{
    if (!id || id > MAX_CTX || !D->streams[id - 1].opened)
        return NULL;
    return &D->streams[id - 1];
}
/* Some image calls call other VA entry points. Serialize access to the
 * display tables and partial pictures, including on early error returns. */
static pthread_mutex_t objects = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
static void unlock_objects(pthread_mutex_t **guard) { pthread_mutex_unlock(*guard); }
#define LOCK_OBJECTS                                                                              \
    pthread_mutex_t *guard __attribute__((cleanup(unlock_objects))) = &objects;                     \
    pthread_mutex_lock(guard)
#endif
