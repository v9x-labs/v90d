/* Other programs run from the daemon (wget, sh -c, openvpn, the flash tool)
 * without fork(). A fork of the daemon copies the page tables of its locked
 * memory and write-protects every page, and the loop then takes a
 * copy-on-write fault (with a cache flush) at each page it writes next,
 * while a call may be running on the other line. A job is started with
 * vfork() and exec instead: the child borrows the daemon's memory until it
 * becomes the program, and nothing is copied. A child that runs code of the
 * daemon itself (no exec) still needs fork().
 *
 * The child runs at normal priority (SCHED_OTHER), with no locked memory
 * (exec drops mlockall), the daemon's signal mask and its signal handlers
 * back to the default. The caller owns the job_t; one program at a time in
 * each. Daemon and tests; Linux (POSIX and vfork). */
#ifndef V90D_SRV_JOB_H
#define V90D_SRV_JOB_H
#include <sys/types.h>

typedef struct {
    pid_t pid;              /* the program running, 0 = none */
    int   status;           /* the last one's wait status, once seen to end (-1: lost) */
} job_t;

/* flags for job_spawn */
#define JOB_CLOSE_REST 1u   /* every descriptor from 3 (or nfd, if more) to 1023 is closed in the child */
#define JOB_SETSID     2u   /* the child is a session of its own (setsid) */
#define JOB_PATH       4u   /* a prog without '/' is looked for in PATH, as execvp does */
#define JOB_WITH_US    8u   /* the program gets SIGTERM when this process ends, however it ends */

/* job_poll, job_wait */
#define JOB_NONE    (-2)    /* nothing started, or it was reaped already */
#define JOB_RUNNING (-1)

/* Start prog with argv (argv[0] as given; NULL-terminated) and envp (NULL:
 * this process's environment). For i < nfd, fds[i] >= 0 becomes the
 * child's descriptor i (dup2, in that order, without FD_CLOEXEC); -1 leaves
 * it as it is. 0, or -1 with errno (EBUSY: the job still runs). A program
 * that cannot be run ends with status 127, a descriptor that cannot be
 * given with 126 (as from the shell). */
int job_spawn(job_t *j, const char *prog, const char *const argv[], const char *const envp[],
              const int *fds, int nfd, unsigned flags);
/* /bin/sh -c cmd, the same way */
int job_shell(job_t *j, const char *cmd, const int *fds, int nfd, unsigned flags);

/* Without waiting: JOB_RUNNING while it runs, JOB_NONE when there is none.
 * Otherwise it has just ended and is reaped (j->pid 0, j->status its wait
 * status): its exit status 0..255, or 128 + the signal that ended it, or
 * 255 when it was lost (not our child any more). */
int job_poll(job_t *j);
/* the same, waiting for it to end */
int job_wait(job_t *j);
/* signal sig to it, when it runs; 0, or -1 with errno */
int job_signal(job_t *j, int sig);
/* stopped (SIGKILL) and reaped; job_wait's result. Waits until it is gone,
 * which takes a child at normal priority a turn of the CPU: for the
 * daemon's own end and for tests, not for its loop. */
int job_kill(job_t *j);
/* The same without waiting, for the loop: stopped, and the job free for
 * another program at once. What is not gone yet is reaped by job_reap, to be
 * called now and then (the daemon does once a block). */
void job_drop(job_t *j);
/* a child of the daemon's own (fork) that was sent SIGKILL: reaped the same way */
void job_bury(pid_t pid);
void job_reap(void);
int  job_dying(void);       /* how many are still to be reaped by it */

#endif
