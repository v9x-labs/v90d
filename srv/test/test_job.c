/* Tests for the daemon's jobs (srv/job.c): programs run without fork(),
 * their exit status, their standard input and output through pipes, the
 * descriptors and environment they are given, a poll that never waits and
 * a job stopped while it runs. Needs /bin/sh, true, false and sleep. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>
#include "test.h"
#include "job.h"

static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}
static void nap_ms(long ms) { struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }

/* polled every millisecond until it ends (5 s at most): what job_poll said */
static int settle(job_t *j)
{
    int i, r = JOB_RUNNING;
    for (i = 0; i < 5000 && (r = job_poll(j)) == JOB_RUNNING; i++) nap_ms(1);
    return r;
}

/* a command through sh: its exit status */
static int sh_status(const char *cmd, const int *fds, int nfd, unsigned flags)
{
    job_t j = { 0, 0 };
    if (job_shell(&j, cmd, fds, nfd, flags) < 0) return -100;
    return settle(&j);
}

/* everything the command writes on its standard output, into buf; its status */
static int sh_output(const char *cmd, char *buf, size_t cap)
{
    job_t j = { 0, 0 };
    int pp[2], fds[2], r;
    size_t n = 0;
    ssize_t k;
    buf[0] = 0;
    if (pipe2(pp, O_CLOEXEC) < 0) return -100;
    fds[0] = -1; fds[1] = pp[1];
    r = job_shell(&j, cmd, fds, 2, 0);
    close(pp[1]);
    if (r < 0) { close(pp[0]); return -100; }
    while (n < cap - 1 && (k = read(pp[0], buf + n, cap - 1 - n)) > 0) n += (size_t)k;
    buf[n] = 0;
    close(pp[0]);
    return settle(&j);
}

static volatile int held;
static int vfork_holds(void)
{
    pid_t pid = vfork();
    if (pid == 0) { held = 1; _exit(0); }
    (void)waitpid(pid, NULL, 0);
    return held;
}

/* From a real-time process, as the daemon is, on a CPU that others keep
 * busy: the start of a job does not wait for its turn among them, and the
 * program itself runs at normal priority. Needs the right to real-time
 * priority (root), and a vfork that holds the caller until the program runs
 * (qemu's user emulation makes a plain fork of it): left out without them.
 * In a child, so that the rest of the tests run as they are. */
static int realtime(void)
{
    struct sched_param sp;
    struct timespec a, b;
    cpu_set_t one;
    pid_t busy[2];
    job_t j = { 0, 0 };
    char out[64];
    int i, late = 0, bad = 0;
    const char *const argv[] = { "true", NULL };

    if (!vfork_holds()) return 77;
    CPU_ZERO(&one); CPU_SET(sched_getcpu(), &one);
    memset(&sp, 0, sizeof sp); sp.sched_priority = 50;
    if (sched_setaffinity(0, sizeof one, &one) < 0) return 77;
    for (i = 0; i < 2; i++) if ((busy[i] = fork()) == 0) for (;;) ;
    if (sched_setscheduler(0, SCHED_FIFO, &sp) < 0) bad = 77;
    for (i = 0; i < 40 && !bad; i++) {
        clock_gettime(CLOCK_MONOTONIC, &a);
        if (job_spawn(&j, "true", argv, NULL, NULL, 0, JOB_PATH) < 0) bad = 1;
        clock_gettime(CLOCK_MONOTONIC, &b);
        if ((b.tv_sec - a.tv_sec) * 1000000L + (b.tv_nsec - a.tv_nsec) / 1000 > 1500) late++;
        (void)job_wait(&j);
    }
    /* field 41 of its stat: the policy, 0 = SCHED_OTHER */
    if (!bad && (sh_output("read -r l < /proc/$$/stat; set -- $l; shift 40; echo policy $1", out, sizeof out) != 0
                 || strcmp(out, "policy 0\n") != 0)) bad = 2;
    for (i = 0; i < 2; i++) { (void)kill(busy[i], SIGKILL); (void)waitpid(busy[i], NULL, 0); }
    if (!bad) printf("    40 jobs started by a real-time process on a busy CPU: %d took over 1.5 ms\n", late);
    return bad ? bad : late > 10 ? 3 : 0;
}

int main(void)
{
    job_t j = { 0, 0 };
    char out[256];
    int r, i, pp[2], fds[4];
    long t0;
    sigset_t none, now;

    (void)signal(SIGPIPE, SIG_IGN);                     /* a pipe nobody reads: a failed write, not the end */

    /* a job never started is none */
    CHECK_EQ_I(job_poll(&j), JOB_NONE);
    CHECK_EQ_I(job_wait(&j), JOB_NONE);
    CHECK_EQ_I(job_kill(&j), JOB_NONE);

    /* exit statuses: a program by its path, through PATH, through sh */
    {
        const char *const t[] = { "true", NULL }, *const f[] = { "false", NULL };
        CHECK_EQ_I(job_spawn(&j, "true", t, NULL, NULL, 0, JOB_PATH), 0);
        CHECK(j.pid > 0);
        CHECK_EQ_I(settle(&j), 0);
        CHECK_EQ_I(j.pid, 0);
        CHECK_EQ_I(job_poll(&j), JOB_NONE);              /* reaped once only */
        CHECK_EQ_I(job_spawn(&j, "false", f, NULL, NULL, 0, JOB_PATH), 0);
        CHECK_EQ_I(settle(&j), 1);
        /* without JOB_PATH a bare name is not looked for */
        CHECK_EQ_I(job_spawn(&j, "true", t, NULL, NULL, 0, 0), 0);
        CHECK_EQ_I(settle(&j), 127);
        /* a program that is not there */
        CHECK_EQ_I(job_spawn(&j, "/nonexistent/v90d-job", t, NULL, NULL, 0, 0), 0);
        CHECK_EQ_I(settle(&j), 127);
        CHECK_EQ_I(job_spawn(&j, "v90d-no-such-program", t, NULL, NULL, 0, JOB_PATH), 0);
        CHECK_EQ_I(settle(&j), 127);
    }
    CHECK_EQ_I(sh_status("exit 3", NULL, 0, 0), 3);
    CHECK_EQ_I(sh_status("exit 0", NULL, 0, 0), 0);
    CHECK_EQ_I(sh_status("kill -TERM $$", NULL, 0, 0), 128 + SIGTERM);

    /* standard output through a pipe (whose descriptor is close-on-exec here) */
    CHECK_EQ_I(sh_output("echo hello; echo there", out, sizeof out), 0);
    CHECK(strcmp(out, "hello\nthere\n") == 0);

    /* standard input from a pipe */
    CHECK(pipe2(pp, O_CLOEXEC) == 0);
    fds[0] = pp[0];
    CHECK_EQ_I(job_shell(&j, "read x; exit $x", fds, 1, 0), 0);
    close(pp[0]);
    CHECK(write(pp[1], "5\n", 2) == 2);
    close(pp[1]);
    CHECK_EQ_I(settle(&j), 5);

    /* a descriptor given as itself loses close-on-exec too */
    CHECK(pipe2(pp, O_CLOEXEC) == 0);
    r = fcntl(pp[0], F_DUPFD_CLOEXEC, 20); close(pp[0]); pp[0] = r;    /* both ends away from 3 */
    r = fcntl(pp[1], F_DUPFD_CLOEXEC, 21); close(pp[1]); pp[1] = r;
    close(3);
    r = fcntl(pp[1], F_DUPFD_CLOEXEC, 3);
    CHECK_EQ_I(r, 3);
    close(pp[1]);
    fds[0] = fds[1] = fds[2] = -1; fds[3] = 3;
    CHECK_EQ_I(job_shell(&j, "echo three >&3", fds, 4, 0), 0);
    close(3);
    r = (int)read(pp[0], out, sizeof out - 1);
    out[r > 0 ? r : 0] = 0;
    close(pp[0]);
    CHECK(strcmp(out, "three\n") == 0);
    CHECK_EQ_I(settle(&j), 0);

    /* JOB_CLOSE_REST: a descriptor the program was not meant to have
     * (opened without close-on-exec) is gone; without it the program has it */
    CHECK(pipe(pp) == 0);
    r = dup2(pp[1], 9);                                 /* (sh takes one digit after >&) */
    CHECK_EQ_I(r, 9);
    CHECK_EQ_I(sh_status("( : >&9 ) 2>/dev/null && exit 1; exit 0", NULL, 0, JOB_CLOSE_REST), 0);
    CHECK_EQ_I(sh_status("( : >&9 ) 2>/dev/null && exit 1; exit 0", NULL, 0, 0), 1);
    /* with the output given and the rest closed: the output still works */
    {
        job_t k = { 0, 0 }; int p2[2]; ssize_t n;
        CHECK(pipe2(p2, O_CLOEXEC) == 0);
        fds[0] = -1; fds[1] = p2[1];
        CHECK_EQ_I(job_shell(&k, "( : >&9 ) 2>/dev/null && echo open || echo closed", fds, 2, JOB_CLOSE_REST), 0);
        close(p2[1]);
        n = read(p2[0], out, sizeof out - 1);
        out[n > 0 ? n : 0] = 0;
        close(p2[0]);
        CHECK(strcmp(out, "closed\n") == 0);
        CHECK_EQ_I(settle(&k), 0);
    }
    close(9); close(pp[0]); close(pp[1]);

    /* the environment: this process's, or the one given */
    CHECK(setenv("V90D_JOB_T", "6", 1) == 0);
    CHECK_EQ_I(sh_status("exit $V90D_JOB_T", NULL, 0, 0), 6);
    {
        const char *const argv[] = { "sh", "-c", "[ -z \"$V90D_JOB_T\" ] || exit 1; exit $V90D_JOB_U", NULL };
        const char *const envp[] = { "V90D_JOB_U=7", NULL };
        CHECK_EQ_I(job_spawn(&j, "/bin/sh", argv, envp, NULL, 0, 0), 0);
        CHECK_EQ_I(settle(&j), 7);
    }

    /* JOB_SETSID: the program leads a session of its own */
    CHECK_EQ_I(sh_status("read -r p c s pp g sid rest < /proc/$$/stat; [ \"$sid\" = \"$$\" ]", NULL, 0, JOB_SETSID), 0);
    CHECK_EQ_I(sh_status("read -r p c s pp g sid rest < /proc/$$/stat; [ \"$sid\" = \"$$\" ]", NULL, 0, 0), 1);

    /* the caller's signal mask is as it was */
    sigemptyset(&none);
    CHECK(sigprocmask(SIG_SETMASK, &none, NULL) == 0);
    CHECK_EQ_I(sh_status("exit 0", NULL, 0, 0), 0);
    CHECK(sigprocmask(SIG_SETMASK, NULL, &now) == 0);
    CHECK(!sigismember(&now, SIGTERM) && !sigismember(&now, SIGCHLD) && !sigismember(&now, SIGUSR1));

    /* one program at a time in a job */
    {
        const char *const argv[] = { "sleep", "10", NULL };
        CHECK_EQ_I(job_spawn(&j, "sleep", argv, NULL, NULL, 0, JOB_PATH), 0);
        errno = 0;
        CHECK_EQ_I(job_spawn(&j, "sleep", argv, NULL, NULL, 0, JOB_PATH), -1);
        CHECK_EQ_I(errno, EBUSY);
        /* a poll never waits for it */
        t0 = now_ms();
        for (i = 0; i < 100; i++) r = job_poll(&j);
        CHECK_EQ_I(r, JOB_RUNNING);
        CHECK(now_ms() - t0 < 100);
        /* stopped while it runs, and reaped */
        t0 = now_ms();
        CHECK_EQ_I(job_kill(&j), 128 + SIGKILL);
        CHECK(now_ms() - t0 < 1000);
        CHECK_EQ_I(j.pid, 0);
        CHECK_EQ_I(job_poll(&j), JOB_NONE);
        /* told to end, then waited for */
        CHECK_EQ_I(job_spawn(&j, "sleep", argv, NULL, NULL, 0, JOB_PATH), 0);
        CHECK_EQ_I(job_signal(&j, SIGTERM), 0);
        CHECK_EQ_I(job_wait(&j), 128 + SIGTERM);
        CHECK_EQ_I(job_signal(&j, SIGTERM), -1);         /* none running */
    }
    /* a job that ended by itself is still reaped by a wait */
    CHECK_EQ_I(job_shell(&j, "exit 4", NULL, 0, 0), 0);
    nap_ms(50);
    CHECK_EQ_I(job_wait(&j), 4);

    /* dropped: the job is free at once, what ran is killed and reaped later */
    for (i = 0; i < 20; i++) {                          /* more than wait for it at a time */
        const char *const argv[] = { "sleep", "10", NULL };
        CHECK_EQ_I(job_spawn(&j, "sleep", argv, NULL, NULL, 0, JOB_PATH), 0);
        job_drop(&j);
        CHECK_EQ_I(job_poll(&j), JOB_NONE);
    }
    for (i = 0; i < 100; i++) { job_reap(); nap_ms(2); }
    CHECK(waitpid(-1, NULL, WNOHANG) == -1);            /* no child is left */

    /* JOB_WITH_US: the program ends when the process that started it does,
     * though it holds a pipe that nobody reads; without the flag it goes on */
    for (i = 0; i < 2; i++) {
        int pp[2], k;
        pid_t us, it = 0;
        CHECK_EQ_I(pipe(pp), 0);
        if ((us = fork()) == 0) {
            const char *const argv[] = { "sleep", "20", NULL };
            job_t c = { 0, 0 };
            if (job_spawn(&c, "sleep", argv, NULL, NULL, 0, JOB_PATH | JOB_CLOSE_REST | (i ? JOB_WITH_US : 0)) < 0) c.pid = 0;
            if (write(pp[1], &c.pid, sizeof c.pid) < 0) { }
            nap_ms(50);
            _exit(0);
        }
        CHECK(read(pp[0], &it, sizeof it) == (ssize_t)sizeof it && it > 1);
        CHECK(waitpid(us, NULL, 0) == us);
        close(pp[0]); close(pp[1]);
        for (k = 0; i && k < 200 && it > 1 && kill(it, 0) == 0; k++) nap_ms(5);
        if (it > 1) { CHECK_EQ_I(kill(it, 0), i ? -1 : 0); if (!i) (void)kill(it, SIGKILL); }
    }

    fflush(stdout);
    if ((i = (int)fork()) == 0) { r = realtime(); fflush(stdout); _exit(r); }
    CHECK(waitpid((pid_t)i, &r, 0) == (pid_t)i && WIFEXITED(r));
    if (WEXITSTATUS(r) == 77) printf("    (no real-time priority, or no true vfork, here: a job's start on a busy CPU is not timed)\n");
    else CHECK_EQ_I(WEXITSTATUS(r), 0);

    T_REPORT("job");
}
