/*
 * cpustat.c - per-thread and whole-unit processor use (see cpustat.h).
 * QNX: DCMD_PROC_TIDSTATUS on /proc/self/as (sutime = run time in ns, the
 * name from pthread_getname_np); the unit's load from procnto's idle threads
 * (pid 1, priority 0, one per core), as pidin/hogs count it.
 * Linux (PC tests): /proc/self/task/N/stat and /proc/stat.
 */
#define _GNU_SOURCE
#include "cpustat.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CPU_MAX_THREADS 96

typedef struct {
    long tid;
    double run_s; /* total run time */
    char name[24];
} cpu_thr;

typedef struct {
    cpu_thr t[CPU_MAX_THREADS];
    int n;
    double wall, idle_s; /* idle_s: all cores together */
    int cores, idle_n;
} cpu_snap;

static cpu_snap g_prev, g_cur;
static int g_have;

static double wall_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

#ifdef __QNX__
#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/procfs.h>
#include <sys/syspage.h>

void cpu_name_thread(const char *name)
{
    pthread_setname_np(pthread_self(), name);
}

/* every thread of /proc/<pid>/as: fn(status) */
static int each_thread(const char *as, void (*fn)(const procfs_status *, cpu_snap *), cpu_snap *s)
{
    int fd = open(as, O_RDONLY), n = 0;
    procfs_status st;
    pthread_t tid = 1;
    if (fd < 0)
        return -1;
    for (;;) {
        memset(&st, 0, sizeof(st));
        st.tid = tid;
        if (devctl(fd, DCMD_PROC_TIDSTATUS, &st, sizeof(st), NULL) != EOK)
            break; /* no thread with this or a higher id */
        fn(&st, s);
        tid = st.tid + 1;
        if (++n > 4096)
            break;
    }
    close(fd);
    return 0;
}

static void own_thread(const procfs_status *st, cpu_snap *s)
{
    cpu_thr *t;
    if (s->n >= CPU_MAX_THREADS)
        return;
    t = &s->t[s->n++];
    t->tid = (long)st->tid;
    t->run_s = (double)st->sutime / 1e9;
    t->name[0] = 0;
    if (pthread_getname_np(st->tid, t->name, (int)sizeof(t->name)) != EOK || !t->name[0])
        snprintf(t->name, sizeof(t->name), "tid %ld (prio %u)", (long)st->tid, (unsigned)st->priority);
}

static void idle_thread(const procfs_status *st, cpu_snap *s)
{
    if (st->priority == 0) { /* procnto's idle threads, one per core */
        s->idle_s += (double)st->sutime / 1e9;
        s->idle_n++;
    }
}

static int take(cpu_snap *s)
{
    memset(s, 0, sizeof(*s));
    s->wall = wall_s();
    if (each_thread("/proc/self/as", own_thread, s) != 0)
        return -1;
    /* cores = idle threads (run 23's pidin: two on the Tegra 2); the syspage
     * only if none were seen (QEMU's virt board reports 1 there) */
    if (each_thread("/proc/1/as", idle_thread, s) != 0)
        s->cores = 0; /* the unit's load unknown */
    else
        s->cores = s->idle_n > 0 ? s->idle_n : (_syspage_ptr ? _syspage_ptr->num_cpu : 1);
    return 0;
}
#else
#include <dirent.h>
#include <sys/prctl.h>
#include <unistd.h>

void cpu_name_thread(const char *name)
{
    char n[16];
    snprintf(n, sizeof(n), "%s", name); /* Linux: 15 characters; prctl: some
                                         * builds force headers in before _GNU_SOURCE */
    prctl(PR_SET_NAME, n, 0, 0, 0);
}

static int take(cpu_snap *s)
{
    DIR *d;
    struct dirent *e;
    FILE *fp;
    double hz = (double)sysconf(_SC_CLK_TCK);
    char path[300], line[512];
    memset(s, 0, sizeof(*s));
    s->wall = wall_s();
    d = opendir("/proc/self/task");
    if (!d)
        return -1;
    while ((e = readdir(d)) != NULL && s->n < CPU_MAX_THREADS) {
        char *p, *q;
        unsigned long ut = 0, st = 0;
        if (e->d_name[0] == '.')
            continue;
        snprintf(path, sizeof(path), "/proc/self/task/%s/stat", e->d_name);
        if (!(fp = fopen(path, "r")))
            continue;
        if (fgets(line, sizeof(line), fp) && (p = strchr(line, '(')) && (q = strrchr(line, ')'))) {
            cpu_thr *t = &s->t[s->n++];
            size_t k = (size_t)(q - p - 1) < sizeof(t->name) - 1 ? (size_t)(q - p - 1) : sizeof(t->name) - 1;
            t->tid = atol(e->d_name);
            memcpy(t->name, p + 1, k);
            t->name[k] = 0;
            /* after ")": state ppid pgrp session tty tpgid flags minflt cminflt majflt cmajflt utime stime */
            if (sscanf(q + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu", &ut, &st) == 2)
                t->run_s = (double)(ut + st) / hz;
        }
        fclose(fp);
    }
    closedir(d);
    s->cores = (int)sysconf(_SC_NPROCESSORS_ONLN);
    if ((fp = fopen("/proc/stat", "r"))) {
        unsigned long long v[8] = {0};
        if (fgets(line, sizeof(line), fp) &&
            sscanf(line, "cpu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4]) == 5)
            s->idle_s = (double)(v[3] + v[4]) / hz;
        else
            s->cores = 0;
        fclose(fp);
    } else {
        s->cores = 0;
    }
    return 0;
}
#endif

static const cpu_thr *find(const cpu_snap *s, long tid)
{
    int i;
    for (i = 0; i < s->n; i++)
        if (s->t[i].tid == tid)
            return &s->t[i];
    return NULL;
}

int cpu_report(char *buf, size_t cap)
{
    double dt, total = 0, pct[CPU_MAX_THREADS];
    int order[CPU_MAX_THREADS], i, j, m = 0;
    size_t len;

    if (take(&g_cur) != 0)
        return -1;
    if (!g_have) {
        g_prev = g_cur;
        g_have = 1;
        return -1;
    }
    dt = g_cur.wall - g_prev.wall;
    if (dt < 0.5) /* too short to say anything */
        return -1;
    for (i = 0; i < g_cur.n; i++) {
        const cpu_thr *o = find(&g_prev, g_cur.t[i].tid);
        double d = g_cur.t[i].run_s - (o ? o->run_s : 0); /* new thread: all of its time */
        pct[i] = d > 0 ? 100.0 * d / dt : 0;
        total += pct[i];
        order[m++] = i;
    }
    for (i = 1; i < m; i++) /* busiest first */
        for (j = i; j > 0 && pct[order[j]] > pct[order[j - 1]]; j--) {
            int k = order[j];
            order[j] = order[j - 1];
            order[j - 1] = k;
        }
    len = (size_t)snprintf(buf, cap, "process %.0f %% of one core", total);
    if (g_cur.cores > 0 && g_prev.cores > 0 && len < cap) {
        double busy = 100.0 * (1.0 - (g_cur.idle_s - g_prev.idle_s) / (dt * g_cur.cores));
        if (busy < 0)
            busy = 0;
        len += (size_t)snprintf(buf + len, cap - len, ", unit %.0f %% of %d cores busy", busy, g_cur.cores);
    }
    if (len < cap)
        len += (size_t)snprintf(buf + len, cap - len, " |");
    for (i = 0; i < m && len < cap; i++) {
        if (pct[order[i]] < 0.5)
            break;
        len += (size_t)snprintf(buf + len, cap - len, "%s %s %.0f %%", i ? "," : "", g_cur.t[order[i]].name,
                                pct[order[i]]);
    }
    g_prev = g_cur;
    return 0;
}
