/* The start-up picture of a call. See callspec.h. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "callspec.h"

void callspec_begin(callspec_t *p, v90m_t *m)
{
    p->m = NULL; p->live = 0; p->kept = 0;
    if (!m) return;
    v90m_spec_init(&p->rx);
    v90m_spec_init(&p->tx);
    if (v90m_spec_attach(m, &p->rx, &p->tx) != 0) return;
    p->m = m; p->live = 1; p->kept = 1;
}

void callspec_watch(callspec_t *p, int dce_state)
{
    if (p->live && dce_state != DCE_TRAINING) {
        v90m_spec_freeze(&p->rx);
        v90m_spec_freeze(&p->tx);
        p->live = 0;
    }
}

void callspec_end(callspec_t *p)
{
    if (p->live) {
        v90m_spec_freeze(&p->rx);
        v90m_spec_freeze(&p->tx);
        p->live = 0;
    }
    if (p->m) (void)v90m_spec_attach(p->m, NULL, NULL);    /* detaching cannot fail */
    p->m = NULL;
}

/* "<port>-<call><ext>": 1 and the call number when name is one of port's */
static int named(const char *name, int port, const char *ext, uint32_t *call)
{
    uint32_t v = 0;
    const char *q = name;
    if (q[0] != (char)('0' + port) || q[1] != '-') return 0;
    q += 2;
    if (*q < '0' || *q > '9') return 0;
    while (*q >= '0' && *q <= '9' && v < 100000000u) v = v * 10u + (uint32_t)(*q++ - '0');
    if (strcmp(q, ext) != 0) return 0;
    *call = v;
    return 1;
}
static int picture_of(const char *name, int port, uint32_t *call) { return named(name, port, ".bin", call); }
static int temp_of(const char *name, int port) { uint32_t c; return named(name, port, ".tmp", &c); }

/* every picture of port but the newest keep: deleted */
static void prune(const char *dir, int port, int keep)
{
    uint32_t top[CALLSPEC_KEEP * 2], c;
    int n = 0, i, j;
    char path[300];
    DIR *dd;
    struct dirent *e;
    if (keep < 1) keep = 1;
    if (keep > (int)(sizeof top / sizeof top[0])) keep = (int)(sizeof top / sizeof top[0]);
    if (!(dd = opendir(dir))) return;
    while ((e = readdir(dd)) != NULL) {         /* the keep highest numbers, highest first */
        if (!picture_of(e->d_name, port, &c)) continue;
        for (i = 0; i < n && top[i] > c; i++) { }
        if (i >= keep) continue;
        for (j = n < keep ? n : keep - 1; j > i; j--) top[j] = top[j - 1];
        top[i] = c;
        if (n < keep) n++;
    }
    if (n < keep) { closedir(dd); return; }
    rewinddir(dd);
    while ((e = readdir(dd)) != NULL) {
        if (!picture_of(e->d_name, port, &c) || c >= top[keep - 1]) continue;
        if (snprintf(path, sizeof path, "%s/%s", dir, e->d_name) < (int)sizeof path) (void)unlink(path);
    }
    closedir(dd);
}

int callspec_store(const char *dir, int port, uint32_t call, const callspec_t *p, int keep)
{
    static uint8_t buf[CALLSPEC_BLOCK_MAX];
    const v90m_spec_t *const part[2] = { &p->rx, &p->tx };
    char path[300], tmp[300];
    int fd, k, e;
    if (!dir) dir = CALLSPEC_DIR;
    if (port < 1 || port > 9 || !p->kept) { errno = EINVAL; return -1; }
    if (mkdir(dir, 0755) < 0 && errno != EEXIST) return -1;
    if (snprintf(path, sizeof path, "%s/%d-%lu.bin", dir, port, (unsigned long)call) >= (int)sizeof path
        || snprintf(tmp, sizeof tmp, "%s/.%d-%lu.tmp", dir, port, (unsigned long)call) >= (int)sizeof tmp) {
        errno = ENAMETOOLONG; return -1;
    }
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    for (k = 0; k < 2; k++) {
        size_t n = v90m_spec_write(part[k], buf, sizeof buf), at = 0;
        /* the size the record needs, always; written only when it fits */
        if (n < V90M_SPEC_HDR || n > sizeof buf) { errno = EINVAL; goto fail; }
        while (at < n) {
            ssize_t r = write(fd, buf + at, n - at);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) goto fail;
            at += (size_t)r;
        }
    }
    if (close(fd) < 0) { fd = -1; goto fail; }
    if (rename(tmp, path) < 0) { fd = -1; goto fail; }
    prune(dir, port, keep);
    return 0;
fail:
    e = errno;
    if (fd >= 0) close(fd);
    (void)unlink(tmp);
    errno = e;
    return -1;
}

void callspec_clear(const char *dir)
{
    char path[300];
    DIR *dd;
    struct dirent *e;
    if (!dir) dir = CALLSPEC_DIR;
    if (!(dd = opendir(dir))) return;
    while ((e = readdir(dd)) != NULL) {
        const char *n = e->d_name;
        uint32_t c;
        int port, ours = 0;
        for (port = 1; port <= 9 && !ours; port++) ours = picture_of(n, port, &c) || (n[0] == '.' && temp_of(n + 1, port));
        if (ours && snprintf(path, sizeof path, "%s/%s", dir, n) < (int)sizeof path) (void)unlink(path);
    }
    closedir(dd);
}
