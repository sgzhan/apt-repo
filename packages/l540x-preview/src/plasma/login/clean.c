// SPDX-License-Identifier: MIT
// glibc has already recorded the search path for this image. Do not pass
// private libraries on to terminals, arbitrary child programs or D-Bus.
#include <stdlib.h>
#include <unistd.h>

__attribute__((constructor)) static void clean(void)
{
    if (!getuid() || getuid() != geteuid() || getgid() != getegid())
        _exit(126);
    if (unsetenv("LD_LIBRARY_PATH") || unsetenv("LD_PRELOAD"))
        _exit(126);
}
