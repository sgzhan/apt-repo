/* SPDX-License-Identifier: MIT
 * Installed by the decoder *after* creating its single UNIX listener.
 * No new sockets, programs, processes, network, tracing or mount operations.
 * Only pthreads can be created. Vendor file/device access is also restricted
 * by a per-lane mount namespace and the absence of any user or network files.
 */
#ifndef L540_ISOLATE_H
#define L540_ISOLATE_H
#include <sched.h>
#include <seccomp.h>
#include <sys/prctl.h>
#include <sys/resource.h>
static int restrict_worker(void)
{
    const struct rlimit nofiles = {384, 384}, core = {0, 0}, files = {8388608, 8388608};
    if (setrlimit(RLIMIT_NOFILE, &nofiles) || setrlimit(RLIMIT_CORE, &core) ||
        setrlimit(RLIMIT_FSIZE, &files) || prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0))
        return -1;
    scmp_filter_ctx ctx = seccomp_init(SCMP_ACT_ERRNO(EPERM));
    if (!ctx)
        return -1;
    static const int allow[] = {SCMP_SYS(accept4),
                                SCMP_SYS(setsockopt),
                                SCMP_SYS(getsockopt),
                                SCMP_SYS(recvfrom),
                                SCMP_SYS(sendto),
                                SCMP_SYS(sendmsg),
                                SCMP_SYS(shutdown),
                                SCMP_SYS(ppoll),
                                SCMP_SYS(pselect6),
                                SCMP_SYS(pipe2),
                                SCMP_SYS(eventfd2),
                                SCMP_SYS(openat),
                                SCMP_SYS(read),
                                SCMP_SYS(readv),
                                SCMP_SYS(pread64),
                                SCMP_SYS(write),
                                SCMP_SYS(writev),
                                SCMP_SYS(fstat),
                                SCMP_SYS(newfstatat),
                                SCMP_SYS(statx),
                                SCMP_SYS(lseek),
                                SCMP_SYS(readlinkat),
                                SCMP_SYS(faccessat),
                                SCMP_SYS(faccessat2),
                                SCMP_SYS(fcntl),
                                SCMP_SYS(dup),
                                SCMP_SYS(dup3),
                                SCMP_SYS(close),
                                SCMP_SYS(ioctl),
                                SCMP_SYS(getdents64),
                                SCMP_SYS(brk),
                                SCMP_SYS(mmap),
                                SCMP_SYS(munmap),
                                SCMP_SYS(mprotect),
                                SCMP_SYS(mremap),
                                SCMP_SYS(madvise),
                                SCMP_SYS(futex),
                                SCMP_SYS(set_robust_list),
                                SCMP_SYS(rseq),
                                SCMP_SYS(getpid),
                                SCMP_SYS(gettid),
                                SCMP_SYS(getuid),
                                SCMP_SYS(geteuid),
                                SCMP_SYS(getgid),
                                SCMP_SYS(getegid),
                                SCMP_SYS(rt_sigaction),
                                SCMP_SYS(rt_sigreturn),
                                SCMP_SYS(rt_sigprocmask),
                                SCMP_SYS(sigaltstack),
                                SCMP_SYS(clock_gettime),
                                SCMP_SYS(gettimeofday),
                                SCMP_SYS(clock_nanosleep),
                                SCMP_SYS(nanosleep),
                                SCMP_SYS(setitimer),
                                SCMP_SYS(sched_getaffinity),
                                SCMP_SYS(sched_yield),
                                SCMP_SYS(getrandom),
                                SCMP_SYS(uname),
                                SCMP_SYS(sysinfo),
                                SCMP_SYS(getrusage),
                                SCMP_SYS(prlimit64),
                                SCMP_SYS(exit_group),
                                SCMP_SYS(exit)};
    for (unsigned i = 0; i < sizeof(allow) / sizeof(allow[0]); i++)
        if (seccomp_rule_add(ctx, SCMP_ACT_ALLOW, allow[i], 0))
            return -1;
    if (seccomp_rule_add(ctx, SCMP_ACT_ALLOW, SCMP_SYS(clone), 1,
                         SCMP_A0(SCMP_CMP_MASKED_EQ, CLONE_THREAD | CLONE_VM | CLONE_SIGHAND,
                                 CLONE_THREAD | CLONE_VM | CLONE_SIGHAND)) ||
        seccomp_rule_add(ctx, SCMP_ACT_ERRNO(ENOSYS), SCMP_SYS(clone3), 0) ||
        seccomp_rule_add(ctx, SCMP_ACT_ALLOW, SCMP_SYS(prctl), 1,
                         SCMP_A0(SCMP_CMP_EQ, PR_SET_NAME, 0)) ||
        seccomp_rule_add(ctx, SCMP_ACT_ALLOW, SCMP_SYS(prctl), 1,
                         SCMP_A0(SCMP_CMP_EQ, PR_GET_NAME, 0)) ||
        seccomp_load(ctx))
        return -1;
    seccomp_release(ctx);
    // A broken policy must fail closed before any stream packet is accepted.
    if (socket(AF_UNIX, SOCK_STREAM, 0) != -1 || errno != EPERM)
        return -1;
    return 0;
}
#endif
