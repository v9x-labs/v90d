/* See job.h. vfork() is gone from POSIX 2008 but Linux, glibc and
 * uClibc-ng all have it; posix_spawn() would do the same on glibc, but
 * uClibc-ng's falls back to fork() as soon as there is a descriptor to give
 * or a priority to change, which is nearly every job here. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include "job.h"

extern char **environ;

#ifdef NSIG
#define JOB_NSIG NSIG
#else
#define JOB_NSIG 65
#endif
#define JOB_FD_MAX 1024             /* JOB_CLOSE_REST closes up to here, as child_plain did */

/* In the child: every descriptor from lo up closed. poll() tells in one
 * call which of 64 are open (the others come back POLLNVAL), so a thousand
 * closes of nothing are not made while the daemon waits. */
static void close_from(int lo)
{
    struct pollfd p[64];
    int base, n, k;
    for (base = lo; base < JOB_FD_MAX; base += n) {
        n = JOB_FD_MAX - base < 64 ? JOB_FD_MAX - base : 64;
        for (k = 0; k < n; k++) { p[k].fd = base + k; p[k].events = 0; p[k].revents = 0; }
        if (poll(p, (nfds_t)n, 0) < 0) { for (k = 0; k < n; k++) (void)close(base + k); continue; }
        for (k = 0; k < n; k++) if (!(p[k].revents & POLLNVAL)) (void)close(base + k);
    }
}

/* In the child, between vfork() and exec: it runs in the daemon's memory
 * and on its stack while the daemon waits, so only system calls that change
 * this process alone (no malloc, no stdio, no setenv), and it never returns.
 * A real-time caller's child stays real-time, one below it, until it has
 * become the program: the caller waits for that, and a child already at
 * normal priority would first queue behind whatever else is running.
 * job_spawn takes the priority away the moment it goes on. */
typedef struct {
    const char *prog, *path;            /* path: PATH, when prog is to be looked for there */
    char *const *argv, *const *envp;
    const int *fds; int nfd; unsigned flags;
    sigset_t mask;                      /* the caller's, for the program */
    int prio;                           /* the caller's SCHED_FIFO priority, 0 = none */
} spawn_t;
static void child(const spawn_t *s)
{
    struct sigaction sa;
    struct sched_param sp;
    const char *prog = s->prog, *path = s->path;
    int i;
    /* a handler of the daemon's would run here, on the daemon's memory:
     * back to the default (every signal is blocked until then) */
    for (i = 1; i < JOB_NSIG; i++) {
        if (sigaction(i, NULL, &sa) < 0 || sa.sa_handler == SIG_DFL || sa.sa_handler == SIG_IGN) continue;
        memset(&sa, 0, sizeof sa);
        sa.sa_handler = SIG_DFL;
        (void)sigaction(i, &sa, NULL);
    }
    if (s->flags & JOB_SETSID) (void)setsid();
    if (s->flags & JOB_WITH_US) (void)prctl(PR_SET_PDEATHSIG, SIGTERM, 0, 0, 0);
    for (i = 0; i < s->nfd; i++) {
        if (s->fds[i] < 0) continue;
        if (s->fds[i] == i) { if (fcntl(i, F_SETFD, 0) < 0) _exit(126); }    /* dup2 would leave close-on-exec */
        else if (dup2(s->fds[i], i) < 0) _exit(126);
    }
    if (s->flags & JOB_CLOSE_REST) close_from(s->nfd > 3 ? s->nfd : 3);
    (void)sigprocmask(SIG_SETMASK, &s->mask, NULL);
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = s->prio > 1 ? s->prio - 1 : 0;
    (void)sched_setscheduler(0, s->prio > 1 ? SCHED_FIFO : SCHED_OTHER, &sp);
    if (path && !strchr(prog, '/')) {
        /* each directory of PATH in turn, as execvp (which is not safe here) */
        size_t lp = strlen(prog);
        char buf[512];
        for (;;) {
            const char *e = strchr(path, ':');
            size_t n = e ? (size_t)(e - path) : strlen(path);
            if (n == 0) { buf[0] = '.'; n = 1; } else if (n < sizeof buf) memcpy(buf, path, n);
            if (n + 1 + lp < sizeof buf) {
                buf[n] = '/';
                memcpy(buf + n + 1, prog, lp + 1);
                (void)execve(buf, s->argv, s->envp);
            }
            if (!e) break;
            path = e + 1;
        }
        _exit(127);
    }
    (void)execve(prog, s->argv, s->envp);
    _exit(127);
}

/* vfork() alone, apart from job_spawn's locals: nothing of ours is live
 * across it but s */
static pid_t start(const spawn_t *s)
{
    pid_t pid = vfork();
    if (pid == 0) child(s);
    return pid;
}

int job_spawn(job_t *j, const char *prog, const char *const argv[], const char *const envp[],
              const int *fds, int nfd, unsigned flags)
{
    spawn_t s;
    struct sched_param sp;
    sigset_t all;
    pid_t pid;
    int e;
    if (j->pid > 0) { errno = EBUSY; return -1; }
    if (!prog || !argv || !argv[0] || nfd < 0 || (nfd > 0 && !fds)) { errno = EINVAL; return -1; }
    s.prog = prog; s.path = NULL;
    s.argv = (char *const *)argv; s.envp = envp ? (char *const *)envp : environ;
    s.fds = fds; s.nfd = nfd; s.flags = flags;
    if (flags & JOB_PATH) { s.path = getenv("PATH"); if (!s.path) s.path = "/bin:/usr/bin"; }
    memset(&sp, 0, sizeof sp);
    s.prio = sched_getscheduler(0) == SCHED_FIFO && sched_getparam(0, &sp) == 0 ? sp.sched_priority : 0;
    sigfillset(&all);
    if (sigprocmask(SIG_SETMASK, &all, &s.mask) < 0) return -1;
    pid = start(&s);
    e = errno;                          /* (only meaningful when vfork failed: the child shares it) */
    if (pid > 0 && s.prio > 1) {        /* the program runs, but not before us: at normal priority from here */
        memset(&sp, 0, sizeof sp);
        (void)sched_setscheduler(pid, SCHED_OTHER, &sp);
    }
    (void)sigprocmask(SIG_SETMASK, &s.mask, NULL);
    if (pid < 0) { errno = e; return -1; }
    j->pid = pid; j->status = 0;
    return 0;
}

int job_shell(job_t *j, const char *cmd, const int *fds, int nfd, unsigned flags)
{
    const char *argv[4];
    if (!cmd) { errno = EINVAL; return -1; }
    argv[0] = "sh"; argv[1] = "-c"; argv[2] = cmd; argv[3] = NULL;
    return job_spawn(j, "/bin/sh", argv, NULL, fds, nfd, flags);
}

/* waitpid's answer r (st its status) for a job that has ended */
static int ended(job_t *j, pid_t r, int st)
{
    j->pid = 0;
    if (r < 0) { j->status = -1; return 255; }
    j->status = st;
    if (WIFEXITED(st)) return WEXITSTATUS(st);
    if (WIFSIGNALED(st)) return 128 + WTERMSIG(st);
    return 255;
}

int job_poll(job_t *j)
{
    pid_t r;
    int st = 0;
    if (j->pid <= 0) return JOB_NONE;
    do r = waitpid(j->pid, &st, WNOHANG); while (r < 0 && errno == EINTR);
    if (r == 0) return JOB_RUNNING;
    return ended(j, r, st);
}

int job_wait(job_t *j)
{
    pid_t r;
    int st = 0;
    if (j->pid <= 0) return JOB_NONE;
    do r = waitpid(j->pid, &st, 0); while (r < 0 && errno == EINTR);
    return ended(j, r, st);
}

int job_signal(job_t *j, int sig)
{
    if (j->pid <= 0) { errno = ESRCH; return -1; }
    return kill(j->pid, sig);
}

int job_kill(job_t *j)
{
    if (j->pid <= 0) return JOB_NONE;
    (void)kill(j->pid, SIGKILL);
    return job_wait(j);
}

/* children that were killed and are not gone yet */
static pid_t dying[16];
static int n_dying;

int job_dying(void) { return n_dying; }

void job_reap(void)
{
    int i, st;
    for (i = 0; i < n_dying; ) {
        pid_t r = waitpid(dying[i], &st, WNOHANG);
        if (r == 0 || (r < 0 && errno == EINTR)) i++;
        else dying[i] = dying[--n_dying];
    }
}

void job_bury(pid_t pid)
{
    int st;
    if (pid <= 0) return;
    if (n_dying == (int)(sizeof dying / sizeof dying[0])) job_reap();
    if (n_dying == (int)(sizeof dying / sizeof dying[0])) {         /* more than there can be */
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) ;
        return;
    }
    dying[n_dying++] = pid;
    job_reap();
}

void job_drop(job_t *j)
{
    if (j->pid <= 0) return;
    (void)kill(j->pid, SIGKILL);
    job_bury(j->pid);
    j->pid = 0; j->status = -1;
}
