#ifndef L540_LAB_LOG_H
#define L540_LAB_LOG_H

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

/* stdout and stderr are also used by other browser processes. Keep each
 * observation in a single write, shorter than the POSIX minimum PIPE_BUF. */
static void __attribute__((format(printf, 2, 3))) lab_event(const char *source,
                                                            const char *fmt, ...)
{
    int saved = errno;
    if (getenv("LAB_EGL_LOG")) {
        char line[512];
        int prefix = snprintf(line, sizeof(line), "%s %d ", source, getpid());
        if (prefix > 0 && (size_t)prefix < sizeof(line) - 1) {
            va_list ap;
            va_start(ap, fmt);
            int n = vsnprintf(line + prefix, sizeof(line) - prefix, fmt, ap);
            va_end(ap);
            if (n >= 0) {
                size_t len = (size_t)prefix + n;
                if (len >= sizeof(line))
                    len = sizeof(line) - 1;
                line[len++] = '\n';
                ssize_t written;
                do {
                    written = write(STDERR_FILENO, line, len);
                } while (written < 0 && errno == EINTR);
            }
        }
    }
    errno = saved;
}
#endif
